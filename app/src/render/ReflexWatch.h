#pragma once

#include <cstdint>

namespace psr {

/// Watches what NVIDIA Reflex costs the stream.
///
/// Before each picture the driver is given the moment to hold the program back
/// (Reflex::Sleep). It does so when the graphics card still has the last picture's
/// work to do, which is what its low latency mode is for; and it does so to keep to
/// a limit of pictures per second: its own, just under the display's rate, when a
/// variable refresh rate and V-Sync are both in use, or one set in the NVIDIA app.
/// (Short of that moment, it keeps to such a limit inside the presentation.) A game
/// slows down to such a limit. A stream cannot: its pictures come at the console's
/// pace, and each one kept waiting here is shown late, then one is lost. So when
/// the driver keeps holding back pictures that are already there, although the card
/// has the time to make them, its low latency mode is given up for the stream. The
/// card's clock stays held up: that half of Reflex costs no picture anything.
///
/// Plain logic (tests/logic_check.cpp).
class ReflexWatch
{
public:
	void Reset();

	/// What one wait of the driver's cost the stream, in microseconds. beforeUs,
	/// afterUs: when the wait began and ended. dueUs: when the picture that waits to
	/// be shown had come (0: none waits). A wait that ends before the next picture
	/// is there costs nothing (the thread would have waited for that picture all the
	/// same); otherwise it costs the time it kept that picture back, and the time
	/// between two pictures (intervalUs) for each of the `replaced` ones that a newer
	/// picture took the place of meanwhile: with the pacing for the shortest delay
	/// only the latest picture is kept, and a wait can lose pictures while the one
	/// in hand looks fresh.
	static int64_t KeptBack(int64_t beforeUs, int64_t afterUs, int64_t dueUs, uint64_t replaced, double intervalUs);
	/// What a presentation that took `tookUs` kept the picture back: all of it past
	/// kPresentUs (handing a picture over takes a few hundredths of a millisecond).
	static int64_t PresentKept(int64_t tookUs);
	/// The card's own work on a picture of the stream (workUs) takes about all the
	/// time the stream gives it (intervalUs): the card is the limit, and a wait is
	/// then what Reflex is for.
	static bool CardBusy(double workUs, double intervalUs);

	/// One picture. keptUs: what the driver kept it back (KeptBack of its wait, plus
	/// PresentKept of its presentations). cardBusy: see CardBusy; such a picture
	/// counts for nothing. true: the driver is holding the stream back; said once,
	/// until Reset.
	bool Add(int64_t keptUs, bool cardBusy);
	/// What the pictures watched were kept back, in all, and how many they are (for the log).
	int64_t KeptUs() const { return sumUs_; }
	int Pictures() const { return count_; }

	/// The pictures watched: two seconds of a stream at 60 pictures per second.
	static constexpr int kPictures = 120;
	/// What they may be kept back in all: half a millisecond each on average.
	static constexpr int64_t kMostUs = 60000;
	/// A single picture counts for this much at most: one long halt (the display
	/// changing mode, the driver busy for a moment) is not a limit being kept to.
	static constexpr int64_t kMostEachUs = 20000;
	static constexpr int64_t kPresentUs = 1000;
	/// The share of the stream's time above which the card's work makes it the limit.
	/// (Frame generation is lowered at about the same point: see Renderer::DrawFrame.)
	static constexpr double kBusyShare = 0.9;

private:
	int64_t kept_[kPictures] = {};
	int next_ = 0;
	int count_ = 0;
	int64_t sumUs_ = 0;
	bool told_ = false;
};

} // namespace psr
