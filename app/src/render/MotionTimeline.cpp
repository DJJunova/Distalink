#include "render/MotionTimeline.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace psr {

namespace {

/// Pictures the line goes through (three seconds at 60 per second: what is shown follows it,
/// and it must be far steadier than the pictures it is drawn from).
constexpr size_t kSamples = 180;
constexpr size_t kLeastSamples = 8;
/// Pictures in a row that are nowhere near the line: it is drawn anew from them.
constexpr int kStrays = 6;
/// Pictures that say whether the stream has another rate than was asked for, and from what
/// difference on.
constexpr size_t kLately = 30;
constexpr double kOtherRate = 0.08;
constexpr double kAskedAgain = 0.04;
/// Pictures whose lateness, and gaps whose length, say what the delay has to be.
constexpr size_t kLate = 48;
constexpr size_t kGaps = 32;
/// The delay is made for a longer gap when this share of the last ones are that long, and
/// for a shorter one again when no more than that are: a game at 30 that misses a beat now
/// and then keeps the delay of a game at 30 (those few are bridged), and one that runs at
/// anything between 30 and 60 gets that of a game at 30, for good.
constexpr double kLongerFrom = 0.25;
constexpr double kShorterFrom = 0.10;
/// The most the motion is sped up to win delay back, and slowed down to gain some.
constexpr double kFaster = 0.02;
constexpr double kSlower = 0.05;
constexpr double kPressed = 0.25; // (see FurthestDelayUs)
/// A difference the motion does not make up for by its speed: it goes there at once.
constexpr double kJumpIntervals = 2.0;
/// How far from a whole number of refreshes per picture of the stream still counts as one: the
/// refresh its pictures fall on then slips once in eighty pictures at most.
constexpr double kInStep = 0.012;
/// Once a refresh is held, the share of a refresh the delay may be short of what is wanted, or
/// more than a refresh too long, before another one is chosen.
constexpr double kHold = 0.1;
/// How near to a refresh (as a share of the time between two) a picture of the console's is
/// shown as it is rather than one made for the refresh's very instant.
constexpr double kNear = 0.2;
/// The motion on screen never goes back by more than this, in pictures of the stream.
constexpr double kBack = 0.1;

double Quantile(std::vector<double> &values, double share)
{
	if(values.empty())
		return 0.0;
	const auto at = values.begin() + static_cast<ptrdiff_t>(static_cast<double>(values.size() - 1) * share);
	std::nth_element(values.begin(), at, values.end());
	return *at;
}

double Quantile(const std::deque<double> &values, double share)
{
	std::vector<double> copy(values.begin(), values.end());
	return Quantile(copy, share);
}

} // namespace

// ------------------------------------------------------------------ the stream's own rhythm

void StreamLine::Reset(double nominalUs)
{
	nominalUs_ = askedUs_ = nominalUs > 1000.0 ? nominalUs : 16683.0;
	lately_.clear();
	Restart();
}

void StreamLine::Restart()
{
	samples_.clear();
	slopeUs_ = nominalUs_;
	origin_ = 0;
	baseUs_ = 0;
	usualUs_ = 0;
	spreadUs_ = 0;
	strays_ = 0;
}

double StreamLine::OwnInterval() const
{
	if(lately_.size() < kLately)
		return nominalUs_;
	const auto between = [this](size_t i, size_t j) { return (lately_[j].atUs - lately_[i].atUs) / (lately_[j].index - lately_[i].index); };
	const size_t last = lately_.size() - 1, half = lately_.size() / 2;
	const double mean = between(0, last);
	// (taken for another rate, on a link that was slower than the stream for a moment: back to
	// the one asked for as soon as the pictures come at it again)
	const auto asked = [this](double value) { return std::fabs(value / askedUs_ - 1.0) < kAskedAgain; };
	if(nominalUs_ != askedUs_ && asked(mean) && asked(between(0, half)) && asked(between(half, last)))
		return askedUs_;
	if(mean < 4000.0 || mean > 110000.0 || std::fabs(mean / nominalUs_ - 1.0) < kOtherRate)
		return nominalUs_;
	// A hold-up, and the pictures that come in a bunch after it, change the mean of this many
	// pictures as much as another rate would. They do not move the middle one of all the
	// intervals there are between two of them; and with another rate, the first half of them
	// and the second both have it.
	std::vector<double> all;
	all.reserve(lately_.size() * lately_.size() / 2);
	for(size_t i = 0; i < last; i++)
	{
		for(size_t j = i + 1; j <= last; j++)
			all.push_back(between(i, j));
	}
	const double own = Quantile(all, 0.5);
	const auto near = [own](double value) { return std::fabs(value / own - 1.0) < 0.05; };
	return std::fabs(own / nominalUs_ - 1.0) >= kOtherRate && near(mean) && near(between(0, half)) && near(between(half, last)) ? own : nominalUs_;
}

