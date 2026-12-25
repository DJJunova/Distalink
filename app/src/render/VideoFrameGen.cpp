#include "render/VideoFrameGen.h"

#include "render/RtxVideo.h"
#include "util/Log.h"

#include <algorithm>
#include <vector>

namespace psr {

namespace {

/// How long the same network must have been wanted before it is made: a window being resized
/// would have one made for every size it goes through.
constexpr int64_t kSettleMs = 400;

void KitLog(void *, int level, const char *message)
{
	if(!message)
		return;
	if(level == PSR_NV_LOG_WARNING)
		LogWarn("vfg", "{}", message);
	else if(level == PSR_NV_LOG_DEBUG)
		LogDebug("vfg", "{}", message);
	else
		LogInfo("vfg", "{}", message);
}

} // namespace

VideoFrameGen::~VideoFrameGen()
{
	Finish();
	Release();
}

void VideoFrameGen::Collect(const Wanted *wanted)
{
	if(!loader_.joinable() || loading_)
		return;
	loader_.join(); // (it is at its end)
	PsrNvFrameGen *fresh = loaded_.exchange(nullptr);
	if(!wanted || loadingFor_ != *wanted)
	{
		if(fresh)
			api_->FrameGenDestroy(fresh); // (something else is wanted by now, or nothing)
	}
	else if(fresh)
	{
		Drop();
		generator_ = fresh;
		inUse_ = *wanted;
		took_.clear();
		made_ = 0;
	}
	else
		failed_ = true;
}

void VideoFrameGen::Drop()
{
	if(generator_ && api_)
		api_->FrameGenDestroy(generator_);
	generator_ = nullptr;
}

VideoFrameGen::State VideoFrameGen::Want(ID3D11Device *device, const Wanted &wanted)
{
	const int64_t now = static_cast<int64_t>(GetTickCount64());
	if(wanted != asked_)
	{
		asked_ = wanted;
		askedMs_ = now;
		failed_ = false;
	}
	Collect(&wanted);
	if(generator_ && inUse_ == wanted)
		return State::Ready;
	if(failed_)
		return State::Failed;
	if(loader_.joinable() || now - askedMs_ < (generator_ ? kSettleMs : 0))
		return State::Loading;
	if(!api_)
		api_ = NvidiaModule();
	if(!api_ || !api_->FrameGenCreate || wanted.folder.empty())
	{
		failed_ = true;
		return State::Failed;
	}
	// (the one in use is of no more use, and two of them could be more than the card holds)
	Drop();
	loadingFor_ = wanted;
	loading_ = true;
	device->AddRef();
	loader_ = std::thread([this, device, wanted] {
		SetThreadDescription(GetCurrentThread(), L"Distalink frame generation loader");
		// (the stream goes on meanwhile: this comes after everything it needs)
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		loaded_ = api_->FrameGenCreate(device, wanted.folder.c_str(), wanted.width, wanted.height, wanted.tenBit ? 1 : 0, wanted.mode, KitLog, nullptr);
		device->Release();
		loading_ = false;
	});
	return State::Loading;
}

void VideoFrameGen::Finish()
{
	if(!loader_.joinable())
		return;
	loader_.join();
	if(PsrNvFrameGen *fresh = loaded_.exchange(nullptr))
		api_->FrameGenDestroy(fresh);
}

void VideoFrameGen::Release()
{
	Collect(nullptr);
	Drop();
	asked_ = {};
	inUse_ = {};
	failed_ = false;
}

double VideoFrameGen::PictureMs() const
{
	if(took_.size() < 8)
		return 0.0;
	std::vector<double> sorted(took_.begin(), took_.end());
	std::nth_element(sorted.begin(), sorted.begin() + static_cast<ptrdiff_t>(sorted.size() / 2), sorted.end());
	return sorted[sorted.size() / 2];
}

bool VideoFrameGen::Pair(ID3D11Texture2D *previous, ID3D11Texture2D *current, bool follows)
{
	if(!generator_)
		return false;
	if(api_->FrameGenPair(generator_, previous, current, follows ? 1 : 0))
		return true;
	Drop();
	failed_ = true;
	return false;
}

bool VideoFrameGen::Picture(float t, ID3D11Texture2D *output)
{
	if(!generator_)
		return false;
	LARGE_INTEGER begun, done, frequency;
	QueryPerformanceCounter(&begun);
	const bool made = api_->FrameGenPicture(generator_, t, output) != 0;
	QueryPerformanceCounter(&done);
	QueryPerformanceFrequency(&frequency);
	if(made)
	{
		// (the first ones of a network take longer than all the others)
		if(++made_ > 4)
		{
			took_.push_back(static_cast<double>(done.QuadPart - begun.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart));
			while(took_.size() > 15)
				took_.pop_front();
		}
		return true;
	}
	Drop();
	failed_ = true;
	return false;
}

} // namespace psr
