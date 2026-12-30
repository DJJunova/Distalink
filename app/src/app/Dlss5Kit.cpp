#include "app/Dlss5Kit.h"

#include "app/MainThread.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"

#include <windows.h>

#include <format>
#include <fstream>
#include <system_error>
#include <thread>
#include <vector>

namespace psr {

namespace {

constexpr const wchar_t *kFolderName = L"nvidia-dlss5";
constexpr const wchar_t *kFileName = L"nvngx_dlssnr.dll";
constexpr const wchar_t *kRemoved = L"removed";
constexpr const wchar_t *kChosen = L"chosen"; // (says which version was last given)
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
			std::filesystem::remove_all(place, ec);
		return;
	}
	// The version last given (the newest, should that not be known). The others go, and what a
	// copy that was cut short left.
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
	for(std::filesystem::directory_iterator it(place, ec), end; !ec && it != end; it.increment(ec))
	{
		if(it->path() != folder_ && it->path().filename() != kChosen)
			others.push_back(it->path());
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

void Dlss5Kit::Add(const std::filesystem::path &file)
{
	if(phase_ == Phase::Adding)
		return;
	phase_ = Phase::Adding;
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
				std::ofstream(place / kChosen, std::ios::trunc) << Dlss5VersionText(found.version);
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
			}
			else
			{
				LogWarn("dlss5", "The file given for DLSS 5 cannot be used ({}, version {})", found.error, Dlss5VersionText(found.version));
				error_ = found.error;
				// (the one that was there before still is)
				phase_ = folder_.empty() ? Phase::Error : Phase::Ready;
			}
			Changed();
		});
	}).detach();
}

std::wstring Dlss5Kit::Folder()
{
	// (while another file is looked at, the one that is there goes on being used)
	if(checked_ && (phase_ == Phase::Ready || phase_ == Phase::Adding))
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
					LogWarn("dlss5", "The library of DLSS 5 is not what it was ({}): it is to be given again", found.error);
					phase_ = Phase::Error;
					error_ = "changed";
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
	const char *state = phase_ == Phase::Ready ? "ready" : phase_ == Phase::Adding ? "adding" : phase_ == Phase::Error ? "error" : "absent";
	return { { "state", state }, { "version", folder_.empty() ? json(nullptr) : json(Dlss5VersionText(version_)) }, { "diskBytes", folder_.empty() ? 0 : size_ },
		{ "error", error_.empty() ? json(nullptr) : json(error_) } };
}

void Dlss5Kit::Remove()
{
	if(cancel_)
		cancel_->store(true);
	checked_ = checking_ = false;
	error_.clear();
	phase_ = Phase::Absent;
	folder_.clear();
	version_ = {};
	size_ = 0;
	std::error_code ec;
	std::filesystem::remove_all(Place(), ec);
	if(std::filesystem::exists(Place(), ec))
	{
		// (it is in use until this program ends)
		std::ofstream(Place() / kRemoved) << "removed";
		LogInfo("dlss5", "The library of DLSS 5 will be deleted at the next start");
	}
	Changed();
}

} // namespace psr
