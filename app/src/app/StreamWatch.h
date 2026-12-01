#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace psr {

/// The lookout ("Vigie"): keeps an eye on a stream the player is not looking at
/// (a queue, a loading screen, a download) and says when something happens
/// there: the controller vibrates, the picture changes for good, sound comes
/// back after a silence.
///
/// It is fed from three threads (Rumble: the controllers' one; Picture: the
/// render thread; the sound is read where Tick is called) and judged on the main
/// thread by Tick, about ten times a second.
class StreamWatch
{
public:
	enum class Reason { None, Rumble, Picture, Sound };

	struct Config
	{
		bool rumble = true;
		/// The share of the picture that has to change, 0 to 1; 0: the picture is not watched.
		double pictureShare = 0.3;
		bool sound = false;
	};

	/// Size of the pictures Picture() takes (what the renderer's probe makes).
	static constexpr int kWidth = 64;
	static constexpr int kHeight = 36;

	void Arm(const Config &config, int64_t nowMs);
	void Disarm();
	bool Armed() const { return armed_.load(std::memory_order_relaxed); }
	int64_t ArmedAtMs() const { return armedAtMs_; }
	const Config &Settings() const { return config_; }
	/// The picture is being watched. false once it turned out, two seconds after
	/// arming, that it moves too much for a change to mean anything (or when the
	/// configuration leaves it out). true until then.
	bool PictureWatched() const { return config_.pictureShare > 0 && pictureUsable_; }
	/// Whether that was decided yet.
	bool PictureDecided() const { return config_.pictureShare <= 0 || pictureDecided_; }

	/// Strength of the vibration the console asks for, 0 to 1. Any thread.
	void Rumble(float level);
	/// A kWidth x kHeight copy of the picture, BGRA, rows `stride` bytes apart. Any thread.
	void Picture(const uint8_t *bgra, int width, int height, int stride);

	/// soundPeak: the loudest sample of the console's sound since the last call, 0 to 1.
	/// Returns what happened, if anything; the watch is then over (not armed).
	Reason Tick(int64_t nowMs, float soundPeak);

	/// Share of the cells of `current` that differ from `reference`, once a change
	/// of brightness of the whole picture is set aside (a console dims a screen
	/// nobody touches). Both: kWidth x kHeight cells of three bytes.
	static double ChangedShare(const std::vector<uint8_t> &reference, const std::vector<uint8_t> &current);

private:
	std::atomic<bool> armed_{ false };
	Config config_;
	int64_t armedAtMs_ = 0;

	std::atomic<float> rumblePeak_{ 0.0f };

	std::mutex pictureMutex_;
	std::vector<uint8_t> latest_; // three bytes per cell
	uint64_t latestNumber_ = 0;

	// main thread
	uint64_t seenNumber_ = 0;
	std::vector<uint8_t> reference_;
	int64_t referenceAtMs_ = 0;
	int64_t calibrationEndMs_ = 0;
	double baseline_ = 0;
	bool pictureDecided_ = false;
	bool pictureUsable_ = true;
	int picturesOver_ = 0;

	int64_t lastTickMs_ = 0;
	int64_t quietMs_ = 0;
	bool wasQuiet_ = false;
	int loudTicks_ = 0;
};

} // namespace psr
