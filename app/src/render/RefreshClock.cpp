#include "render/RefreshClock.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace psr {

namespace {

/// Readings kept (two seconds of them at 60 pictures per second), and the fewest a
/// grid is told from.
constexpr size_t kReadings = 128;
constexpr size_t kLeastReadings = 6;
/// The period is measured between readings this many apart at first (the period
/// the display is said to have may be well off: Windows calls 59.94 Hz "59"), then
/// half of those kept apart: the further, the finer.
constexpr size_t kFirstApart = 4;
constexpr size_t kLeastForPeriod = 24;
/// A reading is on the grid within this (exact ones are within a few hundredths
/// of a millisecond; late ones are tenths of a millisecond off and more).
constexpr double kOnGridUs = 60.0;
/// At least this share of the readings must be on it: otherwise there is no grid
/// (a display that refreshes when pictures come, not by a clock).
constexpr double kLeastOnGrid = 0.5;
/// A reading may be this share of a refresh before the refresh it stands for (more
/// than that before one, it is a late reading of the one before).
constexpr double kMostEarly = 0.25;
/// The grid is where the latest of the readings on it are: this many of them.
constexpr size_t kLatest = 9;
/// Readings further apart than this are not of one run of refreshes.
constexpr double kPauseUs = 1000000.0;

} // namespace

void RefreshClock::Reset(double nominalUs)
{
	nominalUs_ = nominalUs;
	periodUs_ = nominalUs;
	anchorUs_ = 0.0;
	valid_ = false;
	times_.clear();
}

void RefreshClock::Read(double syncUs)
{
	if(nominalUs_ <= 0.0)
		return;
	if(!times_.empty())
	{
		if(syncUs == times_.back())
			return;
		// (time that goes back, or a long silence: another display, another mode, a
		// window that was hidden. What was measured is of what was before; the
		// period found is kept to start from, it is most likely still the display's.)
		if(syncUs < times_.back() || syncUs - times_.back() > kPauseUs)
		{
			times_.clear();
			valid_ = false;
		}
	}
	times_.push_back(syncUs);
	while(times_.size() > kReadings)
		times_.pop_front();
	Fit();
}

void RefreshClock::Fit()
{
	const size_t count = times_.size();
	if(count < kLeastReadings)
	{
		valid_ = false;
		return;
	}
	const double last = times_.back();

	// ---- the period: what most pairs of readings a set number apart agree on
	// (each pair gives the time between the two over the refreshes that makes, by
	// the period known so far; a pair with a late reading is a little off, and the
	// median leaves those out)
	if(count >= 2 * kFirstApart)
	{
		const size_t apart = count >= kLeastForPeriod ? count / 2 : kFirstApart;
		std::vector<double> periods;
		periods.reserve(count - apart);
		for(size_t i = apart; i < count; i++)
		{
			const double between = times_[i] - times_[i - apart];
			const double refreshes = std::round(between / periodUs_);
			if(refreshes >= 1.0)
				periods.push_back(between / refreshes);
		}
		if(periods.size() >= kFirstApart)
		{
			std::nth_element(periods.begin(), periods.begin() + static_cast<std::ptrdiff_t>(periods.size() / 2), periods.end());
			periodUs_ = periods[periods.size() / 2];
		}
	}

	// ---- the grid's position: where most readings are
	// Each reading against the last one, in whole periods and what is left over;
	// those left-overs gather at one value when the readings are on a grid (not 0
	// when the last reading is itself a late one).
	std::vector<double> over;
	over.reserve(count);
	for(double time : times_)
	{
		const double from = time - last;
		over.push_back(from - std::round(from / periodUs_) * periodUs_);
	}
	std::vector<double> sorted = over;
	std::sort(sorted.begin(), sorted.end());
	// (the densest stretch of 2 x kOnGridUs, going round: the left-overs are of a circle)
	size_t best = 0, bestFirst = 0;
	size_t end = 0;
	for(size_t first = 0; first < count; first++)
	{
		if(end < first)
			end = first;
		while(end + 1 < first + count)
		{
			const size_t next = end + 1;
			const double value = next < count ? sorted[next] : sorted[next - count] + periodUs_;
			if(value - sorted[first] > 2.0 * kOnGridUs)
				break;
			end = next;
		}
		if(end - first + 1 > best)
		{
			best = end - first + 1;
			bestFirst = first;
		}
	}
	if(static_cast<double>(best) < std::max(static_cast<double>(kLeastReadings), static_cast<double>(count) * kLeastOnGrid))
	{
		valid_ = false;
		return;
	}
	// Of the readings gathered there, the latest ones say where the grid is now (the
	// period is known to a few millionths at best: over two seconds that adds up).
	const double lowest = sorted[bestFirst];
	std::vector<double> latest;
	latest.reserve(kLatest);
	for(size_t i = count; i-- > 0 && latest.size() < kLatest;)
	{
		double above = over[i] - lowest;
		if(above < 0.0)
			above += periodUs_;
		if(above <= 2.0 * kOnGridUs)
			latest.push_back(lowest + above);
	}
	std::nth_element(latest.begin(), latest.begin() + static_cast<std::ptrdiff_t>(latest.size() / 2), latest.end());
	double middle = latest[latest.size() / 2];
	if(middle > periodUs_ * 0.5)
		middle -= periodUs_;
	// The last reading is on the grid, a little before it (measured: a tenth of a
	// millisecond now and then), or late: by up to two milliseconds as measured,
	// taken here for up to three quarters of a refresh. The refresh it stands for
	// is the grid's nearest one in the first two cases, the one before it in the last.
	anchorUs_ = last + middle;
	if(middle > periodUs_ * kMostEarly)
		anchorUs_ -= periodUs_;
	valid_ = true;
}

double RefreshClock::Snap(double syncUs) const
{
	if(!valid_ || periodUs_ <= 0.0)
		return syncUs;
	// The grid's refresh the reading is at, a little before, or up to three
	// quarters of a refresh after.
	return anchorUs_ + std::floor((syncUs - anchorUs_) / periodUs_ + kMostEarly) * periodUs_;
}

double RefreshClock::OffGrid(double syncUs) const
{
	if(!valid_ || periodUs_ <= 0.0)
		return 0.0;
	const double from = syncUs - anchorUs_;
	return from - std::round(from / periodUs_) * periodUs_;
}

} // namespace psr
