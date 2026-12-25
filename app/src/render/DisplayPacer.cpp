#include "render/DisplayPacer.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace psr {

namespace {

/// Pictures whose readiness tells how much room the stream needs (0.8 s at 60
/// pictures per second).
constexpr size_t kWindow = 48;
/// The room is what nine pictures in ten need. Not what the latest of them needed:
/// now and then the graphics card is kept busy by another program for a
/// millisecond or two, and making room for that would delay every picture for the
/// sake of one in fifty. The few that come after their place are still shown at
/// their refresh when they are in time for it, at the next one otherwise.
constexpr double kReach = 0.9;
/// Asked for more than nine in ten (see SetReach), the room is drawn from more
/// pictures than that: five seconds of them at 60 per second. The one picture in
/// thirty or forty that is to find its place cannot be told from 48, and a room
/// that moves with every one of them would itself have the pictures change refresh.
constexpr size_t kLongWindow = 300;
/// Room kept above that.
constexpr double kKeepUs = 50.0;
/// A presentation is part of what a refresh settles when it was made, the graphics
/// card done, this long before that refresh (measured on Windows 11 at 240 Hz:
/// 0.45 ms on a quiet desktop; the rest is margin, and Shown moves the limit when
/// it proves too short)...
constexpr double kGuardUs = 600.0;
constexpr double kGuardMaxUs = 6000.0;
constexpr double kGuardStepUs = 150.0;
/// ...and no longer part of what the refresh before settled when made this long
/// after it (Windows starts on it within a few tenths of a millisecond).
constexpr double kAfterUs = 500.0;
constexpr double kAfterMaxUs = 1500.0;
constexpr double kAfterStepUs = 100.0;
/// Pictures the line is drawn through (1.6 s at 60 pictures per second: the line
/// is then five times smoother than they are), and the fewest it takes to draw one.
constexpr size_t kSamples = 96;
constexpr size_t kLeastSamples = 8;
/// A line drawn from fewer than this is drawn another way (see Schedule): the first pictures of a
/// stream come in a bunch, and those would bend it for the whole second they are part of it.
constexpr size_t kYoung = 48;
/// How late its pictures are is only told by a line drawn from this many at least.
constexpr size_t kTelling = 16;
/// The stream's interval is the middle one of those measured at this many pictures (two seconds),
/// when half of them agree within this share of it: what a hold-up does to them lasts for half a
/// second, and a few of them in a row leave nothing to tell it from.
constexpr size_t kIntervals = 121;
constexpr double kAgree = 0.05;
/// Pictures after a pause among which one that comes at once after another begins the line anew.
constexpr int kBunch = 12;
/// A display is too slow for the stream when it shows this much fewer pictures than come: three in
/// a hundred, half of that once it is known to be.
constexpr double kTooSlow = 1.03;
constexpr double kFastEnough = 1.015;
/// Pictures in a row that find others in front of them before one is given up; and how many more
/// before another one is, when that was not enough (one after the other, they would be missed).
constexpr int kPiled = 6;
constexpr int kPiledMore = 3;
/// Given up that many times in a row without fewer pictures in front of the next one, although the
/// display refreshed in between: what it tells of its room is not to be relied on, or the desktop
/// misses its own refreshes. It is left at that for a while, then for twice as long each time: not
/// longer at first than a desktop in disorder takes to be itself again, since what waits by then
/// stays. (Without the display's clock there is no telling: that many are given up, no more.)
constexpr int kInVain = 3;
constexpr double kRestUs = 20.0e6;
constexpr double kLongestRestUs = 1800.0e6;
/// A display tells that it has taken a picture this long after the refresh that took it, at the
/// latest (a fifth of a millisecond was measured).
constexpr double kToldUs = 400.0;
/// A picture strays when it is further from the others than this many times what
/// they spread over themselves (and than the room allowed, when that is more).
constexpr double kStraySpreads = 3.0;
/// Stray pictures in a row after which the rhythm is taken anew from what comes,
/// and after which the line is drawn anew when they stray alike.
constexpr int kStraysToRestart = 8;
constexpr int kAlikeToRedraw = 5;
/// A refresh that was given up is taken back once the line is clearly before its
/// limit again: by what the line itself may be off, which goes with the stream's
/// irregularity (this share of its room; the line through 96 pictures is that
/// much steadier than they are), never less than the first figure, never more
/// than the second.
constexpr double kStickShare = 0.3;
constexpr double kStickLeastUs = 150.0;
constexpr double kStickUs = 1000.0;
/// The least time left between those two limits. Little: wherever in a refresh
/// Windows settles the next one, the limits can then move until that instant is
/// outside the time pictures are handed over in (at worst every picture goes at
/// the very start of it, which is as even as can be).
constexpr double kLeastWindowUs = 150.0;
/// Presentations awaiting their check, and checks remembered: how many refreshes
/// after the one meant each was shown (whether the display follows its clock at
/// all is told from them).
constexpr size_t kSent = 24;
constexpr size_t kDepths = 120;
/// Presentations handed over at the start of their time that land, one after the
/// other, the same number of refreshes after the one meant: that number is the
/// usual one from then on. (Any presentations, twice as many of them, while none
/// is known yet.)
constexpr int kAdoptRun = 6;
/// "At the start of its time": within this long of it (kept back until then, or
/// ready just then).
constexpr double kStartUs = 150.0;
/// A turn begun this much late or more is looked at for what its lateness cost,
/// and a refresh lost that way this many turns in a row is won back.
constexpr double kLateUs = 500.0;
constexpr int kCostlyTurns = 3;
/// Two presentations shown elsewhere than meant within this many checks: no accident.
constexpr int kMissedAgain = 90;
constexpr int kLongAgo = 1000000;
/// What was added to a limit is taken off again when nothing says it is too short
/// any more: this much after this many checks, then twice as much each time that
/// went well, and sooner (the desktop that was busy is quiet: all of it is back
/// within a minute). When what was taken off was needed after all (told within
/// kBackTold checks), the next try is a small one again, after twice as long: a
/// desktop that stays busy costs a picture or two shown late a minute.
constexpr double kBackUs = 100.0;
constexpr double kBackMostUs = 800.0;
constexpr int kBackChecks = 600;
constexpr int kBackChecksLeast = 300;
constexpr int kBackChecksMost = 2400;
constexpr int kBackTold = 300;

} // namespace

