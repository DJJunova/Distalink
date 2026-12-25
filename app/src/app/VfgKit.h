#pragma once

#include "util/Json.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace psr {

/// The libraries of NVIDIA Video Frame Generation (see render/VideoFrameGen): four files of
/// NVIDIA's Video Effects SDK, which are NVIDIA's and not Distalink's to give. They are fetched
/// from NVIDIA's own package server, by the user's computer, once the user has asked for them
/// and accepted NVIDIA's licence; only the parts of the package that hold them (and the licence
/// itself) are downloaded. Each file must be the very one this version of Distalink was made
/// with (its SHA-256 is written here), when it arrives and again before it is first used, and is
/// kept in the user's local data.
///
/// The network and the checks run on threads of their own that are never waited for, as the
/// updater's do. Main thread only.
class VfgKit
{
public:
	enum class Phase { Absent, Downloading, Ready, Error };

	~VfgKit();
	/// changed: what ToJson or Folder says is no longer the same.
	void Init(std::function<void()> changed);
	void Stop();

	/// The user has accepted NVIDIA's licence: fetches what is missing.
	void Download();
	void Cancel();
	/// Deletes the files (the caller has given them back first).
	void Remove();

	Phase GetPhase() const { return phase_; }
	/// Where the libraries are; empty as long as they are not there and checked. The first
	/// call has them checked, which takes a moment: `changed` comes when it is done.
	std::wstring Folder();
	json ToJson() const;

	/// A graphics card this runs on (GeForce RTX 40 series and later, and the professional
	/// cards of the same generations), by its name.
	static bool RunsOn(const std::string &cardName);

private:
	struct Result
	{
		bool ok = false;
		std::string error; // "network", "disk", "verify", "cancelled"
		std::string message;
	};

	static std::filesystem::path Place();
	static bool AllThere(const std::filesystem::path &folder);
	static bool AnyLeft(const std::filesystem::path &folder);
	static Result Fetch(const std::filesystem::path &folder, const std::shared_ptr<std::atomic<bool>> &cancel, const std::function<void(int64_t)> &progress);
	void OnFetched(const Result &result);
	void Changed();

	std::function<void()> changed_;
	std::shared_ptr<std::atomic<bool>> cancel_;
	Phase phase_ = Phase::Absent;
	bool checked_ = false;
	bool checking_ = false;
	int64_t received_ = 0;
	std::string error_;
};

} // namespace psr
