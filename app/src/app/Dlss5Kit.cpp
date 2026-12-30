#include "app/Dlss5Kit.h"

#include "app/MainThread.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"

#include <windows.h>

#include <netlistmgr.h>
#include <objbase.h>
#include <wil/com.h>

#include <chrono>
#include <format>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace psr {

namespace {

constexpr const wchar_t *kFolderName = L"nvidia-dlss5";
constexpr const wchar_t *kFileName = L"nvngx_dlssnr.dll";
constexpr const wchar_t *kRemoved = L"removed";
constexpr const wchar_t *kDeclined = L"declined"; // (the user deleted it)
constexpr const wchar_t *kRefused = L"refused";   // (says what came from NVIDIA's server and was not it)
constexpr const wchar_t *kChosen = L"chosen";     // (says which version was last given)

/// NVIDIA's own package: a release of RTX Remix (a published one does not change), and where the
/// library is in it.
constexpr const char *kPackage = "https://github.com/NVIDIAGameWorks/rtx-remix/releases/download/remix-1.6.1/rtx-remix-for-x64-games-release-remix-1.6.1.zip";
constexpr PackagePart kPart = { kFileName, 313080778, 188402948, 266424944, "2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f" };
constexpr Dlss5Version kVersion = { 310, 9, 16, 0 };

/// DLSS 5 has to stay chosen this long to be meant (the arrows pass over it on their way).
constexpr int64_t kMeantMs = 1500;
/// The application settles first, then it is fetched without having been asked for.
constexpr int64_t kSettleMs = 30 * 1000;
/// After a failure: when the user waits for it, and when not.
constexpr int64_t kAgainMs = 60 * 1000;
constexpr int64_t kLaterMs = 60LL * 60 * 1000;
/// What a download that was cut short has brought is kept this long.
constexpr auto kKept = std::chrono::hours(24 * 7);

struct Source
{
	std::string package = kPackage;
	std::string sha256 = kPart.sha256;
	PackagePart part = kPart;
};

/// The package, or the one a test has in its place on this computer ("DISTALINK_DLSS5_PACKAGE":
/// its address, then where the library is in it: offset, packed size, size and SHA-256. What
/// comes from there still has to carry NVIDIA's signature).
const Source &From()
{
	static const Source source = [] {
		Source from;
		wchar_t text[1024];
		size_t length = 0;
		if(_wgetenv_s(&length, text, std::size(text), L"DISTALINK_DLSS5_PACKAGE") == 0 && length > 1)
		{
			std::istringstream words(Narrow(text));
			Source test;
			if(words >> test.package >> test.part.offset >> test.part.packed >> test.part.size >> test.sha256 && test.package.starts_with("http://127.0.0.1:"))
				from = std::move(test);
		}
		return from;
	}();
	return source;
}
PackagePart Library()
{
	PackagePart part = From().part;
	part.sha256 = From().sha256.c_str();
	return part;
}

/// (a test does not wait as long)
int64_t Wait(int64_t ms)
{
	return Dlss5Kit::Tested() ? ms / 15 : ms;
}

/// What the disk must have left for the library to come without having been asked for.
constexpr uintmax_t kRoomBytes = 5ULL * 1000 * 1000 * 1000;

/// The connection is paid for by the amount, or has a limit: nothing is fetched there that was
/// not asked for.
bool ConnectionCounted()
{
	const auto manager = wil::CoCreateInstanceNoThrow<NetworkListManager, INetworkListManager>();
	const auto costs = manager ? manager.try_query<INetworkCostManager>() : nullptr;
	DWORD cost = 0;
	return costs && SUCCEEDED(costs->GetCost(&cost, nullptr))
			&& (cost & (NLM_CONNECTION_COST_FIXED | NLM_CONNECTION_COST_VARIABLE | NLM_CONNECTION_COST_OVERDATALIMIT | NLM_CONNECTION_COST_ROAMING)) != 0;
}

} // namespace

Dlss5Kit::~Dlss5Kit()
{
	Stop();
}

std::filesystem::path Dlss5Kit::Place()
{
	return Paths::LocalDir() / kFolderName;
}