void DisplayPacer::Limit::Set(double base, double most)
{
	*this = Limit{};
	us = base;
	baseUs = base;
	mostUs = std::max(most, base);
	backUs = kBackUs;
	wait = kBackChecks;
}

void DisplayPacer::Limit::Further(double to)
{
	us = std::clamp(to, us, mostUs);
	// (what was taken off it a moment ago was needed after all)
	if(tried && quiet <= kBackTold)
		wait = std::min(wait * 2, kBackChecksMost);
	tried = false;
	doubt = false;
	backUs = kBackUs;
	quiet = 0;
}

void DisplayPacer::Limit::Back(double to)
{
	if(to >= us)
		return;
	us = std::max(to, baseUs);
	tried = false;
	doubt = false;
	backUs = kBackUs;
	quiet = 0;
}

void DisplayPacer::Limit::Checked()
{
	if(++quiet < wait)
		return;
	quiet = 0;
	if(us <= baseUs)
	{
		// (nothing is added to it: nothing to take off, and nothing learnt worth keeping)
		tried = false;
		doubt = false;
		backUs = kBackUs;
		wait = kBackChecks;
		return;
	}
	if(doubt)
	{
		// (a presentation said it may be too short as it is: not this time)
		doubt = false;
		tried = false;
		backUs = kBackUs;
		return;
	}
	// Nothing said it was too short since it last moved. When that move was
	// something taken off, the display has time to spare again: twice as much this
	// time, and the next time sooner.
	if(tried)
	{
		backUs = std::min(backUs * 2.0, kBackMostUs);
		wait = kBackChecksLeast;
	}
	us = std::max(us - backUs, baseUs);
	tried = true;
}

DisplayPacer::Limit &DisplayPacer::Guard()
{
	// (composed, until the pictures are seen to go straight to the display)
	return guards_[depthKnown_ && depth_ <= 0 ? 0 : 1];
}

DisplayPacer::DisplayPacer()
{
	reach_ = kReach;
	SetTuning(Tuning{});
	Reset();
}

void DisplayPacer::SetReach(double share)
{
	reach_ = std::clamp(share, 0.5, 0.995);
}

double DisplayPacer::ReachFor(std::string_view pacing, double periodUs, double intervalUs)
{
	if(pacing == "latency")
		return kReach;
	const bool asFast = AsFast(periodUs, intervalUs);
	if(pacing == "smooth")
		return asFast ? 0.995 : 0.985;
	return asFast ? 0.985 : 0.95;
}

double DisplayPacer::Slack(double periodUs)
{
	return periodUs > 0.0 ? std::clamp(periodUs - 500.0, 500.0, 5000.0) : 2000.0;
}

