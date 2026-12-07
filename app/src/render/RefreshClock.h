#pragma once

#include <cstddef>
#include <deque>

namespace psr {

/// The display's refreshes as a steady grid, from readings that are not all good.
///
/// Windows tells a swap chain when "the last refresh" was, and how many there
/// have been. On a quiet system both are exact. On a busy one (measured on
/// Windows 11 at 240 Hz, the desktop redrawn by another program meanwhile) one
/// time in twenty is 0.3 to 1.3 ms late, and the count skips refreshes: one in
/// four for whole stretches. A refresh time taken as it comes then puts every
/// limit of the pacer a millisecond off for that picture, and a period measured
/// from the count is a third too long.
///
/// So only the times are used, and many of them: most are exact, and exact
/// times lie on a grid. The period is the one most pairs of readings a set
/// number apart agree on, starting from the period the display is said to have
/// (which may be a few hundredths off: Windows calls 59.94 Hz "59"); the grid's
/// position is where most readings are. A reading that is off the grid is a
/// late one: the refresh it stands for is the grid's last one before it.
///
/// Not thread safe: one thread owns it.
class RefreshClock
{
public:
	/// nominalUs: the period the display is said to have (0: not known, no clock).
	void Reset(double nominalUs);
	/// A reading: the time given for a refresh (the same one again changes nothing).
	void Read(double syncUs);
	/// Enough readings agree on a grid.
	bool Valid() const { return valid_; }
	double PeriodUs() const { return periodUs_; }
	/// A refresh of the grid: the one the last reading stands for.
	double RefreshUs() const { return anchorUs_; }
	/// The refresh a reading stands for.
	double Snap(double syncUs) const;
	/// How far a reading is from the grid's nearest refresh (after it: positive).
	double OffGrid(double syncUs) const;
	double NominalUs() const { return nominalUs_; }

private:
	void Fit();

	double nominalUs_ = 0;
	double periodUs_ = 0;
	double anchorUs_ = 0;
	bool valid_ = false;
	std::deque<double> times_; // the last readings, each once, in the order they came
};

} // namespace psr
