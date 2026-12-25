#pragma once

#include <deque>
#include <vector>

namespace psr {

/// Finds the game's own cadence inside the stream.
///
/// A console sends 60 pictures a second whatever the game does. A game running
/// at 30 gives it a new picture every other time only: the stream then carries
/// every picture of the game twice (three times at 20). Whoever builds pictures
/// in between (frame generation) must know it: between a picture and its copy
/// there is nothing to build, and the pictures built between two pictures of the
/// game have to be spread over the whole time the game takes to make one.
///
/// Each picture comes with one figure: how much it differs from the picture
/// before (see Renderer::IssueMeasure).
///
/// A repeated picture is not exactly the same as the first: the encoder uses the
/// quiet moment to refine it. So there is no fixed limit between "new" and
/// "repeated"; what tells them apart is that the two kinds differ by very
/// different amounts, in a regular pattern:
///
///  - without a cadence known, the last pictures are split into the ones that
///    differ a lot and the ones that differ little, where the largest step
///    between two amounts falls. When that step is a wide one and the pictures
///    that differ a lot come every N pictures exactly (N = 2, 3 or 4), the
///    cadence is found ("locked");
///  - once locked, each picture is judged against the usual amounts of the two
///    kinds, and the pattern settles the cases in between. The lock is given up
///    when new pictures keep coming sooner than the cadence says (a third of the
///    last gaps: one picture that slips, as games do, is not a change of pace),
///    when fewer than half of the gaps between them are the cadence's, or when
///    the two kinds no longer differ.
///
/// Without a cadence, a copy is still told on its own when there is no doubt: a game
/// that runs at 45 or 50 pictures per second, or at 60 and misses one now and then. In
/// the middle of pictures that differ a lot, one that differs from the one before by
/// next to nothing (as little as the copies of a real console do) is a copy.
///
/// Every doubt goes the same way: no cadence, every picture is a new one, which
/// is what the stream looks like to a renderer that knows nothing of all this.
///
/// Not thread safe: one thread owns it.
class CadenceDetector
{
public:
	enum class Kind { New, Repeat };

	void Reset();
	/// change: how much this picture differs from the one before (any unit, as
	/// long as it is always the same; here the mean squared difference, in steps
	/// of an 8-bit picture, of the luma averaged over 8 x 8 pixels).
	/// skipped: pictures of the stream that came between the two and were never
	/// measured (the display gave them up): the cadence is counted in pictures of
	/// the stream, those included.
	Kind Feed(double change, int skipped = 0);
	/// A picture went by without a figure (skipped: plus that many before it). With
	/// a cadence known it is counted as what the cadence says it was (not for
	/// ever: after half a second of that the cadence itself is no longer known);
	/// without one, nothing can be learnt across the hole it leaves.
	Kind Missed(int skipped = 0);
	bool Locked() const { return locked_; }
	/// Pictures of the stream per picture of the game (1: no cadence found).
	int Ratio() const { return locked_ ? ratio_ : 1; }
	/// Repeated pictures seen since the last new one.
	int RepeatsSinceNew() const { return afterNew_; }
	/// The cadence is known and being kept: the new picture it announces has not
	/// failed to come. false as well while the game shows a fixed picture or
	/// misses pictures: there is then no cadence to follow for the moment, though
	/// the one found is kept for when the game moves again.
	bool Following() const { return locked_ && afterNew_ < ratio_; }
	/// What new and repeated pictures usually differ by (for the log).
	double NewLevel() const;
	double RepeatLevel() const;
	/// Why the last lock was given up (for the log); empty when it never was.
	const char *LostBecause() const { return lost_; }

private:
	bool Learn();
	/// Without a cadence: is a picture that differs by that much a copy, among those around it?
	bool CopyAmongMoving(double change) const;

	std::deque<double> window_; // the last pictures, whatever their kind
	bool locked_ = false;
	int ratio_ = 1;
	int afterNew_ = 0;
	std::deque<double> news_;    // what the last new pictures differed by
	std::deque<double> repeats_; // and the last repeated ones
	std::deque<int> gaps_;       // pictures from one new picture to the next
	int missed_ = 0;             // pictures in a row that went by without a figure
	int unsureGaps_ = 0;         // gaps to come that say nothing: pictures are missing around them
	const char *lost_ = "";
};

} // namespace psr
