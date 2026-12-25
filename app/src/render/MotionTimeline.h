#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>

namespace psr {

/// When the pictures of the stream come in, as a straight line through the last few seconds of
/// them: number n of the stream has its place at Place(n). The line stands where the earliest
/// quarter of the pictures are there, and how much later the others are is counted from it.
class StreamLine
{
public:
	/// nominalUs: the stream's interval as asked for, until its own is measured.
	void Reset(double nominalUs);
	/// Picture `index` of the stream (those that were lost counted) was there at atUs. true: the
	/// stream turns out to have another rate than thought, and the line is another one.
	bool Add(int64_t index, double atUs);
	bool Known() const { return !samples_.empty(); }
	double IntervalUs() const { return slopeUs_; }
	double Place(double index) const { return baseUs_ + (index - origin_) * slopeUs_ + usualUs_; }
	/// The other way round: which picture, or which instant between two, has its place then.
	double IndexAt(double atUs) const { return origin_ + (atUs - baseUs_ - usualUs_) / slopeUs_; }

private:
	void Fit();
	/// Drawn anew, from the pictures to come.
	void Restart();
	/// The interval of the last pictures, when it is clearly not the one asked for (a console
	/// that sends 30 pictures a second whatever it was asked for); that one otherwise.
	double OwnInterval() const;

	struct Sample
	{
		double index = 0;
		double atUs = 0;
	};
	std::deque<Sample> samples_;
	std::deque<Sample> lately_; // the last pictures, on the line or not
	double askedUs_ = 16683.0;   // the interval as asked for
	double nominalUs_ = 16683.0; // the one the stream turned out to have
	double slopeUs_ = 16683.0;
	double origin_ = 0; // the index the line is counted from
	double baseUs_ = 0;
	double usualUs_ = 0; // from the middle of the pictures to the earliest quarter of them
	double spreadUs_ = 0;
	int strays_ = 0;
};

/// Frame generation: which instant of the game each refresh of the display shows, and how that
/// picture is made.
///
/// Pictures are not laid between two of the stream's at set places, to be shown one after the
/// other when they are ready. It goes the other way: the display's refreshes are what is fixed.
/// The motion on screen follows the game's own by a delay that holds, so each refresh has its
/// instant of the game, and the picture of that instant is made for it: one of the console's
/// when it falls on one, one between two of them otherwise. A game at 60 pictures per second, at
/// 30, at 40, one that misses a picture, a stream that comes in fits, a display that refreshes
/// 144 times a second: the motion is as even in all of them, there is nothing to divide.
///
/// The delay is what costs. To show what lies between two pictures, the second must be there:
/// the whole interval between them has to go by first, on top of the time the graphics card
/// takes. That is the price of every frame generation that only fills in. Part of it is spared
/// here: the motion of the last picture received is carried on for a few milliseconds (every
/// point goes on moving as it did), and the next picture has that much more time to come. A
/// short way, the pictures so made are nearly as true as those in between (measured on a test
/// scene whose every instant is known); a longer way, less and less. `carryUs` says how far, as
/// a rule. When the next picture is late, the motion is carried further, up to `carryMostUs`:
/// what would have been a freeze then a jump goes by unseen most of the time.
///
/// The delay follows what the stream and the graphics card need, by small changes of speed
/// (a few parts in a hundred, which the eye does not see) and never by a jump.
///
/// When the display shows a whole number of refreshes for each picture of the stream (240, 120
/// or 60 per second for 60), the delay is also kept such that the console's pictures fall right
/// on refreshes: they are then shown as they are, at their very instant, and those in between
/// always at the same few instants. The two rates are never quite the same (a console sends
/// 59.94), so that refresh slowly slips: once every few seconds the motion takes a tenth of a
/// second to settle on the next one. On other displays the console's own pictures are shown as
/// they are only when a refresh falls near enough to their instant.
///
/// Everything here is plain arithmetic on times in microseconds. Not thread safe.
class MotionTimeline
{
public:
	struct Rules
	{
		/// From one refresh of the display to the next.
		double periodUs = 1.0e6 / 60.0;
		/// Refreshes from one picture shown to the next (1: a new one at each).
		int step = 1;
		/// How long before a refresh its picture has to be handed over, the work done.
		double handOverUs = 1000.0;
		/// How far past the newest picture the motion is carried on, as a rule and at most.
		double carryUs = 8300.0;
		double carryMostUs = 25000.0;
		/// The share of the pictures the delay leaves enough time to; the others are bridged.
		double reach = 0.6;
	};