bool StreamLine::Add(int64_t index, double atUs)
{
	const double x = static_cast<double>(index);
	bool another = false;
	if(!lately_.empty() && (x <= lately_.back().index || atUs < lately_.back().atUs))
		lately_.clear();
	lately_.push_back(Sample{ x, atUs });
	while(lately_.size() > kLately)
		lately_.pop_front();
	if(const double own = OwnInterval(); own != nominalUs_)
	{
		nominalUs_ = own;
		Restart();
		another = true;
	}
	if(!samples_.empty() && (x <= samples_.back().index || atUs < samples_.back().atUs || atUs - samples_.back().atUs > 15.0 * nominalUs_))
	{
		// (numbers that begin again, a long pause: nothing of what was holds)
		Restart();
	}
	if(samples_.size() >= kLeastSamples)
	{
		const double off = atUs - Place(x);
		if(std::fabs(off) > std::max(0.9 * slopeUs_, 5.0 * spreadUs_))
		{
			// A picture held up by a hiccup says nothing of the rhythm; several in a row
			// that are all elsewhere are the rhythm from now on.
			if(++strays_ < kStrays)
				return another;
			Restart();
		}
		else
			strays_ = 0;
	}
	samples_.push_back(Sample{ x, atUs });
	while(samples_.size() > kSamples)
		samples_.pop_front();
	Fit();
	return another;
}

void StreamLine::Fit()
{
	// (counted from the newest one: these are large numbers)
	origin_ = samples_.back().index;
	const double y0 = samples_.back().atUs;
	const double count = static_cast<double>(samples_.size());
	double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
	for(const Sample &sample : samples_)
	{
		const double x = sample.index - origin_, y = sample.atUs - y0;
		sx += x;
		sy += y;
		sxx += x * x;
		sxy += x * y;
	}
	const double scatter = count * sxx - sx * sx;
	slopeUs_ = nominalUs_;
	if(samples_.size() >= kLeastSamples && scatter > 0.0)
	{
		const double slope = (count * sxy - sx * sy) / scatter;
		// (a console's 59.94 is within a thousandth of the 60 asked for; the few first
		// pictures of an irregular stream can make it look like anything)
		const double leeway = samples_.size() >= 60 ? 0.05 : 0.01;
		slopeUs_ = std::clamp(slope, nominalUs_ * (1.0 - leeway), nominalUs_ * (1.0 + leeway));
	}
	baseUs_ = y0 + (sy - slopeUs_ * sx) / count;
	std::vector<double> off;
	off.reserve(samples_.size());
	for(const Sample &sample : samples_)
		off.push_back(sample.atUs - (baseUs_ + (sample.index - origin_) * slopeUs_));
	usualUs_ = Quantile(off, 0.25);
	spreadUs_ = Quantile(off, 0.9) - usualUs_;
}

// ---------------------------------------------------------------------- what is shown when

void MotionTimeline::Reset(double nominalUs)
{
	line_.Reset(nominalUs);
	have_ = pair_ = false;
	newest_ = before_ = 0;
	ownShown_ = beforeShown_ = false;
	late_.clear();
	gaps_.clear();
	gap_ = 1;
	delayUs_ = 0;
	started_ = false;
	headAtUs_ = head_ = 0;
	sinceShown_ = 0;
	lastIndex_ = 0;
	shownAny_ = false;
	figures_ = Figures{};
}

void MotionTimeline::Arrived(int64_t index, double atUs)
{
	if(!line_.Add(index, atUs))
		return;
	// (what was late, and by how much, was so for a rhythm that was not the stream's)
	late_.clear();
	started_ = false;
}

void MotionTimeline::Newest(int64_t index, bool follows)
{
	pair_ = have_ && follows && index > newest_;
	if(pair_)
	{
		// (a pause, a menu: not a gap of the game's own rhythm)
		const int64_t gap = index - newest_;
		if(gap <= 6)
		{
			gaps_.push_back(static_cast<int>(gap));
			while(gaps_.size() > kGaps)
				gaps_.pop_front();
			const auto share = [this](int least) {
				return static_cast<double>(std::count_if(gaps_.begin(), gaps_.end(), [least](int g) { return g >= least; })) / static_cast<double>(gaps_.size());
			};
			while(gap_ < 6 && share(gap_ + 1) >= kLongerFrom)
				gap_++;
			while(gap_ > 1 && share(gap_) <= kShorterFrom)
				gap_--;
		}
	}
	before_ = have_ ? newest_ : index;
	beforeShown_ = ownShown_;
	newest_ = index;
	have_ = true;
	ownShown_ = false;
}