void DisplayPacer::Restart()
{
	started_ = false;
	samples_.clear();
	lateness_.clear();
	workUs_ = 0;
	overloaded_ = false;
	index_ = 0;
	lastReady_ = 0;
	costlyTurns_ = 0;
	catchUp_ = false;
	strays_ = 0;
	alike_ = 0;
	lastStray_ = 0;
	past_ = false;
	pending_ = false;
	pendingLatchUs_ = 0;
	pendingHeld_ = false;
	sent_.clear();
	haveShown_ = false;
	shownNumber_ = 0;
	shownUs_ = 0;
	depths_.clear();
	heldRunDepth_ = 0;
	heldRunLength_ = 0;
	anyRunDepth_ = 0;
	anyRunLength_ = 0;
	otherRunDepth_ = 0;
	otherRunLength_ = 0;
	heldAsMeant_ = true;
	earlyHeld_ = 0;
	sinceMissed_ = kLongAgo;
	sinceEarly_ = kLongAgo;
	off_ = false;
	gaveUp_ = false;
}

void DisplayPacer::SetTuning(const Tuning &tuning)
{
	for(Limit &guard : guards_)
		guard.Set(tuning.guardUs > 0.0 ? tuning.guardUs : kGuardUs, kGuardMaxUs);
	after_.Set(tuning.afterUs > 0.0 ? tuning.afterUs : kAfterUs, kAfterMaxUs);
	keepUs_ = tuning.keepUs > 0.0 ? tuning.keepUs : kKeepUs;
	stickUs_ = tuning.stickUs > 0.0 ? tuning.stickUs : kStickUs;
	guardAsMeantUs_ = Guard().us;
	figures_.guardUs = Guard().us;
	figures_.afterUs = after_.us;
}

void DisplayPacer::Reset()
{
	Restart();
	tooSlow_ = false;
	intervals_.clear();
	steadyUs_ = 0;
	depth_ = 1;
	depthKnown_ = false;
	for(Limit &guard : guards_)
		guard.Set(guard.baseUs, kGuardMaxUs);
	after_.Set(after_.baseUs, kAfterMaxUs);
	guardAsMeantUs_ = Guard().us;
	figures_ = Figures{};
	figures_.guardUs = Guard().us;
	figures_.afterUs = after_.us;
}

/// The thread that shows the pictures had fallen behind, and a picture was not
/// waited for, or was shown a refresh sooner, to win that back. When the pictures
/// were ready until now says how late the thread was, not what the stream's rhythm
/// is: the line is drawn anew from the pictures to come. (Kept, it would hold the
/// very next picture back to where the late ones were, and the thread with it.)
void DisplayPacer::Behind()
{
	figures_.cut++;
	NewLine();
	strays_ = 0;
	alike_ = 0;
}

void DisplayPacer::NewLine()
{
	samples_.clear();
	// (what was late, and by how much, was so for the line before. Kept, the largest lateness
	// of a stream that begins badly would have the next pictures held until the thread is
	// called for elsewhere, which has the line drawn anew again: nothing would ever be learnt.)
	lateness_.clear();
}

double DisplayPacer::Steady(double measuredUs, double askedUs)
{
	if(measuredUs <= 0.0)
		return steadyUs_ > 0.0 ? steadyUs_ : askedUs;
	intervals_.push_back(measuredUs);
	while(intervals_.size() > kIntervals)
		intervals_.pop_front();
	std::vector<double> sorted(intervals_.begin(), intervals_.end());
	std::sort(sorted.begin(), sorted.end());
	// (a stream that is only beginning: the rate asked for, unless every measure so far is longer)
	if(sorted.size() < kIntervals)
		steadyUs_ = std::max(askedUs, sorted.front());
	else
	{
		const double middle = sorted[sorted.size() / 2];
		if(sorted[sorted.size() * 3 / 4] - sorted[sorted.size() / 4] < middle * kAgree)
			steadyUs_ = middle;
	}
	return steadyUs_;
}

bool DisplayPacer::TooSlow(double periodUs, double intervalUs)
{
	if(periodUs > 0.0)
		tooSlow_ = periodUs > intervalUs * (tooSlow_ ? kFastEnough : kTooSlow);
	return tooSlow_;
}

bool DisplayPacer::TakeGaveUp()
{
	const bool gaveUp = gaveUp_;
	gaveUp_ = false;
	return gaveUp;
}