void Dlss5Kit::Init(std::function<void()> changed)
{
	changed_ = std::move(changed);
	phase_ = Phase::Absent;
	std::error_code ec;
	const std::filesystem::path place = Place();
	if(!std::filesystem::exists(place, ec))
		return;
	declined_ = std::filesystem::exists(place / kDeclined, ec);
	{
		// (another version of this program expects another file)
		std::string what;
		std::ifstream file(place / kRefused);
		std::getline(file, what);
		refused_ = !what.empty() && what == Narrow(UnfinishedName(Library()));
	}
	// Deleted while the program was still running it: it is done now.
	if(std::filesystem::exists(place / kRemoved, ec))
	{
		for(std::filesystem::directory_iterator it(place, ec), end; !ec && it != end; it.increment(ec))
		{
			std::error_code ignored;
			if(it->is_directory(ignored))
				std::filesystem::remove_all(it->path(), ignored);
		}
		// (should the program before not be quite gone yet, it stays, and the mark with it)
		bool left = false;
		for(std::filesystem::directory_iterator it(place, ec), end; !ec && it != end; it.increment(ec))
		{
			std::error_code ignored;
			left = left || it->is_directory(ignored);
		}
		if(!left)
			std::filesystem::remove(place / kRemoved, ec);
		return;
	}
	// The version last given (the newest, should that not be known). The others go, and what a
	// copy that was cut short left. (What a download has brought so far stays: it goes on.)
	std::string chosen;
	{
		std::ifstream file(place / kChosen);
		std::getline(file, chosen);
	}
	const Dlss5Version wanted = ParseDlss5Version(chosen);
	for(std::filesystem::directory_iterator it(place, ec), end; !ec && it != end; it.increment(ec))
	{
		std::error_code missing;
		const Dlss5Version version = ParseDlss5Version(Narrow(it->path().filename().wstring()));
		const auto size = std::filesystem::file_size(it->path() / kFileName, missing);
		if(version != Dlss5Version{} && !missing && (version == wanted || (version > version_ && (version_ == Dlss5Version{} || version_ != wanted))))
		{
			version_ = version;
			folder_ = it->path();
			size_ = static_cast<int64_t>(size);
			phase_ = Phase::Ready;
		}
	}
	std::vector<std::filesystem::path> others;
	const std::filesystem::path next = place / Widen(Dlss5VersionText(kVersion));
	const std::filesystem::path begun = next / UnfinishedName(Library());
	const auto written = std::filesystem::last_write_time(begun, ec);
	const bool goesOn = !ec && !There() && std::filesystem::file_time_type::clock::now() - written < kKept;
	ec.clear();
	const auto keep = [&](const std::filesystem::path &path) {
		const std::wstring name = path.filename().wstring();
		return path == folder_ || name == kChosen || name == kDeclined || (refused_ && name == kRefused) || (goesOn && path == next);
	};
	for(std::filesystem::directory_iterator it(place, ec), end; !ec && it != end; it.increment(ec))
	{
		std::error_code ignored;
		if(!keep(it->path()))
			others.push_back(it->path());
		else if(it->is_directory(ignored))
		{
			for(std::filesystem::directory_iterator in(it->path(), ignored), last; !ignored && in != last; in.increment(ignored))
			{
				if(in->path().filename() != kFileName && !(goesOn && in->path() == begun))
					others.push_back(in->path());
			}
		}
	}
	for(const std::filesystem::path &other : others)
	{
		std::error_code ignored;
		std::filesystem::remove_all(other, ignored);
	}
}

void Dlss5Kit::Stop()
{
	changed_ = nullptr;
	if(cancel_)
		cancel_->store(true);
}

void Dlss5Kit::Changed()
{
	if(changed_)
		changed_();
}

bool Dlss5Kit::Tested()
{
	return From().package != kPackage;
}

bool Dlss5Kit::There() const
{
	return !folder_.empty() && version_ >= kVersion;
}

