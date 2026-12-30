#pragma once

#include "app/Dlss5File.h"
#include "util/Json.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace psr {

/// The library of DLSS 5 (see render/NeuralRender): nvngx_dlssnr.dll. NVIDIA publishes no kit
/// that holds it: it comes with the games that use DLSS 5, and is neither Distalink's to give nor
/// to download. The user points at theirs, and a copy of it is kept in their local data.
///
/// Only NVIDIA's own file is taken: it must carry NVIDIA's signature, intact, say of itself that
/// it is that library, and be of a version games were released with. The copy is checked again
/// before it is first used in each run.
///
/// Copying and checking run on a thread of their own that is never waited for (the file is
/// some 270 MB). Main thread only.
class Dlss5Kit
{
public:
	enum class Phase { Absent, Adding, Ready, Error };

	~Dlss5Kit();
	/// changed: what ToJson or Folder says is no longer the same.
	void Init(std::function<void()> changed);
	void Stop();

	/// Checks the file the user points at, and keeps a copy of it. The one that is there
	/// already stays until the new one is.
	void Add(const std::filesystem::path &file);
	/// Deletes the copy (the caller has given it back first).
	void Remove();

	Phase GetPhase() const { return phase_; }
	/// Where the library is; empty as long as it is not there and checked. The first call has it
	/// checked, which takes a moment: `changed` comes when it is done.
	std::wstring Folder();
	json ToJson() const;

private:
	static std::filesystem::path Place();
	void Changed();

	std::function<void()> changed_;
	std::shared_ptr<std::atomic<bool>> cancel_;
	Phase phase_ = Phase::Absent;
	std::filesystem::path folder_; // of the version kept
	Dlss5Version version_{};
	int64_t size_ = 0;
	bool checked_ = false;
	bool checking_ = false;
	std::string error_;
};

} // namespace psr