DisplayPacer::Plan DisplayPacer::Schedule(int64_t readyUs, double intervalUs, const Clock &clock, double capUs, int64_t deadlineUs, double lateUs, double workUs)
{
	Plan plan;
	plan.presentAtUs = readyUs;
	const double ready = static_cast<double>(readyUs);
	figures_.pictures++;
	// (whatever is decided below, this picture's presentation is told of: see Presented)
	pending_ = true;
	pendingLatchUs_ = 0.0;
	pendingHeld_ = false;
	catchUp_ = false;

	// ---- has the thread's own lateness cost this picture a refresh?
	// Begun when it could have, the picture would have been in time for an earlier
	// refresh than the first one it is in time for now. Once is the picture before
	// that took long; a few turns in a row is a thread that runs a refresh behind
	// and stays there (each turn then ends as late as the one before): the refresh
	// is won back now. (Lateness that costs no refresh is left alone: a turn that
	// ends a little after the next picture is due is the rule when the work is
	// long, and the next turn has that time to spare.)
	if(lateUs > kLateUs && clock.valid && clock.periodUs > 0.0 && !off_)
	{
		const double limitsUs = keepUs_ + std::min(Guard().us, clock.periodUs * 0.5);
		const double now = std::ceil((ready + limitsUs - clock.refreshUs) / clock.periodUs);
		// (in time for it with the room the stream's rhythm asks for, and some: a
		// refresh the line itself would have given it, not one it had just given up)
		const double onTime = std::ceil((ready - lateUs + limitsUs + figures_.roomUs * 1.3 + kStickLeastUs - clock.refreshUs) / clock.periodUs);
		costlyTurns_ = onTime < now ? costlyTurns_ + 1 : 0;
		if(costlyTurns_ >= kCostlyTurns)
		{
			costlyTurns_ = 0;
			catchUp_ = true;
			Behind();
		}
	}
	else
		costlyTurns_ = 0;

	// ---- the stream's rhythm
	// Kept whatever the display does: it is then known the moment the display's
	// clock is. After a pause, what comes no longer follows from what was; nor when
	// picture after picture strays (see below).
	if(intervalUs <= 0.0)
	{
		started_ = false;
		return plan;
	}
	if(!started_ || ready - lastReady_ > 4.0 * intervalUs || ready < lastReady_ || strays_ >= kStraysToRestart)
	{
		if(started_)
			figures_.anew++;
		started_ = true;
		sincePause_ = 0;
		NewLine();
		strays_ = 0;
		alike_ = 0;
		index_ = 0.0;
	}
	lastReady_ = ready;
	index_ += 1.0;
	// The line is the stream's: when this picture would have been ready, had the thread not
	// still been busy with the one before. That lateness is the program's own, mostly the time
	// it kept that picture back: counted as the stream's, it would have the next ones kept longer.
	const double own = ready - std::max(0.0, lateUs);
	if(workUs > 0.0)
	{
		// (the first picture of a stream can take far longer than all the others: models to load)
		workUs = std::min(workUs, 2.0 * intervalUs);
		workUs_ = workUs_ <= 0.0 ? workUs : workUs_ + (workUs - workUs_) * (workUs > workUs_ ? 0.2 : 0.05);
	}
	overloaded_ = workUs_ > intervalUs * (overloaded_ ? 0.97 : 1.0);
	// After a hold-up the pictures come at once, each of them nearer to its place than the one
	// before: the line begins with the last of them. (With all of them, it would have the next
	// ones wait for a hundred pictures as if they too were that late.)
	if(++sincePause_ <= kBunch && !samples_.empty() && own - samples_.back().readyUs < intervalUs * 0.5)
		NewLine();

	// The line: the straight one that fits the last pictures best (least squares:
	// when each was ready against its number in the stream; from few pictures, the
	// middle one of all the slopes between two of them, which a bunch of pictures at
	// the beginning does not move). Its slope is the
	// stream's true cadence -- a console's 59.94 pictures per second are not the 60
	// asked for, and what the caller measures over its last arrivals moves with
	// every one of them --, and it is far smoother than the pictures it is drawn
	// through. `deviation`: how long after its place on the line this picture is
	// ready; `others`: the same for the last ones.
	double deviation = 0.0;
	double usual = 0.0;
	std::vector<double> others;
	if(samples_.size() >= kLeastSamples)
	{
		// (counted from the newest sample: these are large numbers)
		const double x0 = samples_.back().index, y0 = samples_.back().readyUs;
		double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
		for(const Sample &sample : samples_)
		{
			const double x = sample.index - x0, y = sample.readyUs - y0;
			sx += x;
			sy += y;
			sxx += x * x;
			sxy += x * y;
		}
		const double count = static_cast<double>(samples_.size());
		const double scatter = count * sxx - sx * sx;
		const bool young = samples_.size() < kYoung;
		const auto middle = [](std::vector<double> &values) {
			const auto at = values.begin() + static_cast<ptrdiff_t>(values.size() / 2);
			std::nth_element(values.begin(), at, values.end());
			return *at;
		};
		double slope = scatter > 0.0 ? (count * sxy - sx * sy) / scatter : intervalUs;
		if(young)
		{
			std::vector<double> slopes;
			slopes.reserve(samples_.size() * samples_.size() / 2);
			for(size_t i = 0; i < samples_.size(); i++)
			{
				for(size_t j = i + 1; j < samples_.size(); j++)
					slopes.push_back((samples_[j].readyUs - samples_[i].readyUs) / (samples_[j].index - samples_[i].index));
			}
			slope = middle(slopes);
		}
		// (a slope that cannot be a cadence. Not "one that is not the cadence the
		// caller measures": that measure trails a cadence that changes by half a
		// second, and the line would then be held to the old one meanwhile.)
		if(!(slope > intervalUs * 0.4 && slope < intervalUs * 2.5))
			slope = intervalUs;
		double base = (sy - slope * sx) / count;
		if(young)
		{
			std::vector<double> bases;
			for(const Sample &sample : samples_)
				bases.push_back(sample.readyUs - y0 - slope * (sample.index - x0));
			base = middle(bases);
		}
		deviation = own - y0 - (base + slope * (index_ - x0));
		const size_t first = samples_.size() > kWindow ? samples_.size() - kWindow : 0;
		for(size_t i = first; i < samples_.size(); i++)
			others.push_back(samples_[i].readyUs - y0 - (base + slope * (samples_[i].index - x0)));
		// (what the earlier ones of them do: the lower quarter, which a few late
		// pictures do not move; and how far after that nine in ten of them are)
		std::vector<double> sorted = others;
		std::sort(sorted.begin(), sorted.end());
		usual = sorted[sorted.size() / 4];
		const double spread = sorted[static_cast<size_t>(static_cast<double>(sorted.size() - 1) * kReach)] - usual;

		// A stray picture: further from the others than the stream's own irregularity
		// explains (a network hiccup, a picture lost before it). It is left out of the
		// line, which it would bend, and goes as soon as possible. The room the caller
		// allows is not that measure by itself: on a link where pictures commonly come
		// milliseconds late, the late ones are part of the stream's rhythm like the
		// others, and only come too late for the refresh the line reaches (see below).
		// Left out of the line, they would be half the stream, and the line drawn
		// anew every other second.
		//
		// Strays that follow each other and stray alike are no accident, though. By
		// whole pictures of the stream (the second one tells): pictures were never
		// seen, and every one after them has its place that much further on the
		// line. Otherwise (the fifth one tells: on an irregular link a few can be
		// alike by chance): the work on a picture now takes another time, another
		// upscaler was chosen, and the line is drawn anew from here.
		const double allowed = std::max(capUs, kStraySpreads * spread);
		if(std::fabs(deviation - usual) > allowed)
		{
			const bool again = strays_ > 0 && std::fabs(deviation - lastStray_) < allowed;
			alike_ = again ? alike_ + 1 : 0;
			lastStray_ = deviation;
			strays_++;
			const double missing = std::round((deviation - usual) / slope);
			// (a whole number of pictures later, and where a picture is expected then)
			const bool whole = missing >= 1.0 && std::fabs(deviation - usual - missing * slope) <= allowed;
			const bool further = alike_ >= 1 && whole;
			const bool anew = alike_ >= kAlikeToRedraw - 1 && !whole;
			if(!further && !anew)
			{
				plan.late = deviation > usual;
				if(plan.late)
					figures_.late++;
				return plan;
			}
			if(further)
			{
				index_ += missing;
				deviation -= missing * slope;
			}
			else
			{
				figures_.anew++;
				NewLine();
				others.clear();
				deviation = 0.0;
				usual = 0.0;
			}
		}
	}
	strays_ = 0;
	alike_ = 0;
	samples_.push_back(Sample{ index_, own });
	while(samples_.size() > kSamples)
		samples_.pop_front();
	// The room: where nine in ten of the last pictures were ready (all of them,
	// while there are too few to tell), and never more than the caller allows: the
	// pictures it leaves out go to the first refresh they are in time for.
	others.push_back(deviation);
	while(others.size() > kWindow)
		others.erase(others.begin());
	double reach;
	{
		std::vector<double> sorted = others;
		std::sort(sorted.begin(), sorted.end());
		reach = sorted.size() < 10 ? sorted.back() : sorted[static_cast<size_t>(static_cast<double>(sorted.size() - 1) * std::min(reach_, kReach))];
		if(samples_.size() <= kLeastSamples)
			usual = sorted[sorted.size() / 4];
	}
	// (more of them than nine in ten: told from the last few seconds, each picture
	// against the earlier ones of its own moment)
	if(samples_.size() > kTelling)
	{
		lateness_.push_back(deviation - usual);
		while(lateness_.size() > kLongWindow)
			lateness_.pop_front();
	}
	if(reach_ > kReach && lateness_.size() >= kWindow)
	{
		std::vector<double> sorted(lateness_.begin(), lateness_.end());
		const auto place = sorted.begin() + static_cast<ptrdiff_t>(static_cast<double>(sorted.size() - 1) * reach_);
		std::nth_element(sorted.begin(), place, sorted.end());
		// (never more than what the latest of the last ones needed: a moment of trouble,
		// a stream that starts, is over within a second and a half, not five)
		const size_t recent = std::min(lateness_.size(), kSamples);
		const double most = *std::max_element(lateness_.end() - static_cast<ptrdiff_t>(recent), lateness_.end());
		reach = std::max(reach, usual + std::min(*place, most));
	}
	reach = std::min(reach, usual + capUs);
	// (the next picture may begin late by that room: it is ready for its own place, which has
	// the same room, all the same, as long as the work fits in the stream's interval)
	if(deadlineUs > 0)
		deadlineUs += static_cast<int64_t>(reach - usual);
	figures_.roomUs = reach - usual + keepUs_;
	// (where the line puts this picture)
	const double place = own - deviation;

	// No refresh to aim at: the picture goes when nine in ten of them are ready, or as
	// many as asked for, which is as even as they can be shown.
	if(clock.free)
	{
		const double at = place + reach + keepUs_;
		plan.late = ready > at;
		if(plan.late)
			figures_.late++;
		if(at <= ready || at - ready > 2.0 * capUs + keepUs_)
			return plan;
		if(deadlineUs > 0 && at > static_cast<double>(deadlineUs))
		{
			plan.presentAtUs = std::max(readyUs, deadlineUs);
			plan.cut = true;
			Behind();
			return plan;
		}
		plan.presentAtUs = static_cast<int64_t>(std::ceil(at));
		plan.held = at - ready > 50.0;
		if(plan.held)
			figures_.held++;
		return plan;
	}

	if(!clock.valid || off_ || clock.periodUs <= 0.0)
		return plan;
	const double period = clock.periodUs;
	// (more pictures than the display has refreshes: there is none to choose for each)
	if(intervalUs < period * 0.9)
		return plan;
	// (the two limits, within what this display's period leaves room for)
	const double afterUs = std::min(after_.us, period * 0.3);
	const double guardUs = std::min(Guard().us, period - afterUs - kLeastWindowUs);
	if(guardUs < Guard().baseUs * 0.75)
		return plan; // (a display faster than this can aim at)

	// ---- the refresh
	// The first one whose limit the line, with its room, reaches: every picture is
	// expected to be ready by then. In refreshes from the clock's own: x; a whole
	// number is a refresh's limit. The line drifts slowly across those limits, and
	// what moves it is not perfectly smooth: just before a limit that it was last
	// seen past, the refresh after is kept (it was given up, and is taken back only
	// when the line is `stick` before the limit again: as little as the stream's
	// own irregularity allows, since a stream a hair faster than the display pays
	// that much delay). Past a limit there is no such choice: the picture could
	// miss the refresh.
	const double x = (place + reach + keepUs_ + guardUs - clock.refreshUs) / period;
	const double part = x - std::floor(x);
	const double stick = std::min(std::clamp((reach - usual) * kStickShare, std::min(kStickLeastUs, stickUs_), stickUs_) / period, 0.25);
	if(part > 0.0 && part < 0.5)
		past_ = true;
	else if(part >= 0.5 && part < 1.0 - stick)
		past_ = false;
	double refreshes = std::ceil(x);
	if(past_ && part >= 1.0 - stick)
		refreshes += 1.0;
	double latch = clock.refreshUs + refreshes * period;
	// (one of the few pictures that are ready after the room given: the refresh it
	// can still be in time for)
	bool tooLate = false;
	for(int more = 0; more < 4 && ready > latch - guardUs; more++)
	{
		latch += period;
		tooLate = true;
	}

	// ---- when to hand it over
	// Between the refresh before (after which it can only be part of this one) and
	// this one's limit, and as early as that allows: the sooner Windows has the
	// picture, the surer it is part of what the refresh shows (a busy desktop makes
	// it settle a refresh a millisecond or two earlier).
	const double first = latch - period + afterUs;
	const double last = latch - guardUs;
	const double at = std::max(ready, first);
	// Never kept longer than the room allowed, twice (a picture that comes as much
	// before the others as the latest one accepted comes after them), and the
	// limits: one that is ready so early goes at once, like a stray one. So does
	// everything should something above have gone wrong: a picture shown now is
	// worth more than one shown right.
	if(at > last || at - ready > 2.0 * capUs + keepUs_ + guardUs + afterUs + stick * period)
		return plan;
	// (the next picture of the stream is due before this one's time begins: not waited for)
	if(deadlineUs > 0 && at > static_cast<double>(deadlineUs))
	{
		plan.presentAtUs = std::max(readyUs, deadlineUs);
		plan.cut = true;
		Behind();
		return plan;
	}
	plan.presentAtUs = static_cast<int64_t>(std::ceil(at));
	plan.latestUs = static_cast<int64_t>(last);
	plan.latchUs = latch;
	plan.held = at - ready > 50.0;
	plan.late = tooLate;
	if(plan.held)
		figures_.held++;
	if(plan.late)
		figures_.late++;
	pendingLatchUs_ = latch;
	pendingHeld_ = at <= first + kStartUs;
	return plan;
}

