#include "render/ReflexWatch.h"

#include <algorithm>

namespace psr {

void ReflexWatch::Reset()
{
	std::fill(std::begin(kept_), std::end(kept_), int64_t{ 0 });
	next_ = 0;
	count_ = 0;
	sumUs_ = 0;
	told_ = false;
}

int64_t ReflexWatch::KeptBack(int64_t beforeUs, int64_t afterUs, int64_t dueUs, uint64_t replaced, double intervalUs)
{
	int64_t kept = 0;
	if(dueUs != 0 && dueUs < afterUs)
		kept = afterUs - std::max(dueUs, beforeUs);
	if(replaced > 0 && intervalUs > 0.0)
		kept += static_cast<int64_t>(static_cast<double>(replaced) * intervalUs);
	return std::max<int64_t>(kept, 0);
}

int64_t ReflexWatch::PresentKept(int64_t tookUs)
{
	return std::max<int64_t>(tookUs - kPresentUs, 0);
}

bool ReflexWatch::CardBusy(double workUs, double intervalUs)
{
	return intervalUs > 0.0 && workUs > intervalUs * kBusyShare;
}

bool ReflexWatch::Add(int64_t keptUs, bool cardBusy)
{
	const int64_t counted = cardBusy ? 0 : std::clamp<int64_t>(keptUs, 0, kMostEachUs);
	sumUs_ += counted - kept_[next_];
	kept_[next_] = counted;
	next_ = (next_ + 1) % kPictures;
	count_ = std::min(count_ + 1, kPictures);
	if(told_ || sumUs_ <= kMostUs)
		return false;
	told_ = true;
	return true;
}

} // namespace psr
