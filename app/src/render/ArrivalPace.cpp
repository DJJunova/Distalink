#include "render/ArrivalPace.h"

#include <algorithm>
#include <cmath>

namespace psr {

namespace {

/// Pictures over which the arrival cadence is averaged (about half a second).
constexpr size_t kCadenceWindow = 33;
/// ...and the fewest it takes to tell: until then the cadence is what it was.
constexpr size_t kLeastArrivals = 8;
/// A longer time without a picture is a pause, not a cadence.
constexpr int64_t kPauseUs = 100000;
/// How irregular the arrivals may be, as a share of the interval, before turns are given: the
/// room kept on the display side (see DisplayPacer) covers that much of it.
constexpr double kCovered = 0.28;
/// A gap this many intervals long is a hold-up, and one that comes alone (none in the two seconds
/// before) says nothing of how irregular the link is: neither do the pictures that come at once
/// after it. Counted, they would have the next hundred pictures shown later for it.
constexpr double kHoldUp = 2.5;
constexpr int64_t kAloneUs = 2000000;
/// Pictures that may come at once at the beginning of a stream (what had gathered on the way):
/// they say no more of the link than those that follow a hold-up.
constexpr int kAtFirst = 30;

} // namespace

void ArrivalPace::Clear()
{
	arrivals_.clear();
	lastArrivalUs_ = 0;
	lastDueUs_ = 0;
	jitterUs_ = 0;
	lastHoldUpUs_ = 0;
	excused_ = 0;
	measured_ = false;
}

ArrivalPace::Turn ArrivalPace::Came(int64_t nowUs, Use use)
{
	const double delta = lastArrivalUs_ != 0 ? static_cast<double>(nowUs - lastArrivalUs_) : 0.0;
	if(lastArrivalUs_ == 0)
		excused_ = kAtFirst;
	else if(delta > intervalUs_ * kHoldUp)
	{
		const bool alone = lastHoldUpUs_ == 0 || nowUs - lastHoldUpUs_ > kAloneUs;
		excused_ = alone ? static_cast<int>(delta / intervalUs_) + 1 : 0;
		lastHoldUpUs_ = nowUs;
	}
	else if(excused_ > 0 && delta < intervalUs_ * 0.5)
		excused_--;
	else
		excused_ = 0;

	// The cadence is measured over the last half second, not gap by gap: a
	// software decoder (or a network hiccup) hands pictures over two or three
	// at a time, and gap by gap the estimate would swing between "no time at
	// all" and "twice too long", which is enough to make the turns below
	// fall behind and pictures be dropped. (After a hold-up it is measured anew,
	// from the last of the pictures that came at once: the nearest to its time.)
	if(excused_ > 0 || delta > static_cast<double>(kPauseUs))
		arrivals_.clear();
	arrivals_.push_back(nowUs);
	while(arrivals_.size() > kCadenceWindow)
		arrivals_.pop_front();
	if(arrivals_.size() >= kLeastArrivals)
	{
		intervalUs_ = std::clamp(static_cast<double>(arrivals_.back() - arrivals_.front()) / static_cast<double>(arrivals_.size() - 1), 4000.0, 100000.0);
		measured_ = true;
	}
	if(lastArrivalUs_ != 0 && excused_ == 0 && delta < static_cast<double>(kPauseUs))
		jitterUs_ = jitterUs_ * 0.95 + std::fabs(delta - intervalUs_) * 0.05;
	lastArrivalUs_ = nowUs;

	double delay = 0.0;
	Turn turn;
	if(use == Use::Generated)
		turn.most = 4;
	else if(use != Use::Newest)
	{
		// (the mean change from one arrival to the next)
		const double beyond = jitterUs_ - intervalUs_ * kCovered;
		if(beyond > 0.0)
			delay = std::min(beyond * 3.0, intervalUs_ * (use == Use::Evenest ? 1.5 : 1.0));
		turn.most = delay > 0.0 ? 4 : 2;
	}
	turn.dueUs = nowUs;
	if(delay > 0.0)
	{
		const double ideal = static_cast<double>(nowUs) + delay;
		if(lastDueUs_ == 0)
			turn.dueUs = static_cast<int64_t>(ideal);
		else
		{
			// Steady cadence, gently pulled back towards the target delay.
			double scheduled = static_cast<double>(lastDueUs_) + intervalUs_;
			const double error = ideal - scheduled;
			if(std::fabs(error) > intervalUs_ * 3.0)
				scheduled = ideal;
			else
				scheduled += error * 0.1;
			turn.dueUs = std::max(static_cast<int64_t>(scheduled), nowUs);
		}
	}
	lastDueUs_ = turn.dueUs;
	return turn;
}

} // namespace psr