void MotionTimeline::Still(int64_t index)
{
	if(!have_ || index <= newest_)
		return;
	// (what was on its way to the newest picture still gets there)
	if(!ownShown_ && head_ < static_cast<double>(newest_))
		return;
	newest_ = before_ = index;
	pair_ = false;
	ownShown_ = beforeShown_ = shownAny_;
	lastIndex_ = std::max(lastIndex_, static_cast<double>(index));
}

void MotionTimeline::Ready(int64_t index, double atUs)
{
	if(!line_.Known())
		return;
	late_.push_back(atUs - line_.Place(static_cast<double>(index)));
	while(late_.size() > kLate)
		late_.pop_front();
}

double MotionTimeline::WantedDelayUs() const
{
	// The first refresh that needs a new picture is the one whose instant is further past the
	// picture before than the motion is carried. By then the new one must have come (its place,
	// one gap of the game later), been worked on, and the picture of that refresh made and
	// handed over. That refresh falls anywhere within a step of that instant: half of one on
	// average is time to spare.
	const double need = late_.empty() ? line_.IntervalUs() * 0.5 : Quantile(late_, late_.size() < 8 ? 1.0 : rules_.reach);
	return std::min(need + rules_.handOverUs + (InStep() ? 0.0 : 0.5 * rules_.periodUs) + CostUs(), FurthestDelayUs());
}

/// The most the motion can be behind: when a pair of pictures is ready, the instant shown is then
/// that of the older one. Further behind, it would be one gone by before either of them, for which
/// there is nothing to make a picture from: the motion would stop between the console's own.
double MotionTimeline::FurthestDelayUs() const
{
	const double usual = late_.empty() ? line_.IntervalUs() * 0.5 : Quantile(late_, 0.5);
	return gap_ * line_.IntervalUs() + usual + rules_.handOverUs + 0.5 * rules_.step * rules_.periodUs;
}

double MotionTimeline::CostUs() const
{
	const double gapUs = gap_ * line_.IntervalUs(), shownUs = rules_.step * rules_.periodUs;
	// Its pictures on refreshes, the instants shown are whole refreshes after the picture
	// before: the first of them past what the motion is carried for needs the new one.
	if(InStep())
		return std::max(gapUs - (std::floor(rules_.carryUs / shownUs + 0.05) + 1.0) * shownUs, 0.0);
	// (never so little that the console's own pictures would come after the refresh nearest
	// to their instant: they would then never be seen as they are)
	return std::max(gapUs - rules_.carryUs - 0.5 * (shownUs + rules_.periodUs), 0.0);
}

bool MotionTimeline::InStep() const
{
	const double refreshes = line_.IntervalUs() / rules_.periodUs;
	return refreshes > 0.9 && std::fabs(refreshes - std::round(refreshes)) < kInStep;
}

double MotionTimeline::DelayToHold(double atUs) const
{
	const double wanted = WantedDelayUs();
	if(!InStep())
		return wanted;
	// (how far the console's pictures are from the refreshes with the delay as it is)
	const double period = rules_.periodUs;
	const double off = (line_.Place(static_cast<double>(newest_)) + delayUs_ - atUs) / period;
	const double held = delayUs_ - (off - std::round(off)) * period;
	if(held < wanted - kHold * period)
		return held + std::ceil((wanted - held) / period - kHold) * period;
	if(held > wanted + (1.0 + kHold) * period)
		return held - std::floor((held - wanted) / period) * period;
	return held;
}

double MotionTimeline::Near() const
{
	// (in step, half a refresh: they are on one, or on their way to it)
	return (InStep() ? 0.5 : kNear) * rules_.periodUs / line_.IntervalUs();
}

double MotionTimeline::IndexFor(double atUs) const
{
	return line_.IndexAt(atUs - delayUs_);
}

