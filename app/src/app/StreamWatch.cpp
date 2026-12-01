#include "app/StreamWatch.h"

#include "util/Log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace psr {

namespace {

/// Nothing counts during the first second: the vibration that was already
/// running, the menu the player is closing.
constexpr int64_t kSettleMs = 1000;
/// A vibration weaker than this is not an event (a tenth of full strength).
constexpr float kRumbleLevel = 0.10f;
/// How long the picture is observed before a change in it means something.
constexpr int64_t kCalibrationMs = 2000;
/// Two cells differ when one of their colours is this far apart (out of 255).
constexpr int kCellDifference = 26;
/// A picture that changes little is taken as the new reference this often: a
/// progress bar, a clock, the light of a menu that slowly turns.
constexpr int64_t kReferenceRefreshMs = 15000;
/// Sound: below `kQuiet` for `kQuietMs` is a silence, above `kLoud` is sound again
/// (about -48 and -34 dB of full scale).
constexpr float kQuiet = 0.004f;
constexpr float kLoud = 0.02f;
constexpr int64_t kQuietMs = 3000;

} // namespace

void StreamWatch::Arm(const Config &config, int64_t nowMs)
{
	config_ = config;
	armedAtMs_ = nowMs;
	rumblePeak_ = 0.0f;
	{
		std::lock_guard lock(pictureMutex_);
		latest_.clear();
		latestNumber_ = 0;
	}
	seenNumber_ = 0;
	reference_.clear();
	referenceAtMs_ = 0;
	calibrationEndMs_ = 0;
	baseline_ = 0;
	pictureDecided_ = false;
	pictureUsable_ = true;
	picturesOver_ = 0;
	lastTickMs_ = nowMs;
	quietMs_ = 0;
	wasQuiet_ = false;
	loudTicks_ = 0;
	armed_ = true;
}

void StreamWatch::Disarm()
{
	armed_ = false;
}

void StreamWatch::Rumble(float level)
{
	if(!armed_.load(std::memory_order_relaxed))
		return;
	float seen = rumblePeak_.load(std::memory_order_relaxed);
	while(level > seen && !rumblePeak_.compare_exchange_weak(seen, level, std::memory_order_relaxed))
	{
	}
}

void StreamWatch::Picture(const uint8_t *bgra, int width, int height, int stride)
{
	if(!armed_.load(std::memory_order_relaxed) || !bgra || width != kWidth || height != kHeight)
		return;
	std::lock_guard lock(pictureMutex_);
	latest_.resize(static_cast<size_t>(kWidth) * kHeight * 3);
	for(int y = 0; y < kHeight; y++)
	{
		const uint8_t *row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride);
		uint8_t *out = latest_.data() + static_cast<size_t>(y) * kWidth * 3;
		for(int x = 0; x < kWidth; x++)
		{
			out[x * 3] = row[x * 4];
			out[x * 3 + 1] = row[x * 4 + 1];
			out[x * 3 + 2] = row[x * 4 + 2];
		}
	}
	latestNumber_++;
}

double StreamWatch::ChangedShare(const std::vector<uint8_t> &reference, const std::vector<uint8_t> &current)
{
	const size_t cells = static_cast<size_t>(kWidth) * kHeight;
	if(reference.size() != cells * 3 || current.size() != cells * 3)
		return 0.0;
	// The whole picture brighter or darker by one factor is not a change: the
	// reference is brought to the brightness of the picture first.
	uint64_t sumReference = 0, sumCurrent = 0;
	for(size_t i = 0; i < cells * 3; i++)
	{
		sumReference += reference[i];
		sumCurrent += current[i];
	}
	double gain = 1.0;
	if(sumReference > cells * 3 * 4)
		gain = std::clamp(static_cast<double>(sumCurrent) / static_cast<double>(sumReference), 0.25, 4.0);
	const int gain256 = static_cast<int>(std::lround(gain * 256.0));

	size_t changed = 0;
	for(size_t cell = 0; cell < cells; cell++)
	{
		int farthest = 0;
		for(size_t channel = 0; channel < 3; channel++)
		{
			const int expected = std::min(255, (reference[cell * 3 + channel] * gain256) >> 8);
			farthest = std::max(farthest, std::abs(static_cast<int>(current[cell * 3 + channel]) - expected));
		}
		if(farthest > kCellDifference)
			changed++;
	}
	return static_cast<double>(changed) / static_cast<double>(cells);
}

StreamWatch::Reason StreamWatch::Tick(int64_t nowMs, float soundPeak)
{
	if(!armed_)
		return Reason::None;
	const int64_t elapsed = std::clamp<int64_t>(nowMs - lastTickMs_, 0, 1000);
	lastTickMs_ = nowMs;
	const bool settled = nowMs - armedAtMs_ >= kSettleMs;

	// ---- the controller vibrates
	const float rumble = rumblePeak_.exchange(0.0f);
	if(config_.rumble && settled && rumble >= kRumbleLevel)
	{
		armed_ = false;
		return Reason::Rumble;
	}

	// ---- sound after a silence
	if(config_.sound)
	{
		if(soundPeak < kQuiet)
		{
			quietMs_ += elapsed;
			loudTicks_ = 0;
			if(quietMs_ >= kQuietMs)
				wasQuiet_ = true;
		}
		else
		{
			if(!wasQuiet_)
				quietMs_ = 0;
			else if(soundPeak >= kLoud && ++loudTicks_ >= 2)
			{
				armed_ = false;
				return Reason::Sound;
			}
		}
	}

	// ---- the picture changes for good
	if(config_.pictureShare > 0 && pictureUsable_)
	{
		std::vector<uint8_t> picture;
		{
			std::lock_guard lock(pictureMutex_);
			if(latestNumber_ != seenNumber_)
			{
				seenNumber_ = latestNumber_;
				picture = latest_;
			}
		}
		if(!picture.empty())
		{
			if(reference_.empty())
			{
				reference_ = std::move(picture);
				referenceAtMs_ = nowMs;
				calibrationEndMs_ = nowMs + kCalibrationMs;
				return Reason::None;
			}
			const double share = ChangedShare(reference_, picture);
			if(nowMs < calibrationEndMs_)
			{
				baseline_ = std::max(baseline_, share);
				return Reason::None;
			}
			if(!pictureDecided_)
			{
				// What moves by itself on this screen must stay well under what is
				// waited for: otherwise the picture cannot be told from its change.
				pictureDecided_ = true;
				pictureUsable_ = baseline_ <= config_.pictureShare * 0.6;
				LogInfo("watch", "Picture: {:.0f} % of it moves by itself, a change of {:.0f} % is waited for: {}", baseline_ * 100.0,
						config_.pictureShare * 100.0, pictureUsable_ ? "watched" : "not watched");
				if(!pictureUsable_)
					return Reason::None;
			}
			if(share >= config_.pictureShare)
			{
				// (twice in a row: a flash is not a change)
				if(++picturesOver_ >= 2)
				{
					armed_ = false;
					return Reason::Picture;
				}
			}
			else
			{
				picturesOver_ = 0;
				if(nowMs - referenceAtMs_ >= kReferenceRefreshMs && share < config_.pictureShare * 0.5)
				{
					reference_ = std::move(picture);
					referenceAtMs_ = nowMs;
				}
			}
		}
	}
	return Reason::None;
}

} // namespace psr
