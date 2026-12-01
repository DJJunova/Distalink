#include "app/Updater.h"

#include "app/MainThread.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <format>
#include <fstream>
#include <thread>
#include <vector>

namespace psr {

namespace {

// The releases of the application. Only what GitHub serves over HTTPS is trusted:
// the version, the files and their SHA-256 come from the same answer.
constexpr const wchar_t *kLatestReleaseUrl = L"https://api.github.com/repos/DJJunova/Distalink/releases/latest";
constexpr size_t kMaxNotes = 6000;
constexpr int64_t kProgressEveryMs = 200;

class InternetHandle
{
public:
	explicit InternetHandle(HINTERNET handle = nullptr) : handle_(handle) {}
	~InternetHandle()
	{
		if(handle_)
			WinHttpCloseHandle(handle_);
	}
	InternetHandle(const InternetHandle &) = delete;
	InternetHandle &operator=(const InternetHandle &) = delete;
	HINTERNET Get() const { return handle_; }
	explicit operator bool() const { return handle_ != nullptr; }

private:
	HINTERNET handle_;
};

std::string WinError(const char *what)
{
	return std::format("{} failed ({})", what, GetLastError());
}

/// One HTTPS GET. The body goes to sink as it arrives (false from sink stops it).
/// Redirections are followed, never towards plain HTTP. Returns false when the
/// exchange itself failed (error says why); status is the HTTP status otherwise.
bool HttpsGet(const std::wstring &url, const std::wstring &headers, const std::function<bool(const uint8_t *, size_t)> &sink,
		int &status, int64_t &length, std::string &error, const std::atomic<bool> *cancel)
{
	status = 0;
	length = -1;
	std::array<wchar_t, 256> host{};
	std::array<wchar_t, 4096> path{};
	std::array<wchar_t, 4096> extra{};
	URL_COMPONENTS parts{};
	parts.dwStructSize = sizeof(parts);
	parts.lpszHostName = host.data();
	parts.dwHostNameLength = static_cast<DWORD>(host.size());
	parts.lpszUrlPath = path.data();
	parts.dwUrlPathLength = static_cast<DWORD>(path.size());
	parts.lpszExtraInfo = extra.data();
	parts.dwExtraInfoLength = static_cast<DWORD>(extra.size());
	if(!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
	{
		error = "not an https address";
		return false;
	}
	const std::wstring target = std::wstring(path.data(), parts.dwUrlPathLength) + std::wstring(extra.data(), parts.dwExtraInfoLength);

	// The proxy of the system, as the browsers use it.
	InternetHandle session(WinHttpOpen(L"Distalink", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
	if(!session)
	{
		error = WinError("WinHttpOpen");
		return false;
	}
	WinHttpSetTimeouts(session.Get(), 15000, 15000, 30000, 30000);
	DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
	DWORD withTls13 = protocols | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
	if(!WinHttpSetOption(session.Get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &withTls13, sizeof(withTls13)))
#endif
		WinHttpSetOption(session.Get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));

	InternetHandle connection(WinHttpConnect(session.Get(), std::wstring(host.data(), parts.dwHostNameLength).c_str(), parts.nPort, 0));
	if(!connection)
	{
		error = WinError("WinHttpConnect");
		return false;
	}
	InternetHandle request(WinHttpOpenRequest(connection.Get(), L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
			WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
	if(!request)
	{
		error = WinError("WinHttpOpenRequest");
		return false;
	}
	DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
	WinHttpSetOption(request.Get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));

	const wchar_t *extraHeaders = headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str();
	const DWORD extraLength = headers.empty() ? 0 : static_cast<DWORD>(-1L);
	if(!WinHttpSendRequest(request.Get(), extraHeaders, extraLength, WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
	{
		error = WinError("WinHttpSendRequest");
		return false;
	}
	if(!WinHttpReceiveResponse(request.Get(), nullptr))
	{
		error = WinError("WinHttpReceiveResponse");
		return false;
	}
	DWORD code = 0;
	DWORD size = sizeof(code);
	WinHttpQueryHeaders(request.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size,
			WINHTTP_NO_HEADER_INDEX);
	status = static_cast<int>(code);
	std::array<wchar_t, 32> lengthText{};
	DWORD lengthSize = static_cast<DWORD>(lengthText.size() * sizeof(wchar_t));
	if(WinHttpQueryHeaders(request.Get(), WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lengthText.data(), &lengthSize,
			   WINHTTP_NO_HEADER_INDEX))
		length = _wtoi64(lengthText.data());
	if(status != 200)
		return true;

	std::vector<uint8_t> buffer(64 * 1024);
	for(;;)
	{
		if(cancel && cancel->load())
		{
			error = "cancelled";
			return false;
		}
		DWORD read = 0;
		if(!WinHttpReadData(request.Get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read))
		{
			error = WinError("WinHttpReadData");
			return false;
		}
		if(read == 0)
			return true;
		if(!sink(buffer.data(), read))
		{
			error = "the file could not be written";
			return false;
		}
	}
}

class Sha256
{
public:
	Sha256()
	{
		if(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
			BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0);
	}
	~Sha256()
	{
		if(hash_)
			BCryptDestroyHash(hash_);
		if(algorithm_)
			BCryptCloseAlgorithmProvider(algorithm_, 0);
	}
	Sha256(const Sha256 &) = delete;
	Sha256 &operator=(const Sha256 &) = delete;

	bool Ok() const { return hash_ != nullptr; }
	void Add(const uint8_t *data, size_t size)
	{
		if(hash_)
			BCryptHashData(hash_, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0);
	}
	std::string Hex()
	{
		std::array<uint8_t, 32> digest{};
		if(!hash_ || BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0)
			return {};
		return HexEncode(digest.data(), digest.size());
	}

private:
	BCRYPT_ALG_HANDLE algorithm_ = nullptr;
	BCRYPT_HASH_HANDLE hash_ = nullptr;
};

/// SHA-256 of a whole file, in lower-case hexadecimal (empty when it cannot be read).
std::string FileSha256(const std::filesystem::path &file)
{
	std::ifstream in(file, std::ios::binary);
	Sha256 hash;
	if(!in || !hash.Ok())
		return {};
	std::vector<char> buffer(256 * 1024);
	while(in)
	{
		in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
		const std::streamsize got = in.gcount();
		if(got > 0)
			hash.Add(reinterpret_cast<const uint8_t *>(buffer.data()), static_cast<size_t>(got));
	}
	return hash.Hex();
}

bool IsHex64(std::string_view text)
{
	return text.size() == 64 && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

/// The SHA-256 written next to a file name in the release notes ("<hash>  <name>",
/// "<name>: <hash>", a table...): the first 64-digit hexadecimal word of a line that
/// names the file. Only used when GitHub gives no digest for the file itself.
std::string Sha256FromNotes(const std::string &notes, const std::string &name)
{
	const std::string wanted = ToLower(name);
	size_t start = 0;
	while(start < notes.size())
	{
		size_t end = notes.find('\n', start);
		if(end == std::string::npos)
			end = notes.size();
		const std::string line = notes.substr(start, end - start);
		if(ToLower(line).find(wanted) != std::string::npos)
		{
			size_t i = 0;
			while(i < line.size())
			{
				while(i < line.size() && !std::isxdigit(static_cast<unsigned char>(line[i])))
					i++;
				size_t j = i;
				while(j < line.size() && std::isxdigit(static_cast<unsigned char>(line[j])))
					j++;
				if(IsHex64(std::string_view(line).substr(i, j - i)))
					return ToLower(line.substr(i, j - i));
				i = j;
			}
		}
		start = end + 1;
	}
	return {};
}

/// "2026-11-30T22:30:15Z" in milliseconds since 1970 (0 when it does not read).
int64_t ParseIsoTime(const std::string &text)
{
	std::tm parts{};
	if(sscanf_s(text.c_str(), "%d-%d-%dT%d:%d:%d", &parts.tm_year, &parts.tm_mon, &parts.tm_mday, &parts.tm_hour, &parts.tm_min,
			   &parts.tm_sec) != 6)
		return 0;
	parts.tm_year -= 1900;
	parts.tm_mon -= 1;
	const time_t seconds = _mkgmtime(&parts);
	return seconds < 0 ? 0 : static_cast<int64_t>(seconds) * 1000;
}

std::string VersionOfTag(std::string tag)
{
	if(!tag.empty() && (tag[0] == 'v' || tag[0] == 'V'))
		tag.erase(0, 1);
	return tag;
}

/// An installer of our own, by the name every release gives it.
bool SameName(const std::string &a, const std::string &b)
{
	return ToLower(a) == ToLower(b);
}

/// The version this copy is. DISTALINK_UPDATE_AS pretends another one, for a test run
/// that follows the whole update path against the real releases.
std::string CurrentVersion()
{
	wchar_t value[64] = {};
	const DWORD length = GetEnvironmentVariableW(L"DISTALINK_UPDATE_AS", value, static_cast<DWORD>(std::size(value)));
	if(length > 0 && length < std::size(value))
		return Narrow(std::wstring(value, length));
	return PSR_VERSION;
}

bool AnyUninstaller(const std::filesystem::path &folder)
{
	std::error_code ec;
	for(const auto &entry : std::filesystem::directory_iterator(folder, ec))
	{
		const std::wstring name = entry.path().filename().wstring();
		if(name.size() > 10 && _wcsnicmp(name.c_str(), L"unins", 5) == 0 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0)
			return true;
	}
	return false;
}

} // namespace

struct Updater::CheckResult
{
	bool ok = false;
	std::string error;
	std::string message;
	Release release;
};

struct Updater::DownloadResult
{
	bool ok = false;
	std::string error;
	std::string message;
	std::filesystem::path program;
	std::filesystem::path module;
	std::string programSha256;
	std::string moduleSha256;
};

Updater::Updater() : cancel_(std::make_shared<std::atomic<bool>>(false))
{
}

Updater::~Updater()
{
	Stop();
}

void Updater::Init(Callbacks callbacks)
{
	callbacks_ = std::move(callbacks);
	const std::filesystem::path exeDir = Paths::ExeDir();
	std::error_code ec;
	moduleInstalled_ = std::filesystem::exists(exeDir / L"nvidia" / L"distalink_nvidia.dll", ec);
	// Only a copy the installer put in place can install the next one over itself.
	canInstall_ = !Paths::Portable() && AnyUninstaller(exeDir);
}

void Updater::Stop()
{
	cancel_->store(true);
}

std::filesystem::path Updater::Folder() const
{
	return Paths::LocalDir() / L"updates";
}

void Updater::Set(Phase phase)
{
	phase_ = phase;
	if(callbacks_.changed)
		callbacks_.changed();
}

void Updater::Fail(std::string code, std::string message)
{
	errorCode_ = std::move(code);
	errorMessage_ = std::move(message);
	Set(Phase::Error);
}

void Updater::SetInstallAtExit(bool on)
{
	if(installAtExit_ == on)
		return;
	installAtExit_ = on;
	if(callbacks_.changed)
		callbacks_.changed();
}

int Updater::CompareVersions(const std::string &a, const std::string &b)
{
	auto parts = [](const std::string &text) {
		std::array<long, 4> out{};
		size_t index = 0;
		size_t i = 0;
		while(i < text.size() && index < out.size())
		{
			if(!std::isdigit(static_cast<unsigned char>(text[i])))
				break;
			long value = 0;
			while(i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])))
				value = value * 10 + (text[i++] - '0');
			out[index++] = value;
			if(i < text.size() && text[i] == '.')
				i++;
			else
				break;
		}
		return out;
	};
	const auto x = parts(a);
	const auto y = parts(b);
	for(size_t i = 0; i < x.size(); i++)
		if(x[i] != y[i])
			return x[i] < y[i] ? -1 : 1;
	return 0;
}

// ------------------------------------------------------------------ check

void Updater::Check(bool manual)
{
	if(Busy())
		return;
	errorCode_.clear();
	errorMessage_.clear();
	Set(Phase::Checking);
	LogInfo("update", "Looking for a new version{}", manual ? " (asked)" : "");
	const std::shared_ptr<std::atomic<bool>> cancel = cancel_;
	std::thread([this, manual, cancel] {
		SetThreadDescription(GetCurrentThread(), L"Distalink update check");
		CheckResult result = FetchLatest(CurrentVersion(), cancel.get());
		if(!cancel->load())
			MainThread::Post([this, result = std::move(result), manual] { OnChecked(result, manual); });
	}).detach();
}

Updater::CheckResult Updater::FetchLatest(const std::string &currentVersion, const std::atomic<bool> *cancel)
{
	CheckResult result;
	std::string body;
	int status = 0;
	int64_t length = 0;
	const std::wstring headers = Widen(std::format("Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n"
												   "User-Agent: Distalink/{}\r\n",
			currentVersion));
	const bool done = HttpsGet(
			kLatestReleaseUrl, headers,
			[&body](const uint8_t *data, size_t size) {
				if(body.size() + size > 4u * 1024u * 1024u)
					return false;
				body.append(reinterpret_cast<const char *>(data), size);
				return true;
			},
			status, length, result.message, cancel);
	if(!done || status != 200)
	{
		result.error = "network";
		if(done)
			result.message = std::format("HTTP {}", status);
		return result;
	}
	const json release = json::parse(body, nullptr, false);
	if(!release.is_object())
	{
		result.error = "network";
		result.message = "unreadable answer";
		return result;
	}
	Release &out = result.release;
	out.version = VersionOfTag(JsonString(release, "tag_name"));
	out.pageUrl = JsonString(release, "html_url");
	out.notes = TruncateUtf8(JsonString(release, "body"), kMaxNotes);
	out.publishedAtMs = ParseIsoTime(JsonString(release, "published_at"));
	if(out.version.empty())
	{
		result.error = "network";
		result.message = "no version in the answer";
		return result;
	}
	const std::string programName = std::format("Distalink-{}-Setup.exe", out.version);
	const std::string moduleName = std::format("Distalink-NVIDIA-{}-Setup.exe", out.version);
	if(release.contains("assets") && release["assets"].is_array())
	{
		for(const json &asset : release["assets"])
		{
			Asset item;
			item.name = JsonString(asset, "name");
			item.url = JsonString(asset, "browser_download_url");
			item.size = JsonValue<int64_t>(asset, "size", 0);
			const std::string digest = JsonString(asset, "digest");
			if(StartsWith(digest, "sha256:") && IsHex64(std::string_view(digest).substr(7)))
				item.sha256 = ToLower(digest.substr(7));
			else
				item.sha256 = Sha256FromNotes(out.notes, item.name);
			if(!StartsWith(item.url, "https://"))
				continue;
			if(SameName(item.name, programName))
				out.program = item;
			else if(SameName(item.name, moduleName))
				out.module = item;
		}
	}
	result.ok = true;
	return result;
}

void Updater::OnChecked(const CheckResult &result, bool manual)
{
	checkedAtMs_ = EpochMs();
	if(!result.ok)
	{
		LogWarn("update", "The check failed: {}", result.message);
		Fail(result.error, result.message);
		return;
	}
	if(CompareVersions(result.release.version, CurrentVersion()) <= 0)
	{
		LogInfo("update", "Distalink is up to date ({} published)", result.release.version);
		release_ = Release{};
		Set(Phase::UpToDate);
		return;
	}
	const bool same = release_.version == result.release.version;
	// The files downloaded for this version are still good.
	const bool keepReady = same && phase_ == Phase::Ready;
	release_ = result.release;
	LogInfo("update", "Version {} is available (installer {}, NVIDIA module {})", release_.version,
			release_.program.name.empty() ? "missing" : "published", release_.module.name.empty() ? "not published" : "published");
	if(!keepReady)
	{
		totalBytes_ = release_.program.size + (moduleInstalled_ ? release_.module.size : 0);
		downloadedBytes_ = 0;
		Set(Phase::Available);
	}
	else if(callbacks_.changed)
		callbacks_.changed();
	if(callbacks_.found)
		callbacks_.found(release_.version, manual);
}

// ------------------------------------------------------------------ download

void Updater::Download()
{
	if(phase_ != Phase::Available && phase_ != Phase::Error)
		return;
	if(release_.version.empty())
		return;
	if(release_.program.name.empty())
	{
		Fail("noAsset", "no installer in this release");
		return;
	}
	std::vector<Asset> assets = { release_.program };
	if(moduleInstalled_ && !release_.module.name.empty())
		assets.push_back(release_.module);
	for(const Asset &asset : assets)
	{
		if(asset.sha256.empty())
		{
			// Nothing to check the file against: it is not installed.
			Fail("verify", "no SHA-256 published for " + asset.name);
			return;
		}
	}
	errorCode_.clear();
	errorMessage_.clear();
	downloadedBytes_ = 0;
	totalBytes_ = 0;
	for(const Asset &asset : assets)
		totalBytes_ += asset.size;
	Set(Phase::Downloading);
	LogInfo("update", "Downloading version {}", release_.version);

	const std::filesystem::path folder = Folder();
	const std::shared_ptr<std::atomic<bool>> cancel = cancel_;
	std::thread([this, assets, folder, cancel] {
		SetThreadDescription(GetCurrentThread(), L"Distalink update download");
		DownloadResult result = Fetch(assets, folder, cancel, [this, cancel](int64_t bytes) {
			if(cancel->load())
				return;
			MainThread::Post([this, bytes] {
				if(phase_ != Phase::Downloading)
					return;
				downloadedBytes_ = bytes;
				if(callbacks_.changed)
					callbacks_.changed();
			});
		});
		if(!cancel->load())
			MainThread::Post([this, result = std::move(result)] { OnDownloaded(result); });
	}).detach();
}

Updater::DownloadResult Updater::Fetch(const std::vector<Asset> &assets, const std::filesystem::path &folder,
		const std::shared_ptr<std::atomic<bool>> &cancel, const std::function<void(int64_t)> &progress)
{
	DownloadResult result;
	std::error_code ec;
	std::filesystem::create_directories(folder, ec);
	// Only the files of this version stay in the folder.
	for(const auto &entry : std::filesystem::directory_iterator(folder, ec))
	{
		const std::string name = Narrow(entry.path().filename().wstring());
		const bool wanted = std::any_of(assets.begin(), assets.end(), [&](const Asset &a) { return SameName(a.name, name); });
		if(!wanted && entry.is_regular_file(ec) && name != "install.log")
			std::filesystem::remove(entry.path(), ec);
	}

	int64_t before = 0;
	int64_t lastReportMs = 0;
	for(size_t index = 0; index < assets.size(); index++)
	{
		const Asset &asset = assets[index];
		const std::filesystem::path file = folder / Widen(asset.name);
		// Already here from an earlier run, whole and right.
		if(std::filesystem::file_size(file, ec) == static_cast<uintmax_t>(asset.size) && !ec && FileSha256(file) == asset.sha256)
		{
			before += asset.size;
			progress(before);
		}
		else
		{
			const std::filesystem::path part = folder / Widen(asset.name + ".part");
			std::ofstream out(part, std::ios::binary | std::ios::trunc);
			if(!out)
			{
				result.error = "disk";
				result.message = "cannot write " + Narrow(part.wstring());
				return result;
			}
			Sha256 hash;
			int64_t received = 0;
			int status = 0;
			int64_t length = 0;
			const bool done = HttpsGet(
					Widen(asset.url), Widen(std::format("User-Agent: Distalink/{}\r\n", PSR_VERSION)),
					[&](const uint8_t *data, size_t size) {
						out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
						if(!out)
							return false;
						hash.Add(data, size);
						received += static_cast<int64_t>(size);
						const int64_t now = SteadyMs();
						if(now - lastReportMs >= kProgressEveryMs)
						{
							lastReportMs = now;
							progress(before + received);
						}
						return true;
					},
					status, length, result.message, cancel.get());
			out.close();
			if(!done || status != 200 || !out)
			{
				std::filesystem::remove(part, ec);
				result.error = cancel->load() ? "cancelled" : (done && status == 200) ? "disk" : "network";
				if(done && status != 200)
					result.message = std::format("HTTP {} for {}", status, asset.name);
				return result;
			}
			const std::string digest = hash.Hex();
			if((asset.size > 0 && received != asset.size) || digest != asset.sha256)
			{
				std::filesystem::remove(part, ec);
				result.error = "verify";
				result.message = std::format("{}: {} bytes, SHA-256 {} instead of {}", asset.name, received, digest, asset.sha256);
				return result;
			}
			std::filesystem::rename(part, file, ec);
			if(ec)
			{
				std::filesystem::remove(part, ec);
				result.error = "disk";
				result.message = "cannot rename " + asset.name;
				return result;
			}
			before += asset.size;
			progress(before);
		}
		if(index == 0)
		{
			result.program = file;
			result.programSha256 = asset.sha256;
		}
		else
		{
			result.module = file;
			result.moduleSha256 = asset.sha256;
		}
	}
	result.ok = true;
	return result;
}

void Updater::OnDownloaded(const DownloadResult &result)
{
	if(phase_ != Phase::Downloading)
		return;
	if(!result.ok)
	{
		if(result.error == "cancelled")
			return;
		LogWarn("update", "The download failed: {}", result.message);
		Fail(result.error, result.message);
		return;
	}
	programFile_ = result.program;
	moduleFile_ = result.module;
	programSha256_ = result.programSha256;
	moduleSha256_ = result.moduleSha256;
	downloadedBytes_ = totalBytes_;
	LogInfo("update", "Version {} is downloaded and checked{}", release_.version, moduleFile_.empty() ? "" : " (with the NVIDIA module)");
	Set(Phase::Ready);
	if(callbacks_.ready)
		callbacks_.ready(release_.version);
}

// ------------------------------------------------------------------ install

std::optional<UpdateInstall> Updater::InstallCommand(bool relaunch) const
{
	if(phase_ != Phase::Ready || programFile_.empty() || !canInstall_)
		return std::nullopt;
	UpdateInstall install;
	install.installer = programFile_;
	install.sha256 = programSha256_;
	install.version = release_.version;
	// Silent: a progress window and no question. The installer keeps the choices made
	// at the first installation (folder, shortcuts, firewall rule), installs the NVIDIA
	// module downloaded with it, and starts Distalink again when asked to.
	install.parameters = L"/SILENT /SUPPRESSMSGBOXES /NORESTART /LOG=\"" + (Folder() / L"install.log").wstring() + L"\"";
	if(relaunch)
		install.parameters += L" /RELAUNCH=1";
	// (the installer checks the module's SHA-256 itself before starting it)
	if(!moduleFile_.empty())
		install.parameters += L" /MODULE=\"" + moduleFile_.wstring() + L"\" /MODULESHA256=" + Widen(moduleSha256_);
	return install;
}

bool LaunchUpdateInstaller(const UpdateInstall &install)
{
	// The same file as the one checked after the download, or nothing.
	if(install.sha256.empty() || FileSha256(install.installer) != install.sha256)
		return false;
	SHELLEXECUTEINFOW info{};
	info.cbSize = sizeof(info);
	info.fMask = SEE_MASK_NOASYNC;
	info.lpVerb = L"open";
	info.lpFile = install.installer.c_str();
	info.lpParameters = install.parameters.c_str();
	info.lpDirectory = install.installer.parent_path().c_str();
	info.nShow = SW_SHOWNORMAL;
	return ShellExecuteExW(&info) != FALSE;
}

// ------------------------------------------------------------------ state

json Updater::ToJson() const
{
	static const char *names[] = { "idle", "checking", "upToDate", "available", "downloading", "ready", "error" };
	json out = { { "state", names[static_cast<int>(phase_)] },
		{ "current", CurrentVersion() },
		{ "canInstall", canInstall_ },
		{ "installAtExit", installAtExit_ && phase_ == Phase::Ready } };
	if(checkedAtMs_)
		out["checkedAt"] = checkedAtMs_;
	if(!release_.version.empty())
	{
		out["latest"] = release_.version;
		out["url"] = release_.pageUrl;
		out["notes"] = release_.notes;
		if(release_.publishedAtMs)
			out["publishedAt"] = release_.publishedAtMs;
		out["module"] = moduleInstalled_ && !release_.module.name.empty();
		out["sizeBytes"] = release_.program.size + (moduleInstalled_ ? release_.module.size : 0);
	}
	if(phase_ == Phase::Downloading)
		out["progress"] = totalBytes_ > 0 ? std::clamp(static_cast<double>(downloadedBytes_) / static_cast<double>(totalBytes_), 0.0, 1.0) : 0.0;
	if(phase_ == Phase::Error)
	{
		out["error"] = errorCode_;
		out["message"] = errorMessage_;
	}
	return out;
}

} // namespace psr
