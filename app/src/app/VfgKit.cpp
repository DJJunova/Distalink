#include "app/VfgKit.h"

#include "app/MainThread.h"
#include "util/Https.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Sha256.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <windows.h>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <format>
#include <fstream>
#include <thread>
#include <vector>

namespace psr {

namespace {

/// NVIDIA's own package of the libraries, on NVIDIA's package server. A published package is
/// never changed there: a new version has another name.
constexpr const char *kPackage = "https://pypi.nvidia.com/nvidia-vfx/nvidia_vfx-0.2.1.0-cp312-abi3-win_amd64.whl";
constexpr const wchar_t *kFolderName = L"nvidia-vfx-0.2.1.0";
constexpr const wchar_t *kRemoved = L"removed";
constexpr int64_t kProgressEveryMs = 200;

/// One file of the package (a zip archive): where its compressed bytes are, and what they must
/// give once inflated.
struct Part
{
	const wchar_t *file;
	int64_t offset;
	int64_t packed;
	int64_t size;
	const char *sha256;
	bool library; // (the others are what NVIDIA wants read)
};
constexpr std::array<Part, 9> kParts = { {
		{ L"cudart64_12.dll", 88177, 182129, 584304, "3e9946360ba7b0e7bd730d77e4ca95a5977124a9ddc7cbdf1c57b66a871e91ce", true },
		{ L"NVCVImage.dll", 197938289, 466628, 3118192, "b3ec1993e8393970ed19f7e34a9851560dea46659376ee9296a57a7e820337d8", true },
		{ L"NVVideoEffects.dll", 435699723, 52546, 105072, "c0c6df9719de374df252fa43532f08c7e0d5e29bee30672ee552de0566c1331f", true },
		{ L"NVIDIA-Software-License-Agreement.pdf", 435832040, 179413, 186823, "887d7381eed7cd2e6d9fbfa9c9bbda4e32df20bf506cff79dc5c8dae20ccc531", false },
		{ L"product-specific-terms-for-nvidia-ai-products.pdf", 436011591, 64041, 66627, "5c755ab1145deb6ce422c2d376f4c3adb55da9f6f2492f35e6d4759e7e3e5499", false },
		{ L"NVIDIA-Open-Model-License-Agreement.pdf", 435756989, 74925, 79005, "4d2fb590aa9b30c47f2058bff17291df7fa2aa0c1bd775a20703da9bb267cfab", false },
		{ L"ThirdPartyLicenses_VFX_SDK.txt", 436075740, 521802, 1383377, "207b323c79c8d73a1570378597b77dd6ce15d05d0391d9c4d1aef628490bbe70", false },
		{ L"THIRD_PARTY.md", 436597634, 4697, 13449, "079c2cec811e34bbe321cd66578c7f1092c68550a5d0bfc5edd96f02e8fe68b8", false },
		// (last: it is nearly all there is to download, and the others say sooner that something is wrong)
		{ L"nvVFXVideoFrameGeneration.dll", 249444560, 186232500, 208202352, "1101955d455314ee7ed268d65c7351d40277b7232afde28518d2d91c256a3a56", true },
} };

int64_t TotalPacked()
{
	int64_t total = 0;
	for(const Part &part : kParts)
		total += part.packed;
	return total;
}

int64_t TotalOnDisk()
{
	int64_t total = 0;
	for(const Part &part : kParts)
		total += part.size;
	return total;
}

/// The bytes of a deflate stream as they come in.
class Inflater
{
public:
	Inflater() { ok_ = inflateInit2(&stream_, -MAX_WBITS) == Z_OK; }
	~Inflater()
	{
		if(ok_)
			inflateEnd(&stream_);
	}
	Inflater(const Inflater &) = delete;
	Inflater &operator=(const Inflater &) = delete;

