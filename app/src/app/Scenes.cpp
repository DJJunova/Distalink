#include "app/Scenes.h"

#include "util/Log.h"
#include "util/Picture.h"
#include "util/Strings.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <iterator>
#include <vector>

namespace psr {

namespace {

constexpr char kKept[] = "console-";
constexpr char kSmall[] = "-small";
/// The small pictures: for a list of consoles, at twice its size.
constexpr int kSmallWidth = 480;
constexpr int kSmallHeight = 270;

/// Those of the captures are shown larger.
constexpr int kCaptureWidth = 640;
constexpr int kCaptureHeight = 360;

/// Those that come with the interface (ui/assets/scenes).
constexpr const char *kGiven[] = { "valley", "dunes", "sails", "city" };

int64_t WrittenMs(const std::filesystem::path &file)
{
	WIN32_FILE_ATTRIBUTE_DATA data{};
	if(!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data))
		return 0;
	const ULARGE_INTEGER value{ { data.ftLastWriteTime.dwLowDateTime, data.ftLastWriteTime.dwHighDateTime } };
	return static_cast<int64_t>(value.QuadPart / 10000ULL) - 11644473600000LL; // (from 100 ns since 1601)
}

uint32_t Mixed(const std::string &text)
{
	uint32_t hash = 2166136261u;
	for(const char c : text)
		hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
	return hash;
}

} // namespace

void Scenes::Init(std::filesystem::path folder, std::filesystem::path comesWith)
{
	folder_ = std::move(folder);
	comesWith_ = std::move(comesWith);
	std::error_code ec;
	std::filesystem::create_directories(folder_, ec);
	for(std::filesystem::directory_iterator it(folder_, ec), end; !ec && it != end; it.increment(ec))
	{
		const std::string name = Narrow(it->path().filename().wstring());
		if(name.ends_with(".new.jpg"))
		{
			std::error_code ignored;
			std::filesystem::remove(it->path(), ignored); // (a write that was cut short)
		}
		else if(name.starts_with(kKept) && name.ends_with(".jpg") && !name.ends_with(std::string(kSmall) + ".jpg"))
			kept_[name] = WrittenMs(it->path());
	}
	ownAt_ = WrittenMs(OwnFile());
}

int64_t Scenes::At(const std::string &consoleId) const
{
	const auto it = kept_.find(Name(consoleId, false));
	return it == kept_.end() ? 0 : it->second;
}

std::string Scenes::Name(const std::string &consoleId, bool small_)
{
	// (an identifier can hold an address typed by hand: what a file cannot be called is
	// replaced, and the whole told apart by a number of its own)
	std::string safe;
	for(const char c : consoleId.substr(0, 40))
		safe.push_back(isalnum(static_cast<unsigned char>(c)) || c == '-' ? c : '_');
	char number[16];
	sprintf_s(number, "-%08x", Mixed(consoleId));
	return kKept + safe + number + (small_ ? kSmall : "") + ".jpg";
}

const char *Scenes::Given(const std::string &consoleId)
{
	return kGiven[Mixed(consoleId) % std::size(kGiven)];
}

std::filesystem::path Scenes::GivenFile(const std::string &consoleId) const
{
	return comesWith_ / (std::string(Given(consoleId)) + ".jpg");
}

bool Scenes::Write(const std::filesystem::path &folder, const std::string &consoleId, const StillPicture &picture)
{
	// (the small one first: a list never shows a picture whose large one is not there yet)
	const double scale = std::max(static_cast<double>(kSmallWidth) / picture.width, static_cast<double>(kSmallHeight) / picture.height);
	const StillPicture smaller = Reduced(picture, static_cast<int>(picture.width * std::min(1.0, scale) + 0.5), static_cast<int>(picture.height * std::min(1.0, scale) + 0.5));
	return SavePicture(folder / Name(consoleId, true), smaller, 86) && SavePicture(folder / Name(consoleId, false), picture, 92);
}

std::string Scenes::CaptureName(const std::string &file, uint64_t size, int64_t writtenMs)
{
	uint64_t hash = 14695981039346656037ull;
	for(const char c : file + "|" + std::to_string(size) + "|" + std::to_string(writtenMs))
		hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
	char name[32];
	sprintf_s(name, "%016llx.jpg", static_cast<unsigned long long>(hash));
	return name;
}

bool Scenes::WriteCapture(const std::filesystem::path &capture, const std::filesystem::path &to)
{
	const auto picture = LoadPicture(capture, kCaptureWidth, kCaptureHeight);
	if(!picture)
		return false;
	std::error_code ec;
	std::filesystem::create_directories(to.parent_path(), ec);
	return SavePicture(to, *picture, 84);
}

void Scenes::SweepCaptures(const std::filesystem::path &folder, const std::vector<std::string> &names)
{
	std::error_code ec;
	std::vector<std::filesystem::path> old;
	for(std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
	{
		if(std::find(names.begin(), names.end(), Narrow(it->path().filename().wstring())) == names.end())
			old.push_back(it->path());
	}
	for(const auto &file : old)
		std::filesystem::remove(file, ec);
}

void Scenes::Reread(const std::string &consoleId)
{
	if(const int64_t at = WrittenMs(File(consoleId)); at != 0)
		kept_[Name(consoleId, false)] = at;
	else
		kept_.erase(Name(consoleId, false));
}

void Scenes::Remove(const std::string &consoleId)
{
	std::error_code ec;
	std::filesystem::remove(folder_ / Name(consoleId, false), ec);
	std::filesystem::remove(folder_ / Name(consoleId, true), ec);
	kept_.erase(Name(consoleId, false));
}

void Scenes::RemoveKept()
{
	std::error_code ec;
	std::vector<std::filesystem::path> files;
	for(std::filesystem::directory_iterator it(folder_, ec), end; !ec && it != end; it.increment(ec))
	{
		if(Narrow(it->path().filename().wstring()).starts_with(kKept))
			files.push_back(it->path());
	}
	for(const auto &file : files)
		std::filesystem::remove(file, ec);
	kept_.clear();
	LogInfo("app", "The pictures kept of the consoles were deleted ({} files)", files.size());
}

void Scenes::RemoveOwn()
{
	std::error_code ec;
	std::filesystem::remove(OwnFile(), ec);
	ownAt_ = 0;
}

} // namespace psr