	/// How the picture of a refresh is made.
	enum class Kind
	{
		Nothing, // no picture of the stream yet
		Repeat,  // the one already on screen
		Own,     // the newest picture of the stream, as it is
		Before,  // the one before it, as it is
		Between, // at `phase` between the two (0 to 1)
		Beyond   // past the newest: `phase` above 1, in the same measure
	};
	struct Show
	{
		Kind kind = Kind::Nothing;
		double phase = 1.0;
		double index = 0.0; // the instant shown, in pictures of the stream
	};

	/// How far the motion may be carried on at most. bridge: over a late picture. Without it, one
	/// picture shown (stepUs) further than the rule all the same: the instants slip against the
	/// console's pictures by as much, and a motion that stops short of the last of them is uneven
	/// at every picture.
	static double CarryMostUs(bool bridge, double carryUs, double bridgeUs, double stepUs) { return bridge ? std::max(carryUs, bridgeUs) : carryUs > 0.0 ? carryUs + stepUs : 0.0; }

	void Reset(double nominalUs);
	void SetRules(const Rules &rules) { rules_ = rules; }
	const Rules &GetRules() const { return rules_; }

	/// A picture of the stream came in, new to the game or not.
	void Arrived(int64_t index, double atUs);
	/// A new picture of the game takes its place as the newest one: what is shown from now on
	/// goes between the one before and it, or past it. follows: there is something in between
	/// (false after a cut, a pause: the one before says nothing).
	void Newest(int64_t index, bool follows);
	/// This picture of the stream is the newest one again, on a screen where nothing moves: the
	/// picture shown stays, and is now this one's.
	void Still(int64_t index);
	/// The graphics card had that picture and all it takes to go on from it ready at atUs.
	void Ready(int64_t index, double atUs);

	/// What the refresh that begins at atUs shows. Asked for every refresh, in order.
	Show At(double atUs);
	/// The same without anything being decided: is the picture of that refresh one that a
	/// picture of the stream still to come cannot change?
	bool Settled(double atUs) const;

	/// From a picture's place on the stream's line to the refresh that shows it.
	double DelayUs() const { return delayUs_; }
	double WantedDelayUs() const;
	double FurthestDelayUs() const;
	/// Of that delay, what it takes to fill in between the pictures; the rest is what
	/// showing each of them as soon as it is ready takes.
	double CostUs() const;
	/// Pictures of the stream from one new picture of the game to the next, as the delay counts them.
	int GapInUse() const { return gap_; }
	const StreamLine &Line() const { return line_; }

	struct Figures
	{
		uint64_t refreshes = 0;
		uint64_t own = 0;
		uint64_t between = 0;
		uint64_t beyond = 0;
		uint64_t bridged = 0; // of which further than the rule: the next picture was late
		uint64_t frozen = 0;  // refreshes that showed a picture already shown for want of another
		uint64_t jumps = 0;   // the motion could not be followed by a change of speed
	};
	const Figures &GetFigures() const { return figures_; }

private:
	double IndexFor(double atUs) const;
	/// Whole refreshes for each picture of the stream.
	bool InStep() const;
	/// The delay to go to, for the refresh at atUs: the one wanted, or the next that puts the
	/// console's pictures on refreshes.
	double DelayToHold(double atUs) const;
	/// How near to a refresh a picture of the console's is shown as it is, in pictures of the stream.
	double Near() const;

	Rules rules_;
	StreamLine line_;
	bool have_ = false;
	bool pressed_ = false; // the motion is further behind than there are pictures for
	bool pair_ = false; // the one before the newest goes with it
	int64_t newest_ = 0;
	int64_t before_ = 0;
	bool ownShown_ = false;
	bool beforeShown_ = false;
	std::deque<double> late_;  // how long after their place the last pictures were ready
	std::deque<int> gaps_;     // pictures of the stream between the last new ones of the game
	int gap_ = 1;              // the one the delay is made for
	double delayUs_ = 0;
	bool started_ = false;
	double headAtUs_ = 0;      // the last refresh asked about,
	double head_ = 0;          // ...and its instant
	int sinceShown_ = 0;       // refreshes the picture on screen has been there
	double lastIndex_ = 0;     // the instant it shows
	bool shownAny_ = false;
	Figures figures_;
};

} // namespace psr