	/// false: the data is not what it should be, or the sink refused some of it.
	bool Add(const uint8_t *data, size_t size, const std::function<bool(const uint8_t *, size_t)> &sink)
	{
		if(!ok_)
			return false;
		stream_.next_in = const_cast<Bytef *>(data);
		stream_.avail_in = static_cast<uInt>(size);
		// (a buffer that came out full may leave more behind, with nothing left to read)
		bool full = false;
		while((stream_.avail_in > 0 || full) && !ended_)
		{
			stream_.next_out = buffer_.data();
			stream_.avail_out = static_cast<uInt>(buffer_.size());
			const int result = inflate(&stream_, Z_NO_FLUSH);
			if(result == Z_BUF_ERROR)
				break; // (there was nothing more)
			full = stream_.avail_out == 0;
			if(result != Z_OK && result != Z_STREAM_END)
				return false;
			const size_t made = buffer_.size() - stream_.avail_out;
			if(made > 0 && !sink(buffer_.data(), made))
				return false;
			ended_ = result == Z_STREAM_END;
		}
		return true;
	}
	bool Ended() const { return ended_; }

private:
	z_stream stream_{};
	bool ok_ = false;
	bool ended_ = false;
	std::vector<uint8_t> buffer_ = std::vector<uint8_t>(256 * 1024);
};

} // namespace

VfgKit::~VfgKit()
{
	Stop();
}

void VfgKit::Init(std::function<void()> changed)
{
	changed_ = std::move(changed);
	// Deleted while the program was still running them: it is done now. (Should the one
	// before not be quite gone yet, some stay, and the mark with them: for the next start.)
	std::error_code ec;
	const std::filesystem::path place = Place();
	const bool removed = std::filesystem::exists(place / kRemoved, ec);
	if(!removed && AllThere(place))
	{
		phase_ = Phase::Ready;
		return;
	}
	phase_ = Phase::Absent;
	// (and a download that was cut short, by a crash or a PC switched off, leaves up to 200 MB)
	if(std::filesystem::exists(place, ec))
	{
		for(const Part &part : kParts)
			std::filesystem::remove(place / part.file, ec);
		std::error_code mark;
		if(!removed || !AnyLeft(place))
			std::filesystem::remove_all(place, mark);
	}
}

/// Is one of the libraries still there?
bool VfgKit::AnyLeft(const std::filesystem::path &folder)
{
	for(const Part &part : kParts)
	{
		std::error_code ec;
		if(part.library && std::filesystem::exists(folder / part.file, ec))
			return true;
	}
	return false;
}

void VfgKit::Stop()
{
	changed_ = nullptr;
	if(cancel_)
		cancel_->store(true);
}

void VfgKit::Changed()
{
	if(changed_)
		changed_();
}

std::filesystem::path VfgKit::Place()
{
	return Paths::LocalDir() / kFolderName;
}

bool VfgKit::AllThere(const std::filesystem::path &folder)
{
	for(const Part &part : kParts)
	{
		std::error_code ec;
		if(part.library && (std::filesystem::file_size(folder / part.file, ec) != static_cast<uintmax_t>(part.size) || ec))
			return false;
	}
	return true;
}

bool VfgKit::RunsOn(const std::string &cardName)
{
	const size_t rtx = cardName.find("RTX");
	if(rtx == std::string::npos)
		return false;
	// "GeForce RTX 4070 SUPER", "GeForce RTX 5080 Laptop GPU": the series is the number's thousands.
	size_t at = rtx + 3;
	while(at < cardName.size() && !std::isdigit(static_cast<unsigned char>(cardName[at])))
		at++;
	int number = 0, digits = 0;
	while(at < cardName.size() && std::isdigit(static_cast<unsigned char>(cardName[at])))
	{
		number = number * 10 + (cardName[at++] - '0');
		digits++;
	}
	if(cardName.find("GeForce") != std::string::npos)
		return digits == 4 && number >= 4000;
	// "RTX 4000 Ada Generation", "RTX PRO 6000 Blackwell"
	return cardName.find("Ada") != std::string::npos || cardName.find("RTX PRO") != std::string::npos || cardName.find("Blackwell") != std::string::npos;
}

std::wstring VfgKit::Folder()
{
	if(phase_ != Phase::Ready)
		return {};
	if(checked_)
		return Place().wstring();
	if(!checking_)
	{
		// They wait in a folder of the user's: still the same files before they are run.
		checking_ = true;
		const std::filesystem::path folder = Place();
		cancel_ = std::make_shared<std::atomic<bool>>(false);
		std::thread([this, folder, cancel = cancel_] {
			SetThreadDescription(GetCurrentThread(), L"Distalink VFG check");
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			bool right = true;
			for(const Part &part : kParts)
				right = right && (!part.library || FileSha256(folder / part.file) == part.sha256);
			if(cancel->load())
				return;
			MainThread::Post([this, right, cancel] {
				if(cancel->load())
					return;
				checking_ = false;
				checked_ = right;
				if(!right)
				{
					LogWarn("vfg", "The libraries of NVIDIA Video Frame Generation are not the ones expected: they are to be downloaded again");
					phase_ = Phase::Error;
					error_ = "verify";
				}
				Changed();
			});
		}).detach();
	}
	return {};
}

json VfgKit::ToJson() const
{
	const char *state = phase_ == Phase::Ready ? "ready" : phase_ == Phase::Downloading ? "downloading" : phase_ == Phase::Error ? "error" : "absent";
	return { { "state", state }, { "receivedBytes", received_ }, { "totalBytes", TotalPacked() }, { "diskBytes", TotalOnDisk() }, { "error", error_.empty() ? json(nullptr) : json(error_) } };
}

void VfgKit::Download()
{
	if(phase_ == Phase::Downloading || phase_ == Phase::Ready)
		return;
	phase_ = Phase::Downloading;
	checked_ = checking_ = false;
	received_ = 0;
	error_.clear();
	LogInfo("vfg", "Downloading the libraries of NVIDIA Video Frame Generation from NVIDIA ({} MB)", TotalPacked() / 1000000);
	Changed();
	const std::filesystem::path folder = Place();
	if(cancel_)
		cancel_->store(true);
	cancel_ = std::make_shared<std::atomic<bool>>(false);
	std::thread([this, folder, cancel = cancel_] {
		SetThreadDescription(GetCurrentThread(), L"Distalink VFG download");
		const Result result = Fetch(folder, cancel, [this, cancel](int64_t received) {
			MainThread::Post([this, received, cancel] {
				if(cancel->load() || phase_ != Phase::Downloading)
					return;
				received_ = received;
				Changed();
			});
		});
		MainThread::Post([this, result, cancel] {
			if(!cancel->load())
				OnFetched(result);
		});
	}).detach();
}

VfgKit::Result VfgKit::Fetch(const std::filesystem::path &folder, const std::shared_ptr<std::atomic<bool>> &cancel, const std::function<void(int64_t)> &progress)
{
	Result result;
	const auto failed = [&result](const char *error, std::string message) {
		result.error = error;
		result.message = std::move(message);
		return result;
	};
	std::error_code ec;
	std::filesystem::create_directories(folder, ec);
	std::filesystem::remove(folder / kRemoved, ec);
	int64_t before = 0, reportedMs = 0;
	for(const Part &part : kParts)
	{
		const std::string name = Narrow(part.file);
		const std::filesystem::path file = folder / part.file;
		// (already here from an attempt that was cut short, whole and right)
		if(std::filesystem::file_size(file, ec) == static_cast<uintmax_t>(part.size) && !ec && FileSha256(file) == part.sha256)
		{
			before += part.packed;
			progress(before);
			continue;
		}
		// (a name of its own: a download that was called off can hold its file for a while)
		static std::atomic<unsigned> attempts{ 0 };
		std::filesystem::path unfinished = file;
		unfinished += std::format(L".{}-{}.part", GetCurrentProcessId(), ++attempts);
		std::ofstream out(unfinished, std::ios::binary | std::ios::trunc);
		if(!out)
			return failed("disk", "cannot write " + name);
		Sha256 hash;
		Inflater inflater;
		int64_t received = 0, written = 0;
		const auto keep = [&](const uint8_t *data, size_t size) {
			written += static_cast<int64_t>(size);
			if(written > part.size)
				return false;
			hash.Add(data, size);
			out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
			return static_cast<bool>(out);
		};
		HttpsRequest request;
		request.url = kPackage;
		request.headers = { { "User-Agent", std::string("Distalink/") + PSR_VERSION }, { "Range", std::format("bytes={}-{}", part.offset, part.offset + part.packed - 1) } };
		request.timeoutMs = 60000;
		request.cancel = cancel.get();
		request.sink = [&](const uint8_t *data, size_t size) {
			received += static_cast<int64_t>(size);
			// (a server that sends the whole package instead of the part asked for)
			if(received > part.packed)
				return false;
			if(!inflater.Add(data, size, keep))
				return false;
			if(const int64_t now = SteadyMs(); now - reportedMs >= kProgressEveryMs)
			{
				reportedMs = now;
				progress(before + received);
			}
			return true;
		};
		const HttpsResponse answer = HttpsSend(request);
		out.close();
		const bool whole = inflater.Ended() && written == part.size && received == part.packed && hash.Hex() == part.sha256;
		if(!whole || !out)
		{
			std::filesystem::remove(unfinished, ec);
			if(cancel->load())
				return failed("cancelled", "cancelled");
			if(!out)
				return failed("disk", "cannot write " + name);
			if(answer.error.empty() && answer.status != 206)
				return failed("network", std::format("HTTP {} for {}", answer.status, name));
			if(!answer.error.empty() && received < part.packed)
				return failed("network", std::format("{} for {}", answer.error, name));
			return failed("verify", std::format("{} is not the file expected ({} bytes received, {} written)", name, received, written));
		}
		std::filesystem::rename(unfinished, file, ec);
		if(ec)
		{
			std::filesystem::remove(unfinished, ec);
			return failed("disk", "cannot rename " + name);
		}
		before += part.packed;
		progress(before);
	}
	result.ok = true;
	return result;
}

void VfgKit::OnFetched(const Result &result)
{
	if(result.ok)
	{
		LogInfo("vfg", "The libraries of NVIDIA Video Frame Generation are there and checked");
		phase_ = Phase::Ready;
		checked_ = true;
		received_ = TotalPacked();
	}
	else
	{
		LogWarn("vfg", "The download failed: {}", result.message);
		phase_ = Phase::Error;
		error_ = result.error;
	}
	Changed();
}

void VfgKit::Cancel()
{
	if(phase_ != Phase::Downloading)
		return;
	if(cancel_)
		cancel_->store(true);
	phase_ = Phase::Absent;
	received_ = 0;
	Changed();
}

void VfgKit::Remove()
{
	Cancel();
	if(cancel_)
		cancel_->store(true);
	checked_ = checking_ = false;
	error_.clear();
	phase_ = Phase::Absent;
	received_ = 0;
	std::error_code ec;
	std::filesystem::remove_all(Place(), ec);
	if(std::filesystem::exists(Place(), ec))
	{
		// (some are in use until this program ends)
		std::ofstream(Place() / kRemoved) << "removed";
		LogInfo("vfg", "The libraries of NVIDIA Video Frame Generation will be deleted at the next start");
	}
	Changed();
}

} // namespace psr
