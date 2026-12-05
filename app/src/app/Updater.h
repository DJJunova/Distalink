#pragma once

#include "util/Json.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace psr {

/// What installs a downloaded version once the application has closed: the
/// installer cannot replace a program that is running, and it refuses to start
/// while the application holds its single-instance mutex (see main.cpp).
struct UpdateInstall
{
	std::filesystem::path installer;
	/// What the installer must still hash to when it is started (checked again then:
	/// the folder it waits in belongs to the user).
	std::string sha256;
	std::wstring parameters;
	std::string version;
};

/// New versions of the application, from the releases published on GitHub.
///
/// Asks GitHub for the latest release, compares its version with this one,
/// downloads its installer (and the NVIDIA module's when that module is installed
/// here), checks every file against the SHA-256 GitHub publishes for it, and
/// prepares the command that installs them. Nothing is installed by this class:
/// the application decides when (never during a stream). Each network operation
/// runs on a thread of its own that is never waited for (closing the application
/// must not hang on a slow server): it only touches its own copies, and hands its
/// result to the main thread, where the state lives, unless Stop came first. Main
/// thread only, except the static network functions.
class Updater
{
public:
	enum class Phase { Idle, Checking, UpToDate, Available, Downloading, Ready, Error };

	struct Callbacks
	{
		/// What the interface shows changed.
		std::function<void()> changed;
		/// A check found a newer version (also when it was already known).
		std::function<void(const std::string &version, bool manual)> found;
		/// The new version is downloaded and checked: it can be installed.
		std::function<void(const std::string &version)> ready;
	};

	Updater();
	~Updater();
	Updater(const Updater &) = delete;
	Updater &operator=(const Updater &) = delete;

	void Init(Callbacks callbacks);
	/// Abandons the network work (shutdown): a download in progress stops, and
	/// nothing more comes back from an operation still running.
	void Stop();

	/// Asks GitHub for the latest version. manual: asked by the user (a button).
	void Check(bool manual);
	/// Downloads the version found by the last check (nothing when it is already there).
	void Download();

	Phase GetPhase() const { return phase_; }
	bool Busy() const { return phase_ == Phase::Checking || phase_ == Phase::Downloading; }
	bool Found() const { return phase_ == Phase::Available || phase_ == Phase::Downloading || phase_ == Phase::Ready; }
	const std::string &LatestVersion() const { return release_.version; }
	/// This copy came from the installer (not a development build, not a portable
	/// copy): it can install a new version over itself.
	bool CanInstall() const { return canInstall_; }
	bool InstallAtExit() const { return installAtExit_; }
	void SetInstallAtExit(bool on);
	/// The command that installs the downloaded version (Ready only). relaunch:
	/// the installer starts Distalink again once it is done.
	std::optional<UpdateInstall> InstallCommand(bool relaunch) const;

	json ToJson() const;

	/// "1.2.3" against "1.2.10": negative, zero or positive. Missing parts count as 0.
	static int CompareVersions(const std::string &a, const std::string &b);

private:
	struct Asset
	{
		std::string name;
		std::string url;
		std::string sha256;
		int64_t size = 0;
	};
	struct Release
	{
		std::string version;
		std::string pageUrl;
		std::string notes;
		int64_t publishedAtMs = 0;
		Asset program;
		Asset module;
	};
	struct CheckResult;
	struct DownloadResult;

	void Set(Phase phase);
	void Fail(std::string code, std::string message);
	void OnChecked(const CheckResult &result, bool manual);
	void OnDownloaded(const DownloadResult &result);
	std::filesystem::path Folder() const;

	// ---- network threads
	static CheckResult FetchLatest(const std::string &currentVersion, const std::atomic<bool> *cancel);
	static DownloadResult Fetch(const std::vector<Asset> &assets, const std::filesystem::path &folder,
			const std::shared_ptr<std::atomic<bool>> &cancel, const std::function<void(int64_t)> &progress);

	Callbacks callbacks_;
	std::shared_ptr<std::atomic<bool>> cancel_;
	Phase phase_ = Phase::Idle;
	Release release_;
	bool moduleInstalled_ = false;
	bool canInstall_ = false;
	bool installAtExit_ = false;
	/// A download was ready when the current check started: what the check finds
	/// (the same version, or no answer) does not throw it away.
	bool readyBeforeCheck_ = false;
	int64_t checkedAtMs_ = 0;
	int64_t downloadedBytes_ = 0;
	int64_t totalBytes_ = 0;
	std::string errorCode_;
	std::string errorMessage_;
	/// The downloaded files (Ready).
	std::filesystem::path programFile_;
	std::filesystem::path moduleFile_;
	std::string programSha256_;
	std::string moduleSha256_;
};

/// Starts an installation prepared by Updater::InstallCommand. To be called once
/// the application has released its single-instance mutex.
bool LaunchUpdateInstaller(const UpdateInstall &install);

} // namespace psr
