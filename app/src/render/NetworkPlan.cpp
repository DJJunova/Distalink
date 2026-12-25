#include "render/NetworkPlan.h"

#include <algorithm>
#include <iterator>

namespace psr {

namespace {

/// The share of the time between two pictures of the game the card may be busy for: to begin
/// something more, and to go on with it (what it takes varies from one second to the next).
/// Measured on the display: at 86 % one refresh in a thousand goes without its picture, at 96 % one
/// in twenty-five.
constexpr double kToBegin = 0.80;
constexpr double kToGoOn = 0.90;
/// First guesses, in milliseconds, on the quick side: what is never begun is never measured.
constexpr double kMotionMs = 2.4;
constexpr double kDetailMs = 0.8;
constexpr double kNetworkMs = 2.0;
/// (the finest one: so many times what the other was measured to take)
constexpr double kFinestTimes = 3.2;
/// (one of Distalink's own, finished: so many times what the same made at once takes)
constexpr double kFinishedTimes = 2.2;
/// So much more time for a picture, and the question is another one.
constexpr double kMoreTime = 1.2;
/// How long before something given up is tried again, the first time and at most.
constexpr int64_t kRestUs = 5000000;
constexpr int64_t kRestMostUs = 320000000;
/// How long what was begun may take to show what it takes (a network has to be loaded first).
constexpr int64_t kShowUs = 3000000;
/// The share of the last pairs of pictures that are nearer to each other than as a rule, for them to
/// be reckoned with, and to be left out again (for so long): a game at 30 that misses a beat now and
/// then is a game at 30.
constexpr double kCommon = 0.10;
constexpr double kRare = 0.04;
constexpr int64_t kRareUs = 5000000;
constexpr double kOnePair = 0.03;
constexpr int64_t kNetworkRestUs = 60000000;
constexpr int64_t kNetworkRestMostUs = 960000000;
/// The network's picture brought to the window's size, and nothing else.
constexpr double kEnlargedMs = 0.2;

double Known(double ms, double guess)
{
	return ms > 0.0 ? ms : guess;
}

/// What something that is not being done would take: as it did when it went well (good); else as it
/// was measured, unless that was more than one would think (it may have been a bad moment: it is
/// tried again, less and less often).
double Hoped(double good, double ms, double guess)
{
	return good > 0.0 ? good : std::min(Known(ms, guess), guess);
}

} // namespace

double Extra::Share(double gapMs) const
{
	return on_ || (wellMs_ > 0.0 && gapMs > wellMs_ * 0.99) ? kToGoOn : kToBegin;
}

bool Extra::Decide(bool fits, bool known, double gapMs, int64_t nowUs)
{
	begun_ = false;
	if(on_)
	{
		if(fits && known)
		{
			shownUs_ = nowUs;
			shownMs_ = gapMs;
			if(nowUs - triedUs_ > kShowUs)
				wellMs_ = gapMs;
		}
		if(fits || (!known && nowUs - shownUs_ < kShowUs && gapMs * kMoreTime > shownMs_))
			return true;
		on_ = false;
		if(nowUs - triedUs_ <= kShowUs)
			wellMs_ = 0.0; // (come back to, and too much after all)
		// (it had gone well for long: this is something new)
		restUs_ = restUs_ == 0 || nowUs - triedUs_ > 4 * restUs_ ? kRestUs : std::min(restUs_ * 2, kRestMostUs);
		againUs_ = nowUs + restUs_;
		gaveUpMs_ = gapMs;
		return false;
	}
	if(!fits)
		return false;
	if(againUs_ != 0 && gapMs > gaveUpMs_ * kMoreTime)
		againUs_ = restUs_ = 0;
	if(nowUs < againUs_)
		return false;
	on_ = begun_ = true;
	triedUs_ = shownUs_ = nowUs;
	shownMs_ = gapMs;
	return true;
}

void PairPace::Add(int gap, int usual, int64_t nowUs)
{
	if(usual != usual_)
	{
		// (another pace: what was near for the one says nothing of the other)
		std::fill(std::begin(shares_), std::end(shares_), 0.0);
		usual_ = near_ = usual;
	}
	for(int g = 1; g <= kMost; g++)
		shares_[g] += ((g == std::min(gap, kMost) ? 1.0 : 0.0) - shares_[g]) * kOnePair;
	int nearest = usual_;
	for(int g = std::min(usual_ - 1, kMost); g >= 1; g--)
	{
		if(shares_[g] > kCommon)
			nearest = g;
	}
	if(nearest < near_ || (near_ < usual_ && shares_[near_] > kRare))
	{
		near_ = std::min(near_, nearest);
		commonUs_ = nowUs;
	}
	else if(near_ < usual_ && nowUs - commonUs_ > kRareUs)
		near_ = nearest;
}

double NetworkPlan::CostMs(const Costs &costs, double pictures, bool detail, bool halfWay, bool motionAnyway)
{
	double cost = costs.enlarging + pictures * (detail ? Known(costs.detail, kDetailMs) : kEnlargedMs);
	if(detail || motionAnyway)
		cost += Known(costs.motion, kMotionMs);
	// (the one half-way is one of the pictures, or stands between two of them)
	const double network = Known(costs.network, kNetworkMs);
	cost += (halfWay ? std::max(0.0, pictures - 1.0) : pictures) * network;
	if(halfWay)
		cost += Known(costs.finest, network * kFinestTimes);
	return cost;
}

bool NetworkPlan::Fits(const Costs &costs, double gapMs, double pictures, bool detail, bool halfWay, bool motionAnyway)
{
	return CostMs(costs, pictures, detail, halfWay, motionAnyway) < gapMs * kToGoOn;
}

void NetworkPlan::Decide(const Costs &costs, double gapMs, double pictures, bool halfWay, bool motionAnyway, int64_t nowUs)
{
	Costs now = costs;
	if(!detail_.On())
	{
		now.detail = Hoped(good_.detail, costs.detail, kDetailMs);
		// (the motion is not estimated either then, unless for something else)
		if(!motionAnyway)
			now.motion = Hoped(good_.motion, costs.motion, kMotionMs);
	}
	if(!halfWay_.On())
		now.finest = Hoped(good_.finest, costs.finest, Known(costs.network, kNetworkMs) * kFinestTimes);
	const auto fits = [&](bool withHalfWay, double share) { return CostMs(now, pictures, true, withHalfWay, motionAnyway) < gapMs * share; };
	// The detail first: every picture has a use for it, whatever the game's pace.
	const bool hadDetail = detail_.On(), hadHalfWay = halfWay_.On();
	detail_.Decide(fits(false, detail_.Share(gapMs)), costs.detail > 0.0, gapMs, nowUs);
	if(hadDetail)
	{
		good_.detail = detail_.On() ? Known(costs.detail, good_.detail) : detail_.WentWell() ? good_.detail : 0.0;
		good_.motion = detail_.On() ? Known(costs.motion, good_.motion) : detail_.WentWell() ? good_.motion : 0.0;
	}
	// (the finest network is not even loaded before the other one has shown how fast the card is)
	if(!halfWay || !detail_.On() || costs.network <= 0.0 || pictures <= 0.5)
	{
		halfWay_.Stop();
		return;
	}
	halfWay_.Decide(fits(true, halfWay_.Share(gapMs)), costs.finest > 0.0, gapMs, nowUs);
	if(hadHalfWay)
		good_.finest = halfWay_.On() ? Known(costs.finest, good_.finest) : halfWay_.WentWell() ? good_.finest : 0.0;
}

double OwnPlan::CostMs(const Costs &costs, double pictures, bool finished)
{
	const double each = finished ? Known(costs.finished, Known(costs.atOnce * kFinishedTimes, kDetailMs)) : costs.atOnce;
	return costs.enlarging + Known(costs.motion, kMotionMs) + pictures * each;
}

bool OwnPlan::Fits(const Costs &costs, double gapMs, double pictures, bool finished)
{
	return CostMs(costs, pictures, finished) < gapMs * kToGoOn;
}

void OwnPlan::Decide(const Costs &costs, double gapMs, double pictures, int64_t nowUs)
{
	Costs now = costs;
	const bool had = finished_.On();
	if(!had)
		now.finished = Hoped(good_, costs.finished, Known(costs.atOnce * kFinishedTimes, kDetailMs));
	finished_.Decide(CostMs(now, pictures, true) < gapMs * finished_.Share(gapMs), costs.finished > 0.0, gapMs, nowUs);
	if(had)
		good_ = finished_.On() ? Known(costs.finished, good_) : finished_.WentWell() ? good_ : 0.0;
}

void NetworkRest::GivenBack(int64_t nowUs, double gapMs)
{
	// (it had been of use for long since the last time: this is something new)
	restUs_ = restUs_ == 0 || nowUs - backUs_ > 6 * restUs_ ? kNetworkRestUs : std::min(restUs_ * 2, kNetworkRestMostUs);
	againUs_ = nowUs + restUs_;
	backUs_ = nowUs;
	gapMs_ = gapMs;
	resting_ = true;
}

bool NetworkRest::Allowed(int64_t nowUs, double gapMs)
{
	if(resting_ && nowUs < againUs_ && gapMs <= gapMs_ * kMoreTime)
		return false;
	resting_ = false;
	return true;
}

} // namespace psr