MotionTimeline::Show MotionTimeline::At(double atUs)
{
	Show show;
	if(!have_ || !line_.Known())
		return show;
	figures_.refreshes++;
	const double interval = line_.IntervalUs();

	// ---- the instant of this refresh
	// It follows the one before at the game's own speed, a little faster or slower while the
	// delay is not what it should be. (The line it is drawn from moves a little with every
	// picture that comes in, too: that is made up for the same way.)
	if(!started_)
	{
		delayUs_ = WantedDelayUs();
		delayUs_ = DelayToHold(atUs);
	}
	else
	{
		const double passed = std::max(0.0, atUs - headAtUs_);
		// (further behind than there are pictures for, as after a moment the card was too busy:
		// back to where there are some without waiting)
		pressed_ = delayUs_ > FurthestDelayUs() + rules_.periodUs;
		delayUs_ += std::clamp(DelayToHold(atUs) - delayUs_, -(pressed_ ? kPressed : kFaster) * passed, kSlower * passed);
	}
	const double aim = IndexFor(atUs);
	double index = aim;
	if(started_)
	{
		const double passed = std::max(0.0, atUs - headAtUs_) / interval;
		const double straight = head_ + passed;
		const double off = aim - straight;
		if(std::fabs(off) > kJumpIntervals)
			figures_.jumps++;
		else
			index = straight + std::clamp(off, -(kSlower + 0.01) * passed, ((pressed_ ? kPressed : kFaster) + 0.01) * passed);
	}
	started_ = true;
	headAtUs_ = atUs;
	head_ = index;
	sinceShown_++;

	// ---- the picture that shows it
	const double newest = static_cast<double>(newest_), before = static_cast<double>(before_);
	const double near = Near();
	const auto repeat = [&] {
		show.kind = shownAny_ ? Kind::Repeat : Kind::Own;
		show.index = shownAny_ ? lastIndex_ : newest;
		if(!shownAny_)
		{
			shownAny_ = true;
			ownShown_ = true;
			sinceShown_ = 0;
			lastIndex_ = newest;
			figures_.own++;
		}
		return show;
	};
	const auto shown = [&](Kind kind, double phase, double at) {
		show.kind = kind;
		show.phase = phase;
		show.index = at;
		shownAny_ = true;
		sinceShown_ = 0;
		lastIndex_ = at;
		return show;
	};
	// Never back: after a hold-up that outlasted what the motion can be carried on for, the
	// delay grows all at once, and the instant is one already gone by. The picture on screen
	// waits for the motion to come up to it again.
	const auto back = [this](double at) { return shownAny_ && at < lastIndex_ - kBack; };
	if(back(index) && lastIndex_ > before)
	{
		figures_.frozen++;
		return repeat();
	}
	// The console's own picture, when its instant is this refresh's.
	if(!ownShown_ && std::fabs(index - newest) <= near && !back(newest))
	{
		ownShown_ = true;
		figures_.own++;
		return shown(Kind::Own, 1.0, newest);
	}
	if(pair_ && !beforeShown_ && std::fabs(index - before) <= near && !back(before))
	{
		beforeShown_ = true;
		figures_.own++;
		return shown(Kind::Before, 0.0, before);
	}
	// (one new picture every `step` refreshes; the console's own ones set the pace of the others)
	if(shownAny_ && sinceShown_ < rules_.step)
		return repeat();
	if(!pair_)
	{
		// Nothing goes before it: it is shown when its time comes.
		if(ownShown_ || (shownAny_ && index < newest))
			return repeat();
		ownShown_ = true;
		figures_.own++;
		return shown(Kind::Own, 1.0, newest);
	}
	const double gap = newest - before;
	if(index <= before)
	{
		// (the delay grew all at once, or the picture before was never shown)
		if(shownAny_ && lastIndex_ >= before)
			return repeat();
		beforeShown_ = true;
		figures_.own++;
		return shown(Kind::Before, 0.0, before);
	}
	if(index < newest)
	{
		figures_.between++;
		return shown(Kind::Between, (index - before) / gap, index);
	}
	// Past the newest: its motion carried on, no further than allowed.
	const double most = newest + rules_.carryMostUs / interval;
	const double at = std::min(index, most);
	if(shownAny_ && at <= lastIndex_ + 1.0e-6)
	{
		figures_.frozen++;
		return repeat();
	}
	figures_.beyond++;
	if((index - newest) * interval > rules_.carryUs + rules_.step * rules_.periodUs)
		figures_.bridged++;
	return shown(Kind::Beyond, 1.0 + (at - newest) / gap, at);
}

bool MotionTimeline::Settled(double atUs) const
{
	return have_ && IndexFor(atUs) <= static_cast<double>(newest_) + (ownShown_ ? 0.0 : Near());
}

} // namespace psr
