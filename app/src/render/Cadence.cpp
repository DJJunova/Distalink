#include "render/Cadence.h"

#include <algorithm>
#include <cmath>

namespace psr {

namespace {

/// Pictures looked at to find a cadence: a little over half a second, and a
/// multiple of every ratio looked for.
constexpr size_t kWindow = 36;
/// Pictures of each kind whose median gives that kind's usual amount.
constexpr size_t kKeep = 18;
/// Gaps between new pictures that must agree.
constexpr size_t kGaps = 12;
/// New pictures that differ by less than this are no motion worth following.
constexpr double kFloor = 0.01;
/// New pictures differ at least this many times more than repeated ones.
constexpr double kContrast = 4.0;
/// The smallest amount told from nothing.
constexpr double kTiny = 1.0e-6;
/// Without a cadence, a copy differs by no more than this from its original (on a real
/// console: 0 to 0.03 by the bit rate), and by this many times less than the pictures of a
/// moving scene around it, of which there must be that many among the last ones.
constexpr double kSame = 0.02;
constexpr double kFarLess = 25.0;
constexpr size_t kAround = 24;
constexpr size_t kMoving = 10;

double Median(const std::deque<double> &values)
{
	if(values.empty())
		return 0.0;
	std::vector<double> sorted(values.begin(), values.end());
	std::nth_element(sorted.begin(), sorted.begin() + static_cast<ptrdiff_t>(sorted.size() / 2), sorted.end());
	return sorted[sorted.size() / 2];
}

template <typename T>
void Keep(std::deque<T> &values, size_t count)
{
	while(values.size() > count)
		values.pop_front();
}

} // namespace

void CadenceDetector::Reset()
{
	window_.clear();
	locked_ = false;
	ratio_ = 1;
	afterNew_ = 0;
	news_.clear();
	repeats_.clear();
	gaps_.clear();
	missed_ = 0;
	unsureGaps_ = 0;
}

CadenceDetector::Kind CadenceDetector::Missed(int skipped)
{
	if(!locked_)
	{
		window_.clear();
		return Kind::New;
	}
	if(++missed_ > 30)
	{
		lost_ = "the pictures could not be measured";
		Reset();
		return Kind::New;
	}
	afterNew_ = std::min(afterNew_ + std::max(skipped, 0), 1000000);
	unsureGaps_ = 2;
	if(afterNew_ < ratio_ - 1)
	{
		afterNew_++;
		return Kind::Repeat;
	}
	afterNew_ = 0;
	return Kind::New;
}

double CadenceDetector::NewLevel() const
{
	return std::max(Median(news_), kFloor);
}

double CadenceDetector::RepeatLevel() const
{
	return std::max(Median(repeats_), kTiny);
}

/// Looks for a cadence in the window. true: found, the detector is locked.
bool CadenceDetector::Learn()
{
	if(window_.size() < kWindow)
		return false;
	std::vector<double> sorted(window_.begin(), window_.end());
	std::sort(sorted.begin(), sorted.end());

	// The widest step between two amounts, with at least a quarter of the pictures
	// below it (repeated) and a fifth above (new).
	const size_t lowest = sorted.size() / 4, highest = sorted.size() / 5;
	double widest = 0.0;
	size_t cut = sorted.size();
	for(size_t k = lowest - 1; k + highest < sorted.size(); k++)
	{
		const double below = std::max(sorted[k], kTiny), above = sorted[k + 1];
		if(above < kFloor)
			continue;
		if(above / below > widest)
		{
			widest = above / below;
			cut = k;
		}
	}
	if(cut == sorted.size() || widest < kContrast)
		return false;
	const double limit = std::sqrt(std::max(sorted[cut], kTiny) * sorted[cut + 1]);

	// The new pictures must come at one and the same distance from each other.
	std::vector<int> gaps;
	int last = -1;
	for(size_t i = 0; i < window_.size(); i++)
	{
		if(window_[i] <= limit)
			continue;
		if(last >= 0)
			gaps.push_back(static_cast<int>(i) - last);
		last = static_cast<int>(i);
	}
	if(gaps.size() < 8 || last < 0)
		return false;
	int ratio = 0;
	size_t agreeing = 0;
	for(int candidate = 2; candidate <= 4; candidate++)
	{
		const size_t count = static_cast<size_t>(std::count(gaps.begin(), gaps.end(), candidate));
		if(count > agreeing)
		{
			agreeing = count;
			ratio = candidate;
		}
	}
	// (four gaps in five: a game that now and then shows a picture one slot late and
	// the next one on time, as many do, has its cadence all the same)
	if(ratio == 0 || agreeing * 10 < gaps.size() * 8)
		return false;

	locked_ = true;
	ratio_ = ratio;
	news_.clear();
	repeats_.clear();
	for(const double value : window_)
		(value > limit ? news_ : repeats_).push_back(value);
	Keep(news_, kKeep);
	Keep(repeats_, kKeep);
	gaps_.assign(gaps.begin(), gaps.end());
	Keep(gaps_, kGaps);
	afterNew_ = static_cast<int>(window_.size()) - 1 - last;
	return true;
}

bool CadenceDetector::CopyAmongMoving(double change) const
{
	if(change > kSame)
		return false;
	std::deque<double> moving;
	for(size_t i = window_.size() > kAround ? window_.size() - kAround : 0; i < window_.size(); i++)
	{
		if(window_[i] > kSame)
			moving.push_back(window_[i]);
	}
	return moving.size() >= kMoving && change * kFarLess <= Median(moving);
}

CadenceDetector::Kind CadenceDetector::Feed(double change, int skipped)
{
	if(!(change >= 0.0)) // (a figure that is not one)
		change = 0.0;
	if(skipped > 0)
	{
		// What was not seen leaves a hole: a cadence cannot be learnt across it, and
		// one already known is counted on as if those pictures had been repeated
		// ones (this picture is then measured against the one before them, which
		// tells whether the game moved on meanwhile).
		if(!locked_)
			window_.clear();
		else
		{
			afterNew_ = std::min(afterNew_ + skipped, 1000000);
			// Which of the missing pictures were new ones is not known: the gaps
			// counted around them prove nothing about the cadence, either way.
			unsureGaps_ = 2;
		}
	}
	window_.push_back(change);
	Keep(window_, kWindow);
	missed_ = 0;

	if(!locked_)
	{
		// The picture that completes the pattern: its kind is known at once.
		if(Learn())
			return afterNew_ > 0 ? Kind::Repeat : Kind::New;
		if(!CopyAmongMoving(change))
		{
			afterNew_ = 0;
			return Kind::New;
		}
		afterNew_ = std::min(afterNew_ + 1, 1000000);
		return Kind::Repeat;
	}

	// ---- judged against the usual amounts of the two kinds
	const double newLevel = NewLevel(), repeatLevel = RepeatLevel();
	const double middle = std::sqrt(newLevel * repeatLevel);
	// (never under a quarter of what a new picture usually differs by: right after
	// a key picture the encoder retouches the copies far more than usual, and that
	// alone must not pass for the game having changed pace)
	const double clearlyNew = std::max(std::sqrt(newLevel * middle), 0.25 * newLevel);
	const double clearlyRepeat = std::sqrt(repeatLevel * middle);
	// In between, the pattern decides: so many repeats follow a new picture.
	const bool expectRepeat = afterNew_ < ratio_ - 1;
	const Kind kind = change >= clearlyNew ? Kind::New : change <= clearlyRepeat ? Kind::Repeat : expectRepeat ? Kind::Repeat : Kind::New;

	if(kind == Kind::New)
	{
		// (a long stay on a fixed picture is not a gap of the cadence)
		const int gap = afterNew_ + 1;
		if(unsureGaps_ > 0)
			unsureGaps_--;
		else if(gap <= 6)
		{
			gaps_.push_back(gap);
			Keep(gaps_, kGaps);
		}
		afterNew_ = 0;
		news_.push_back(change);
		Keep(news_, kKeep);
	}
	else
	{
		afterNew_ = std::min(afterNew_ + 1, 1000000);
		repeats_.push_back(change);
		Keep(repeats_, kKeep);
	}

	// ---- does the cadence still hold?
	// A game does not keep its pace to the picture: now and then one comes a slot
	// late and the next one on time (a gap too long, then one too short), or two
	// come in a row. That is still the same cadence, and following it through
	// such a slip costs nothing: the picture that came early is shown with the
	// next one, on the beat. Seen on a console (2026-12-06): a game at 30 pictures
	// per second gave two short gaps within half a second seven times in a
	// hundred seconds, and each time the cadence was given up and found again a
	// second later, the generated pictures changing their pace twice. The
	// cadence is only given up when a third of the last gaps are short (the game
	// really runs faster) or when fewer than half are the cadence's own.
	const auto early = std::count_if(gaps_.begin(), gaps_.end(), [this](int gap) { return gap < ratio_; });
	const auto agreeing = std::count(gaps_.begin(), gaps_.end(), ratio_);
	const char *lost = nullptr;
	if(early * 3 >= static_cast<ptrdiff_t>(kGaps))
		lost = "new pictures come sooner";
	else if(agreeing * 2 < static_cast<ptrdiff_t>(gaps_.size()))
		lost = "new pictures no longer come at regular intervals";
	else if(NewLevel() < kContrast * RepeatLevel())
		lost = "new and repeated pictures no longer differ";
	if(lost)
	{
		lost_ = lost;
		locked_ = false;
		ratio_ = 1;
		afterNew_ = 0;
		// Learning starts afresh, from the last few pictures.
		Keep(window_, 8);
		news_.clear();
		repeats_.clear();
		gaps_.clear();
		// (a hole seen under this cadence says nothing about the gaps of the next one)
		unsureGaps_ = 0;
		return Kind::New;
	}
	return kind;
}

} // namespace psr
