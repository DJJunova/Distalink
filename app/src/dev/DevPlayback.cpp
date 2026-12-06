#include "dev/DevPlayback.h"

#include "render/D3DDevice.h"
#include "render/Renderer.h"
#include "util/Log.h"
#include "util/Strings.h"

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

bool DevPlayback::Start(const std::filesystem::path &file, bool hardware, int fps)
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

	if(!decoder_.Open(hevc, hardware, device_, [this](AVFrame *frame) { renderer_->SubmitFrame(frame); }))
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

void DevPlayback::Run(int fps)
{
	SetThreadDescription(GetCurrentThread(), L"Distalink dev playback");
	using clock = std::chrono::steady_clock;
	const auto interval = std::chrono::nanoseconds(1000000000LL / (fps > 0 ? fps : 60));
	auto next = clock::now();
	std::vector<uint8_t> scratch;
	size_t index = 0;
	uint64_t failures = 0;
	uint64_t fed = 0;

	while(running_)
	{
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

		next += interval;
		const auto now = clock::now();
		if(next < now - std::chrono::milliseconds(200))
			next = now; // fell far behind (debugger, sleep): do not rush to catch up
		else
			std::this_thread::sleep_until(next);
	}
}

} // namespace psr
