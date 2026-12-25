#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>

namespace psr {

/// How the pictures of the stream come: the time from one to the next, how irregular it is,
/// when each may be worked on, and how many may wait for their turn.
///
/// How many may wait bounds the delay when they pile up: beyond that, the oldest is given up.
/// The limit leaves room for a short burst, two or three at once after a network hiccup or from
/// a software decoder.
///
/// An irregular arrival is made up for once the picture is made, not here: it is worked on as
/// soon as it comes, and kept back for its place on the display's own clock (see DisplayPacer),
/// which takes exactly the room the stream needs. Only what is beyond that is taken here: a link
/// so irregular (a poor wireless one, a distant console) that the pictures would have to be kept
/// longer than the renderer's thread has before the next one. The turns given then follow each
/// other evenly, and catch up a tenth of the way at each picture.
///
/// Not thread safe: its owner's lock is held.
class ArrivalPace
{
public:
	/// What the pictures are for.
	enum class Use
	{
		Newest,    // only the newest is of use: the shortest delay was asked for, or they cannot all be shown
		Even,      // shown evenly
		Evenest,   // ...whatever it takes
		Generated, // frame generation: each is worked on as soon as it comes, and what each refresh
		           // shows of it is chosen apart from that (see MotionTimeline)
	};
	struct Turn
	{
		int64_t dueUs = 0; // the picture is not to be worked on before that
		size_t most = 1;   // that many may wait, this one included
	};

	/// A stream begins, or ends.
	void Clear();
	/// The turns to come do not follow from those given so far.
	void Replan() { lastDueUs_ = 0; }
	/// A picture is there.
	Turn Came(int64_t nowUs, Use use);

	/// From one picture to the next, over the last half second.
	double IntervalUs() const { return intervalUs_; }
	/// That interval was measured in this stream (until then it is the one before).
	bool Measured() const { return measured_; }
	/// How far from that one interval is, on average.
	double JitterUs() const { return jitterUs_; }

private:
	std::deque<int64_t> arrivals_;
	int64_t lastArrivalUs_ = 0;
	int64_t lastDueUs_ = 0;
	double intervalUs_ = 16667.0;
	bool measured_ = false;
	double jitterUs_ = 0;
	int64_t lastHoldUpUs_ = 0;
	int excused_ = 0; // pictures that may still come at once after it
};

} // namespace psr
