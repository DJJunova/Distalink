#include "dev/DevPlayback.h"

#include "render/D3DDevice.h"
#include "render/Renderer.h"
#include "util/Log.h"
#include "util/Strings.h"

extern "C" {
#include <libavutil/frame.h>
}

#include <windows.h>

#include <chrono>
#include <cstring>
#include <fstream>

namespace psr {

namespace {

struct Nal
{
	size_t start; // offset of the start code
	size_t header; // offset of the first header byte
};

/// Finds every NAL unit (00 00 01 or 00 00 00 01 start codes).
std::vector<Nal> FindNals(const std::vector<uint8_t> &data)
{
	std::vector<Nal> nals;
	const size_t size = data.size();
	for(size_t i = 0; i + 3 < size; i++)
	{
		if(data[i] != 0 || data[i + 1] != 0)
			continue;
		if(data[i + 2] == 1)
		{
			const size_t start = (i > 0 && data[i - 1] == 0) ? i - 1 : i;
			nals.push_back({ start, i + 3 });
			i += 2;
		}
	}
	return nals;
}

} // namespace

DevPlayback::DevPlayback(D3DDevice *device, Renderer *renderer) : device_(device), renderer_(renderer)
{
}

DevPlayback::~DevPlayback()
{
	Stop();
}

void DevPlayback::SetPictureHook(uint64_t picture, std::function<void()> hook)
{
	hookPicture_ = picture;
	hook_ = std::move(hook);
}

bool DevPlayback::Start(const std::filesystem::path &file, bool hardware, double fps)
{
	Stop();
	std::ifstream input(file, std::ios::binary);
	if(!input)
		return false;
	data_.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
	if(data_.size() < 16)
		return false;

	const std::string extension = ToLower(Narrow(file.extension().wstring()));
	const bool hevc = extension == ".h265" || extension == ".265" || extension == ".hevc";

	// Group NAL units into access units: one picture each, with whatever
	// parameter sets and messages precede it.
	const std::vector<Nal> nals = FindNals(data_);
	units_.clear();
	size_t unitStart = nals.empty() ? 0 : nals.front().start;
	bool haveSlice = false;
	for(const Nal &nal : nals)
	{
		if(nal.header + 2 >= data_.size())
			break;
		bool slice, firstSlice, prefix;
		if(hevc)
		{
			const int type = (data_[nal.header] >> 1) & 0x3f;
			slice = type <= 31;
			firstSlice = slice && (data_[nal.header + 2] & 0x80) != 0;
			prefix = type == 32 || type == 33 || type == 34 || type == 35 || type == 39;
		}
		else
		{
			const int type = data_[nal.header] & 0x1f;
			slice = type == 1 || type == 5;
			firstSlice = slice && (data_[nal.header + 1] & 0x80) != 0;
			prefix = type == 6 || type == 7 || type == 8 || type == 9;
		}
		if(haveSlice && (prefix || firstSlice))
		{
			units_.emplace_back(unitStart, nal.start - unitStart);
			unitStart = nal.start;
			haveSlice = false;
		}
		if(slice)
			haveSlice = true;
	}
	if(haveSlice)
		units_.emplace_back(unitStart, data_.size() - unitStart);
	if(units_.empty())
	{
		LogError("dev", "No picture found in {}", Narrow(file.wstring()));
		return false;
	}

	const auto show = [this](AVFrame *frame) {
		if(lostEvery_ > 0 && frame->pts % lostEvery_ == lostEvery_ - 1)
			av_frame_free(&frame);
		else
			renderer_->SubmitFrame(frame);
	};
	if(!decoder_.Open(hevc, hardware, device_, show))
		return false;
	renderer_->SetStreaming(true);
	LogInfo("dev", "Playing {}: {} pictures, {}", Narrow(file.filename().wstring()), units_.size(), hevc ? "HEVC" : "H.264");

	running_ = true;
	thread_ = std::thread([this, fps] { Run(fps); });
	return true;
}

void DevPlayback::Stop()
{
	if(!thread_.joinable())
		return;
	running_ = false;
	thread_.join();
	renderer_->SetStreaming(false);
	decoder_.Close();
}

void DevPlayback::Run(double fps)
{
	SetThreadDescription(GetCurrentThread(), L"Distalink dev playback");
	using clock = std::chrono::steady_clock;
	const double intervalNs = 1.0e9 / (fps > 0.0 ? fps : 60.0);
	const auto interval = std::chrono::nanoseconds(static_cast<long long>(intervalNs));
	auto next = clock::now();
	std::vector<uint8_t> scratch;
	size_t index = 0;
	uint64_t failures = 0;
	uint64_t fed = 0;

	// With a chosen irregularity: each picture at its exact time (counted from the
	// start, so that a rate with a fraction does not drift), plus something between
	// nothing and that irregularity. The timer for most of the wait, the clock for
	// the end of it.
	const bool exact = jitterMs_ >= 0.0;
	HANDLE timer = exact ? CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS) : nullptr;
	const auto start = clock::now();
	uint64_t slot = 0;
	uint32_t random = 2463534242u;
	const auto waitExactly = [&](clock::time_point when) {
		for(;;)
		{
			const auto left = std::chrono::duration_cast<std::chrono::microseconds>(when - clock::now()).count();
			if(left <= 0)
				return;
			if(left > 700 && timer)
			{
				LARGE_INTEGER due;
				due.QuadPart = -(left - 400) * 10;
				if(SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
				{
					WaitForSingleObject(timer, 100);
					continue;
				}
			}
			if(left > 3000)
				Sleep(1);
			else
				YieldProcessor();
		}
	};

	while(running_)
	{
		if(exact)
		{
			random ^= random << 13;
			random ^= random >> 17;
			random ^= random << 5;
			const double lateNs = jitterMs_ * 1.0e6 * (static_cast<double>(random >> 8) / 16777216.0);
			auto when = start + std::chrono::nanoseconds(static_cast<long long>(static_cast<double>(slot) * intervalNs + lateNs));
			// (fell far behind: a debugger, a computer that slept)
			if(when < clock::now() - std::chrono::milliseconds(200))
			{
				slot += static_cast<uint64_t>(std::chrono::duration<double, std::nano>(clock::now() - when).count() / intervalNs);
				when = clock::now();
			}
			waitExactly(when);
			slot++;
		}
		if(hook_ && fed == hookPicture_)
			hook_();
		// (a picture held back: the schedule does not move, the next one is on time)
		if(lateMs_ > 0 && lateEvery_ > 0 && fed % static_cast<uint64_t>(lateEvery_) == static_cast<uint64_t>(lateEvery_) - 1)
			std::this_thread::sleep_for(std::chrono::milliseconds(lateMs_));
		fed++;
		const auto &[offset, size] = units_[index];
		// The decoder reads a little past the end of its input: give it zeros.
		scratch.assign(data_.begin() + static_cast<ptrdiff_t>(offset), data_.begin() + static_cast<ptrdiff_t>(offset + size));
		scratch.resize(size + 64, 0);
		if(!decoder_.Submit(scratch.data(), size) && ++failures <= 5)
			LogWarn("dev", "Picture {} could not be decoded", index);
		decoder_.TakeKeyframeRequest();
		index = (index + 1) % units_.size();

		if(exact)
			continue;
		next += interval;
		const auto now = clock::now();
		if(next < now - std::chrono::milliseconds(200))
			next = now; // fell far behind (debugger, sleep): do not rush to catch up
		else
			std::this_thread::sleep_until(next);
	}
	if(timer)
		CloseHandle(timer);
}

} // namespace psr
