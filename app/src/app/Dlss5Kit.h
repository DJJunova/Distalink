#pragma once

#include "app/Dlss5File.h"
#include "app/PackagePart.h"
#include "util/Json.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace psr {

/// The library of DLSS 5 (see render/NeuralRender): nvngx_dlssnr.dll. It is NVIDIA's, in none of
/// the kits whose files others may hand on: Distalink does not carry it. But NVIDIA publishes it,
/// inside RTX Remix, and that is where the user's computer fetches it, that file alone, under the
/// licence of NVIDIA's RTX kits (the one shown before the installation).
///
/// It happens by itself on a PC that can run it, so that DLSS 5 is there like the other
/// technologies: once, a moment after the start. Never while a game is played; and on a
/// connection that is paid for by the amount, on a disk that is nearly full, or once the user
/// has deleted it, only when they choose DLSS 5. Should NVIDIA's server not answer, a file of
/// the user's does as well.
///
/// Only NVIDIA's own file is taken: the very one this version was made with when it is fetched;
/// when it is given, one that carries NVIDIA's signature, intact, says of itself that it is that
/// library, and is of a version games were released with. It is checked again before it is first
/// used in each run.
///
/// All this runs on threads of their own that are never waited for (the file is some 270 MB).
/// Main thread only.
class Dlss5Kit
{
public:
	enum class Phase { Absent, Fetching, Adding, Ready, Error };

	~Dlss5Kit();
	/// changed: what ToJson or Folder says is no longer the same.
	void Init(std::function<void()> changed);
	void Stop();

	struct Moment
	{
		int64_t ms = 0;
		bool runs = false;    // the graphics card can use it
		bool chosen = false;  // DLSS 5 is the technology chosen
		bool unasked = false; // it may be fetched before that
		bool playing = false; // the network is the game's
	};
	/// Regularly: fetches it when it is missing and wanted, out of the way of a game. true: the
	/// user waits for it, and it waits for the end of the game (said once).
	bool Tick(const Moment &now);
	/// Again, without waiting (it failed, or was deleted).
	void Retry();

	/// Checks a file the user points at, and keeps a copy of it. The one that is there already
	/// stays until the new one is.
	void Add(const std::filesystem::path &file);
	/// Deletes it (the caller has given it back first).
	void Remove();

	Phase GetPhase() const { return phase_; }
	/// Where the library is; empty as long as it is not there and checked. The first call has it
	/// checked, which takes a moment: `changed` comes when it is done.
	std::wstring Folder();
	json ToJson() const;

	/// A test has a package of its own in the place of NVIDIA's: then an automated run fetches
	/// too (never otherwise).
	static bool Tested();

private:
	static std::filesystem::path Place();
	void Changed();
	/// asked: the user waits for it.
	void Fetch(bool asked);
	void Interrupt();
	void OnFetched(const PackageAnswer &answer);
	/// The one there, if any, is at least as recent as the one that would be fetched.
	bool There() const;
	/// DLSS 5 is chosen, and there is no library for it at all.
	bool Needed() const { return chosen_ && folder_.empty(); }
	/// What NVIDIA's server gives there is not the file expected: not again by itself.
	void Refuse(bool refused);

	std::function<void()> changed_;
	std::shared_ptr<std::atomic<bool>> cancel_;
	Phase phase_ = Phase::Absent;
	std::filesystem::path folder_; // of the version kept
	Dlss5Version version_{};
	int64_t size_ = 0;
	bool checked_ = false;
	bool checking_ = false;
	std::string error_;

	int64_t received_ = 0;
	int64_t nowMs_ = 0;
	int64_t dueMs_ = 0;       // when it may next be fetched by itself (0: not known yet)
	int64_t chosenAtMs_ = 0;  // since when DLSS 5 is chosen (0: it is not)
	bool chosen_ = false;     // ... for long enough to be meant
	bool asked_ = false;      // what is being fetched was asked for
	bool waiting_ = false;    // for the end of the game, and the user knows
	bool declined_ = false;   // the user deleted it
	bool refused_ = false;    // see Refuse
};

} // namespace psr