void DisplayPacer::Presented(uint32_t number, int64_t askedUs)
{
	if(!pending_)
		return;
	pending_ = false;
	sent_.push_back(Sent{ number, pendingLatchUs_, static_cast<double>(askedUs), pendingHeld_ });
	while(sent_.size() > kSent)
		sent_.pop_front();
}

void DisplayPacer::Shown(uint32_t number, double shownUs, double periodUs, bool onGrid)
{
	if(periodUs <= 0.0 || (haveShown_ && number == shownNumber_))
		return;

	// ---- how long the pictures stayed on screen
	// Counted between two presentations that follow each other only. The
	// statistics skip some, and what lies between two that do not follow cannot be
	// told apart: one refresh then three would read as two and two.
	if(haveShown_ && number - shownNumber_ == 1)
	{
		const double between = std::round((shownUs - shownUs_) / periodUs);
		if(between >= 0.0 && between < 4096.0)
			figures_.stayed[std::min(static_cast<int>(between), 12)]++;
	}
	haveShown_ = true;
	shownNumber_ = number;
	shownUs_ = shownUs;

	// ---- was it shown at the refresh it was meant for?
	while(!sent_.empty() && static_cast<int32_t>(sent_.front().number - number) < 0)
		sent_.pop_front();
	if(sent_.empty() || sent_.front().number != number)
		return;
	const Sent sent = sent_.front();
	sent_.pop_front();
	if(sent.latchUs == 0.0 || !onGrid)
		return;
	const int depth = static_cast<int>(std::lround((shownUs - sent.latchUs) / periodUs));

	// What a refresh settles is on screen a fixed number of refreshes later (one,
	// when Windows composes the desktop; none, when the picture goes straight to the
	// display). That usual number is told by the presentations handed over at the
	// very start of their time: the limit before a refresh cannot make those land
	// elsewhere, so when several in a row land at another number, it is the display
	// path that changed (Windows running a refresh late on a busy desktop, a window
	// no longer composed), not a limit that is wrong.
	if(anyRunLength_ > 0 && depth == anyRunDepth_)
		anyRunLength_++;
	else
	{
		anyRunDepth_ = depth;
		anyRunLength_ = 1;
	}
	const auto usualIs = [&](int usual) {
		depth_ = usual;
		depthKnown_ = true;
		earlyHeld_ = 0;
		// (another way to the display, perhaps: its own limit, and nothing of what the
		// other one was being told)
		sinceMissed_ = kLongAgo;
		guardAsMeantUs_ = Guard().us;
		figures_.guardUs = Guard().us;
	};
	if(sent.held)
	{
		otherRunLength_ = 0;
		depths_.push_back(depth);
		while(depths_.size() > kDepths)
			depths_.pop_front();
		if(heldRunLength_ > 0 && depth == heldRunDepth_)
			heldRunLength_++;
		else
		{
			heldRunDepth_ = depth;
			heldRunLength_ = 1;
		}
		if(heldRunLength_ >= kAdoptRun && (!depthKnown_ || heldRunDepth_ != depth_))
			usualIs(heldRunDepth_);
		// When those very presentations land now on one refresh, now on another, a
		// third of the time, this display does not show pictures by the clock it
		// gives (a variable refresh rate, most likely), and aiming only delays them.
		// (The presentations handed over later say nothing of it: they are the ones a
		// limit that is too short sends elsewhere. And a whole stretch shown one
		// refresh later is something else, as said above: those pictures follow each
		// other as evenly as ever.)
		if(depths_.size() >= kDepths && !off_)
		{
			size_t changes = 0;
			for(size_t i = 1; i < depths_.size(); i++)
			{
				if(depths_[i] != depths_[i - 1])
					changes++;
			}
			if(changes > kDepths / 3)
			{
				off_ = true;
				gaveUp_ = true;
			}
		}
	}
	else
	{
		// The others, as long as none of those comes in between: when twice as many in
		// a row land earlier than usual, that is the usual number from then on too.
		// (Later than usual is another matter: that is what a limit that is too short
		// looks like, and it is the limit that moves: see below.)
		if(otherRunLength_ > 0 && depth == otherRunDepth_)
			otherRunLength_++;
		else
		{
			otherRunDepth_ = depth;
			otherRunLength_ = 1;
		}
		if(depthKnown_ && otherRunLength_ >= 2 * kAdoptRun && otherRunDepth_ < depth_)
			usualIs(otherRunDepth_);
	}
	// (none of either yet: what all of them agree on, for a start)
	if(!depthKnown_ && anyRunLength_ >= 2 * kAdoptRun)
		usualIs(anyRunDepth_);
	if(!depthKnown_)
		return;

	const int outcome = depth > depth_ ? 1 : depth < depth_ ? -1 : 0;
	figures_.checked++;
	sinceMissed_ = std::min(sinceMissed_ + 1, kLongAgo);
	sinceEarly_ = std::min(sinceEarly_ + 1, kLongAgo);
	// How long before its refresh it was handed over.
	const double before = sent.latchUs - sent.askedUs;
	if(outcome > 0)
	{
		// Shown later than meant. For a picture handed over when it was ready, well
		// into its time, while those handed over at the start of theirs are shown as
		// meant: Windows had already settled that refresh. It does so earlier when
		// the desktop is busy (it takes the time it thinks it needs), so this limit
		// is not a fixed one: it follows what is seen, a step at a time and never
		// further than this very presentation proves. Not at the first one, though:
		// a single picture shown late is an accident (it only holds back what would
		// have been taken off the limit next).
		figures_.missed++;
		// One handed over at the start of its time, late like the others: it is
		// Windows that runs a refresh late (for a few pictures, or for good: see
		// above), and the limit has no say in that. Until this one told, every late
		// presentation read like a limit that is too short: what the limit was moved
		// by since a presentation last landed as meant was not its doing.
		Limit &guard = Guard();
		if(sent.held)
			guard.Back(guardAsMeantUs_);
		if(!sent.held && heldAsMeant_)
		{
			const double proven = std::min(guard.us + kGuardStepUs, before + 100.0);
			if(proven > guard.us)
			{
				if(sinceMissed_ <= kMissedAgain)
					guard.Further(proven);
				else
					guard.doubt = true;
			}
			sinceMissed_ = 0;
		}
	}
	else if(outcome < 0)
	{
		// Shown earlier. Handed over at the start of its time, it may still have
		// been part of what the refresh before settled (Windows got to that one a
		// little late): told when the next one handed over like it is shown as meant
		// again. The limit after a refresh is then too short; like the other one, it
		// moves at the second time, not at the first. (Several early ones in a row are
		// the usual number changing: see above. Should Windows always settle a
		// refresh that late, that is what happens, and it is the limit before a
		// refresh that ends up keeping every picture on one side of that instant.)
		figures_.early++;
		if(sent.held)
			earlyHeld_++;
	}
	else
	{
		if(sent.held && earlyHeld_ > 0)
		{
			if(sinceEarly_ <= kMissedAgain)
				after_.Further(after_.us + kAfterStepUs);
			else
				after_.doubt = true;
			sinceEarly_ = 0;
			earlyHeld_ = 0;
		}
		// (what the limit before a refresh was when a presentation last landed as meant)
		guardAsMeantUs_ = Guard().us;
	}
	if(sent.held)
		heldAsMeant_ = outcome == 0;
	// What was added to the limits goes back by itself while nothing says they are
	// too short: a desktop that was busy is quiet again, and Windows settles its
	// refreshes later again.
	Guard().Checked();
	after_.Checked();
	figures_.guardUs = Guard().us;
	figures_.afterUs = after_.us;
}

