#include "render/NetworkPlan.h"

#include <algorithm>

namespace psr {

namespace {

/// The share of the time between two pictures of the game the card may be busy for: to begin
/// something more, and to go on with it (what it takes varies from one second to the next).
constexpr double kToBegin = 0.76;
constexpr double kToGoOn = 0.83;
/// First guesses, in milliseconds, on the quick side.
constexpr double kMotionMs = 2.0;
constexpr double kDetailMs = 0.5;
constexpr double kNetworkMs = 2.0;
/// (the finest one: so many times what the other was measured to take)
constexpr double kFinestTimes = 4.0;
/// The network's picture brought to the window's size, and nothing else.
constexpr double kEnlargedMs = 0.2;

double Known(double ms, double guess)
{
	return ms > 0.0 ? ms : guess;
}

} // namespace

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

void NetworkPlan::Decide(const Costs &costs, double gapMs, double pictures, bool halfWay, bool motionAnyway)
{
	const auto fits = [&](bool detail, bool withHalfWay, bool goingOn) {
		return CostMs(costs, pictures, detail, withHalfWay, motionAnyway) < gapMs * (goingOn ? kToGoOn : kToBegin);
	};
	// The detail first: every picture has a use for it, whatever the game's pace.
	detail_ = fits(true, false, detail_);
	// (the finest network is not even loaded before the other one has shown how fast the card is)
	halfWay_ = halfWay && costs.network > 0.0 && pictures > 0.5 && fits(detail_, true, halfWay_);
}

} // namespace psr