bool Dlss5Kit::Tick(const Moment &now)
{
	nowMs_ = now.ms;
	chosenAtMs_ = !now.chosen ? 0 : chosenAtMs_ != 0 ? chosenAtMs_ : now.ms;
	if(const bool chosen = now.chosen && now.ms - chosenAtMs_ >= kMeantMs; chosen != std::exchange(chosen_, chosen) && phase_ == Phase::Fetching)
		Changed(); // (how far it is was told to nobody so far)
	if(dueMs_ == 0)
		dueMs_ = now.ms + Wait(kSettleMs);
	// Out of the way of the game. Or the user has moved on: it then goes on only if it may
	// without having been asked for.
	if(phase_ == Phase::Fetching && (now.playing || (asked_ && !Needed())))
	{
		Interrupt();
		dueMs_ = now.ms;
	}
	if(!now.runs || phase_ == Phase::Fetching || phase_ == Phase::Adding || There())
	{
		waiting_ = false;
		return false;
	}
	if(refused_)
	{
		waiting_ = false;
		if(Needed() && phase_ != Phase::Error)
		{
			phase_ = Phase::Error;
			error_ = "verify";
			Changed();
		}
		return false;
	}
	// (needed: at once, then again from time to time when it fails. Otherwise when it is due: an
	// older version that is there does meanwhile)
	const bool due = now.ms >= dueMs_;
	const bool wanted = Needed() ? phase_ != Phase::Error || due : now.unasked && !declined_ && due;
	if(now.playing)
	{
		const bool told = std::exchange(waiting_, Needed());
		if(waiting_ != told)
			Changed();
		return waiting_ && !told;
	}
	waiting_ = false;
	if(wanted)
		Fetch(Needed());
	return false;
}

void Dlss5Kit::Retry()
{
	if(phase_ == Phase::Adding || There())
		return;
	// (Tick does the rest: after the game, should there be one)
	if(refused_)
		Refuse(false);
	error_.clear();
	if(phase_ != Phase::Fetching)
	{
		phase_ = folder_.empty() ? Phase::Absent : Phase::Ready;
		dueMs_ = nowMs_;
	}
	Changed();
}

void Dlss5Kit::Refuse(bool refused)
{
	refused_ = refused;
	std::error_code ec;
	if(refused)
		std::ofstream(Place() / kRefused, std::ios::trunc) << Narrow(UnfinishedName(Library()));
	else
		std::filesystem::remove(Place() / kRefused, ec);
}

void Dlss5Kit::Fetch(bool asked)
{
	// (after a failure, that is what is said until something comes)
	phase_ = Phase::Fetching;
	asked_ = asked;
	received_ = 0;
	checking_ = false;
	if(cancel_)
		cancel_->store(true);
	cancel_ = std::make_shared<std::atomic<bool>>(false);
	LogInfo("dlss5", "Fetching the library of DLSS 5 from NVIDIA ({} MB{})", Library().packed / 1000000, asked ? ", asked for" : "");
	Changed();
	std::thread([this, asked, place = Place(), cancel = cancel_] {
		SetThreadDescription(GetCurrentThread(), L"Distalink DLSS 5 download");
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		// (one that was called off may still be at the end of its last read)
		static std::mutex *turn = new std::mutex; // (outlives everything: this thread is never waited for)
		std::lock_guard lock(*turn);
		const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		PackageAnswer answer;
		std::error_code ec;
		const auto space = std::filesystem::space(Paths::LocalDir(), ec);
		if(cancel->load())
			answer.error = "cancelled";
		else if(!asked && !ec && space.available < kRoomBytes)
			answer = { false, "later", "the disk has little room left" };
		else
		{
			std::filesystem::remove(place / kRemoved, ec);
			const std::filesystem::path folder = place / Widen(Dlss5VersionText(kVersion));
			int64_t first = -1;
			const auto progress = [&](int64_t received) {
				if(first < 0)
					first = received;
				MainThread::Post([this, received, comes = received > first, cancel] {
					if(cancel->load() || phase_ != Phase::Fetching)
						return;
					received_ = received;
					if(comes)
						error_.clear();
					if(chosen_)
						Changed();
				});
			};
			// (looked at before each request: the PC may have changed its network meanwhile)
			answer = FetchPackagePart(From().package, Library(), folder, *cancel, progress, [&] { return asked || !ConnectionCounted(); });
			// (as the file of anybody else: it is what a test put in the place of NVIDIA's that this is for)
			if(answer.ok && Tested())
			{
				if(const Dlss5File found = CheckDlss5File(folder / kFileName); !found.error.empty() || found.version != kVersion)
				{
					std::filesystem::remove(folder / kFileName, ec);
					answer = { false, "verify", "not NVIDIA's (" + found.error + ")" };
				}
			}
			if(answer.ok && !cancel->load())
			{
				std::ofstream(place / kChosen, std::ios::trunc) << Dlss5VersionText(kVersion);
				std::filesystem::remove(place / kDeclined, ec);
			}
		}
		if(SUCCEEDED(com))
			CoUninitialize();
		MainThread::Post([this, answer, cancel] {
			if(!cancel->load())
				OnFetched(answer);
		});
	}).detach();
}