// ---------------------------------------------------------------- pictures that pile up

void Backlog::Reset()
{
	row_ = 0;
	givenUs_ = 0;
	givenFront_ = 0;
	vain_ = 0;
	restUs_ = 0;
	againUs_ = 0;
}

bool Backlog::Near() const
{
	return row_ + 1 >= kPiled;
}

bool Backlog::GiveUp(int inFront, double nowUs, const DisplayPacer::Clock &clock)
{
	if(inFront <= 0)
	{
		// (what the display tells of its room is right, too)
		Reset();
		return false;
	}
	// Nothing was handed over since the picture before was given up: each refresh since then has
	// taken one of those that were waiting.
	if(givenUs_ > 0.0)
	{
		const auto refresh = [&clock](double atUs) { return std::floor((atUs - clock.refreshUs) / clock.periodUs); };
		if(!clock.valid || clock.periodUs <= 0.0)
			vain_++;
		else if(refresh(nowUs - kToldUs) > refresh(givenUs_))
			vain_ = inFront < givenFront_ ? 0 : vain_ + 1;
		givenUs_ = 0.0;
	}
	if(nowUs < againUs_ || ++row_ < kPiled)
		return false;
	row_ = kPiled - kPiledMore;
	if(vain_ >= kInVain)
	{
		vain_ = 0;
		row_ = 0;
		restUs_ = restUs_ <= 0.0 ? kRestUs : std::min(restUs_ * 2.0, kLongestRestUs);
		againUs_ = nowUs + restUs_;
		return false;
	}
	givenUs_ = nowUs;
	givenFront_ = inFront;
	count_++;
	return true;
}

} // namespace psr