void Dlss5Kit::OnFetched(const PackageAnswer &answer)
{
	error_.clear();
	if(answer.ok)
	{
		LogInfo("dlss5", "The library of DLSS 5 is there and checked (version {})", Dlss5VersionText(kVersion));
		phase_ = Phase::Ready;
		folder_ = Place() / Widen(Dlss5VersionText(kVersion));
		version_ = kVersion;
		size_ = Library().size;
		received_ = Library().packed;
		checked_ = true;
		declined_ = false;
	}
	else if(answer.error == "later")
	{
		LogInfo("dlss5", "The library of DLSS 5 is not fetched without having been asked for: {}", answer.message);
		phase_ = folder_.empty() ? Phase::Absent : Phase::Ready;
		dueMs_ = nowMs_ + Wait(kLaterMs);
	}
	else
	{
		LogWarn("dlss5", "The library of DLSS 5 could not be fetched: {}", answer.message);
		// (nobody waits for it: nothing is said, and it is tried again later)
		phase_ = !folder_.empty() ? Phase::Ready : chosen_ ? Phase::Error : Phase::Absent;
		if(phase_ == Phase::Error)
			error_ = answer.error;
		dueMs_ = nowMs_ + Wait(phase_ == Phase::Error && answer.error == "network" ? kAgainMs : kLaterMs);
		if(answer.error == "verify")
			Refuse(true);
	}
	Changed();
}

/// Calls the download off; what it has brought is kept.
void Dlss5Kit::Interrupt()
{
	if(cancel_)
		cancel_->store(true);
	phase_ = folder_.empty() ? Phase::Absent : Phase::Ready;
	error_.clear();
	Changed();
}

void Dlss5Kit::Add(const std::filesystem::path &file)
{
	if(phase_ == Phase::Adding)
		return;
	// (this one instead of the one that was on its way)
	phase_ = Phase::Adding;
	waiting_ = false;
	error_.clear();
	checking_ = false;
	if(cancel_)
		cancel_->store(true);
	cancel_ = std::make_shared<std::atomic<bool>>(false);
	Changed();
	std::thread([this, file, place = Place(), cancel = cancel_] {
		SetThreadDescription(GetCurrentThread(), L"Distalink DLSS 5 file");
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		Dlss5File found = CheckDlss5File(file);
		std::filesystem::path folder;
		int64_t size = 0;
		if(found.error.empty())
		{
			folder = place / Widen(Dlss5VersionText(found.version));
			std::error_code ec;
			std::filesystem::remove(place / kRemoved, ec);
			// (it can be there already, and in use: given a second time, or deleted a moment ago)
			const Dlss5File there = CheckDlss5File(folder / kFileName);
			if(!there.error.empty() || there.version != found.version)
			{
				std::filesystem::create_directories(folder, ec);
				const std::filesystem::path unfinished = folder / std::format(L"{}.part", GetCurrentProcessId());
				std::error_code failed;
				std::filesystem::copy_file(file, unfinished, std::filesystem::copy_options::overwrite_existing, failed);
				// (what is kept is what is checked, not what was at the other end a moment ago)
				if(!failed)
				{
					const Dlss5File copy = CheckDlss5File(unfinished);
					if(!copy.error.empty() || copy.version != found.version)
						found.error = copy.error.empty() ? "other" : copy.error;
				}
				if(!failed && found.error.empty())
					std::filesystem::rename(unfinished, folder / kFileName, failed);
				if(failed)
					found.error = "disk";
				if(!found.error.empty())
				{
					std::filesystem::remove(unfinished, ec);
					std::filesystem::remove(folder, ec); // (only when there is nothing in it)
				}
			}
			size = static_cast<int64_t>(std::filesystem::file_size(folder / kFileName, ec));
			if(found.error.empty())
			{
				std::ofstream(place / kChosen, std::ios::trunc) << Dlss5VersionText(found.version);
				std::filesystem::remove(place / kDeclined, ec);
			}
		}
		MainThread::Post([this, found, folder, size, cancel] {
			if(cancel->load())
				return;
			if(found.error.empty())
			{
				LogInfo("dlss5", "The library of DLSS 5 is there and checked (version {})", Dlss5VersionText(found.version));
				phase_ = Phase::Ready;
				folder_ = folder;
				version_ = found.version;
				size_ = size;
				checked_ = true;
				declined_ = false;
			}
			else
			{
				LogWarn("dlss5", "The file given for DLSS 5 cannot be used ({}, version {})", found.error, Dlss5VersionText(found.version));
				error_ = found.error;
				// (the one that was there before still is)
				phase_ = folder_.empty() ? Phase::Error : Phase::Ready;
				dueMs_ = nowMs_ + Wait(kAgainMs); // (NVIDIA's again, once this has been read)
			}
			Changed();
		});
	}).detach();
}

std::wstring Dlss5Kit::Folder()
{
	// (while another file is looked at, the one that is there goes on being used)
	if(checked_ && (phase_ == Phase::Ready || phase_ == Phase::Adding || phase_ == Phase::Fetching))
		return folder_.wstring();
	if(phase_ != Phase::Ready)
		return {};
	if(!checking_)
	{
		// It waits in a folder of the user's: still NVIDIA's file before it is run.
		checking_ = true;
		cancel_ = std::make_shared<std::atomic<bool>>(false);
		std::thread([this, folder = folder_, version = version_, cancel = cancel_] {
			SetThreadDescription(GetCurrentThread(), L"Distalink DLSS 5 check");
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			Dlss5File found = CheckDlss5File(folder / kFileName);
			if(found.error.empty() && found.version != version)
				found.error = "other";
			MainThread::Post([this, found, cancel] {
				if(cancel->load())
					return;
				checking_ = false;
				checked_ = found.error.empty();
				if(!checked_)
				{
					LogWarn("dlss5", "The library of DLSS 5 is not what it was ({}): it is to be fetched again", found.error);
					phase_ = Phase::Absent;
					folder_.clear();
					version_ = {};
				}
				Changed();
			});
		}).detach();
	}
	return {};
}

json Dlss5Kit::ToJson() const
{
	const bool failing = phase_ == Phase::Error || (phase_ == Phase::Fetching && !error_.empty()); // (tried again: nothing comes yet)
	const char *state = failing ? "error" : phase_ == Phase::Ready ? "ready" : phase_ == Phase::Fetching ? "downloading" : phase_ == Phase::Adding ? "adding" : "absent";
	return { { "state", state }, { "version", folder_.empty() ? json(nullptr) : json(Dlss5VersionText(version_)) }, { "waiting", waiting_ }, { "receivedBytes", received_ },
		{ "totalBytes", Library().packed }, { "diskBytes", folder_.empty() ? 0 : size_ }, { "error", error_.empty() ? json(nullptr) : json(error_) } };
}

void Dlss5Kit::Remove()
{
	if(cancel_)
		cancel_->store(true);
	checked_ = checking_ = waiting_ = false;
	error_.clear();
	phase_ = Phase::Absent;
	folder_.clear();
	version_ = {};
	size_ = received_ = 0;
	std::error_code ec;
	std::filesystem::remove_all(Place(), ec);
	if(std::filesystem::exists(Place(), ec))
	{
		// (it is in use until this program ends)
		std::ofstream(Place() / kRemoved) << "removed";
		LogInfo("dlss5", "The library of DLSS 5 will be deleted at the next start");
	}
	// (it does not come back by itself)
	declined_ = true;
	refused_ = false;
	std::filesystem::create_directories(Place(), ec);
	std::ofstream(Place() / kDeclined) << "declined";
	Changed();
}

} // namespace psr
