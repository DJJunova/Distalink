// Frame generation, refresh by refresh: the part of the renderer that gives every refresh of
// the display the picture of its own instant (see MotionTimeline), from the pictures of the
// stream DrawFrame has worked on.
//
// The render thread goes back and forth between two things. A picture of the stream comes in:
// DrawFrame enlarges it, has the motion estimated, and the pair it makes with the one before
// is what is generated from. In between, and as often as the display has refreshes, the
// picture of each refresh is made and handed over (ServeRefreshes). The graphics card does one
// thing after the other, in the order it is asked: the refreshes that fall while it will be
// busy with a new picture get theirs before that work is sent.
#include "render/Renderer.h"

#include "render/D3DDevice.h"
#include "render/PassTimer.h"
#include "render/RenderTools.h"
#include "util/Log.h"

extern "C" {
#include <libavutil/frame.h>
}

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace psr {

namespace {

/// How far ahead the picture of a refresh is handed over when nothing still to come can change
/// it. In step with the display each picture that waits has its own refresh (Windows shows them
/// one after the other, one per refresh: measured, every one of them, whatever the graphics card
/// does meanwhile). Far enough for a picture of the stream that comes early, or two at once, to
/// find every refresh of the motion before it already served.
constexpr double kAheadUs = 20000.0;
/// Pictures that may wait that way, whatever the display.
constexpr UINT kQueuedMost = 8;
/// Before a refresh, the time Windows settles it at: a first guess, which follows what is seen.
constexpr double kGuardUs = 600.0;
constexpr double kGuardMostUs = 4000.0;
/// What is kept on top for this thread to be woken late, or the picture to take longer than usual.
constexpr double kSpareUs = 600.0;
/// Pictures of the game in a row the graphics card had no time for, before it is given less.
constexpr int kLateCycles = 90;
/// How far the motion is carried on at most: as a rule, and when a picture is late.
constexpr double kCarryUs = 16700.0;
constexpr double kBridgeUs = 25000.0;
/// The display announces no room for that long: one picture is handed over all the same.
constexpr int64_t kNoRoomUs = 100000;
/// No picture of the stream for that long: what is on screen stays there, and nothing is made.
constexpr int64_t kStalledUs = 300000;
/// A picture that differs from the one before by no more than this is the same (see
/// IssueMeasure: a tenth of what the smallest cursor that blinks makes). After so many in a row
/// the screen is fixed, a pause or a menu, and only one in that many is still worked on.
constexpr double kTheSame = 0.0005;
constexpr int kFixedAfter = 6;
constexpr int kFixedEvery = 30;

} // namespace

bool Renderer::FrameGenAllowed(const RenderConfig &config) const
{
	// (not while methods are compared side by side, nor in a development view that is not
	// its own: those are about one picture)
	const bool otherView = !config.debugView.empty() && config.debugView.rfind("fg", 0) != 0;
	return config.frameGen > 1 && !config.compare && !otherView && !fgFailed_ && !fgGivenUp_;
}

int64_t Renderer::PlaceInStream(const AVFrame *frame)
{
	// (the numbers go up by more than one where pictures were lost on the way, and begin again
	// when the test playback does: what is counted here never goes back)
	streamPlace_ += frame->pts > streamNumber_ && streamNumber_ >= 0 ? frame->pts - streamNumber_ : 1;
	streamNumber_ = frame->pts;
	return streamPlace_;
}

/// Something other than the game has changed since the last picture was drawn: a screen where
/// nothing moves is then drawn again.
bool Renderer::RedrawDue()
{
	if(!windowPass_.usable || configChanges_ != configDrawn_ || PeakSettling())
		return true;
	std::lock_guard lock(stateMutex_);
	return !screenshots_.empty();
}

/// Pictures come at whole refreshes: on a display at 144 Hz, "x2" of a stream at 60 per second
/// is a picture at every refresh, and so is "x3". The nearest one to what was asked.
///
/// (Always in step with the display, V-Sync or not: each picture is made for one refresh, and
/// handed over ahead of it. There is nothing to win by showing it across two of them.)
int Renderer::RefreshStep(const RenderConfig &config, double streamUs) const
{
	if(config.frameGen >= kFrameGenAll)
		return 1 + fgStepMore_;
	const double hz = config.displayHz > 0 ? config.displayHz : 60.0;
	const double wanted = 1.0e6 / streamUs * config.frameGen;
	return std::max(1, static_cast<int>(std::lround(hz / wanted))) + fgStepMore_;
}

void Renderer::StartRefreshes(const RenderConfig &config, double streamUs)
{
	if(fgLive_)
		return;
	timeline_.Reset(streamUs);
	fgShown_ = nullptr;
	nextRefreshUs_ = 0;
	fgFullUntilUs_ = 0;
	fgGuardUs_ = kGuardUs;
	fgBusyUs_ = 6000.0;
	fgJudgeUs_ = 3000.0;
	fgReadyValue_ = 0;
	fgReadyAtUs_ = 0;
	fgSooner_ = 0;
	fgToldUs_ = 0;
	fgNoQueue_ = false;
	fgMissedBefore_ = fgMissed_;
	fgLateCycles_ = 0;
	for(Queued &entry : queuedPictures_)
		entry = {};
	// (what the pacer followed is the stream's pictures shown one at a time)
	if(paceMode_ != 0)
		ReportDisplayRhythm();
	RestartPacer(0);
	if(!readyEvent_)
		readyEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	const UINT queue = QueueFor(config);
	SetQueue(queue, queue + 2);
	fgSettling_ = 2;
	fgReportUs_ = NowUs();
	fgReported_ = {};
	fgWindowFigures_ = {};
	fgWindowMissed_ = fgMissed_;
	fgReportedMissed_ = fgMissed_;
	fgLive_ = true;
	LogInfo("render", "Frame generation: every refresh of the display gets the picture of its own instant ({} Hz, a new one every {} refresh(es), {} handed over ahead at most)",
			config.displayHz, RefreshStep(config, streamUs), queue);
}

void Renderer::StopRefreshes()
{
	if(!fgLive_)
		return;
	ReportRefreshes();
	fgLive_ = false;
	fgShown_ = nullptr;
	fgHavePrevious_ = false;
	fgReadyValue_ = 0;
	SetQueue(1, 3);
}

void Renderer::PauseRefreshes()
{
	// (the picture on screen stays there by itself)
	fgShown_ = nullptr;
	fgHavePrevious_ = false;
	nextRefreshUs_ = 0;
}

/// How many pictures may wait for this display: as many as it shows in the time they are
/// handed over ahead.
UINT Renderer::QueueFor(const RenderConfig &config) const
{
	const double displayUs = 1.0e6 / (config.displayHz > 0 ? config.displayHz : 60);
	return std::clamp(static_cast<UINT>(std::ceil(kAheadUs / displayUs)) + 1, 2u, kQueuedMost);
}

/// How many pictures may wait for their refresh, and how many buffers the swap chain has for
/// them. Called with the Direct3D lock held.
void Renderer::SetQueue(UINT pictures, UINT buffers)
{
	auto swapChain2 = swapChain_.try_query<IDXGISwapChain2>();
	if(!swapChain2 || deviceLost_)
		return;
	device_->Context()->OMSetRenderTargets(0, nullptr, nullptr);
	windowTarget_.reset();
	device_->Context()->Flush();
	const HRESULT hr = swapChain_->ResizeBuffers(buffers, static_cast<UINT>(backWidth_), static_cast<UINT>(backHeight_), DXGI_FORMAT_UNKNOWN, swapChainFlags_);
	if(FAILED(hr))
		LogWarn("render", "The swap chain refused {} buffers: {}", buffers, HresultText(hr));
	buffersNew_ = true;
	fgFullSinceUs_ = 0;
	ApplyColorSpace();
	// (a longer queue comes with its signals; one made shorter leaves those it no longer has
	// a use for, some of them still to come: see TakeRoom)
	swapChain2->SetMaximumFrameLatency(pictures);
	if(pictures < queueLength_)
		extraSignals_ += static_cast<int>(queueLength_ - pictures);
	queueLength_ = pictures;
	presentedSinceWait_ = true;
}

/// What Windows says of the refreshes and of the last picture shown: the grid the refreshes
/// are on, whether the desktop is composed (the picture is then on screen a refresh later),
/// and whether the pictures are shown when they were meant to be.
void Renderer::ReadRefreshes(const RenderConfig &config)
{
	const double nominalUs = 1.0e6 / (config.displayHz > 0 ? config.displayHz : 60);
	if(nominalUs != refreshClock_.NominalUs())
		refreshClock_.Reset(nominalUs);
	DXGI_FRAME_STATISTICS statistics{};
	if(FAILED(swapChain_->GetFrameStatistics(&statistics)) || statistics.SyncQPCTime.QuadPart == 0)
	{
		// (another display, buffers made anew: the statistics start again)
		refreshClock_.Reset(nominalUs);
		return;
	}
	const double syncUs = CounterToExactUs(statistics.SyncQPCTime.QuadPart);
	if(syncUs == lastSyncUs_)
		return;
	lastSyncUs_ = syncUs;
	refreshClock_.Read(syncUs);
	if((fgModeCheck_++ & 7) == 0)
	{
		DXGI_FRAME_STATISTICS_MEDIA media{};
		if(auto told = swapChain_.try_query<IDXGISwapChainMedia>(); told && SUCCEEDED(told->GetFrameStatisticsMedia(&media)))
			fgComposed_ = media.CompositionMode == DXGI_FRAME_PRESENTATION_MODE_COMPOSED;
	}
	if(!refreshClock_.Valid() || statistics.PresentRefreshCount != statistics.SyncRefreshCount || std::fabs(refreshClock_.OffGrid(syncUs)) > kOnGridUs)
		return;
	// ---- do the pictures wait for their refresh one after the other? No more than one of them is
	// shown at each when they do. (One shown before the refresh it was meant for proves nothing: the
	// card was late, that refresh was chosen further on, and there was nothing left to wait behind.)
	if(fgToldUs_ > 0.0 && syncUs > fgToldUs_)
	{
		const long shown = static_cast<long>(static_cast<int32_t>(statistics.PresentCount - fgToldNumber_)), refreshes = std::lround((syncUs - fgToldUs_) / refreshClock_.PeriodUs());
		fgSooner_ = shown > refreshes ? fgSooner_ + 1.0 : fgSooner_ * 0.98;
	}
	fgToldNumber_ = statistics.PresentCount;
	fgToldUs_ = syncUs;
	// ---- was that picture shown at the refresh it was handed over for?
	Queued &entry = queuedPictures_[statistics.PresentCount % std::size(queuedPictures_)];
	if(entry.number != statistics.PresentCount || entry.refreshUs <= 0.0)
		return;
	const double period = refreshClock_.PeriodUs();
	const int off = static_cast<int>(std::lround((syncUs - entry.refreshUs) / period));
	entry.refreshUs = 0.0;
	CountDisplayDelay(entry.cameUs, syncUs);
	if(off == 0)
	{
		// (what was added to the limit goes back little by little)
		fgGuardUs_ = std::max(kGuardUs, fgGuardUs_ - 0.5);
		return;
	}
	// Several of them at one refresh, again and again: this display does not make the pictures
	// wait (V-Sync forced off in the driver's settings). Each is then handed over right before
	// its own.
	if(fgSooner_ > 6.0 && !fgNoQueue_)
	{
		fgNoQueue_ = true;
		LogInfo("render", "The display shows pictures as soon as they are handed over: no longer ahead of their refresh");
	}
	// Another one: so are all those that wait behind it, each a refresh after the one before,
	// and the next to be handed over comes right after the last of them. (Which may be sooner
	// than it was moved to: the display held up, that one was put off already meanwhile.)
	double last = syncUs;
	for(Queued &later : queuedPictures_)
	{
		if(later.refreshUs > 0.0 && static_cast<int32_t>(later.number - statistics.PresentCount) > 0)
		{
			later.refreshUs += off * period;
			last = std::max(last, later.refreshUs);
		}
	}
	if(nextRefreshUs_ > 0.0)
		nextRefreshUs_ = std::min(nextRefreshUs_ + off * period, last + period);
	if(off > 0)
	{
		fgMissed_ += static_cast<uint64_t>(std::min(off, 100));
		// (either the graphics card was late, or Windows settles its refreshes earlier than
		// thought, as it does when the desktop is busy)
		fgGuardUs_ = std::min(kGuardMostUs, fgGuardUs_ + 120.0);
	}
	if(TraceOn())
		LogInfo("render", "Refreshes: presentation {} was shown {} refresh(es) {} than meant", statistics.PresentCount, std::abs(off), off > 0 ? "later" : "sooner");
}

/// How long before a refresh its picture has to be handed over to be shown at that one.
double Renderer::RefreshLeadUs() const
{
	return std::clamp(std::max(fgPictureMs_ * 1300.0, MadePictureMs() * 1050.0), 150.0, 14000.0) + fgGuardUs_ + (fgComposed_ ? fgPeriodUs_ : 0.0);
}

/// Gives its picture to every refresh that has to have it before untilUs, and to those further
/// on whose picture nothing still to come can change. Called without the Direct3D lock.
void Renderer::ServeRefreshes(int64_t untilUs)
{
	if(!fgLive_ || !fgShown_ || !windowPass_.usable || deviceLost_ || occluded_ || !running_)
		return;
	RenderConfig config;
	{
		std::lock_guard lock(stateMutex_);
		config = config_;
	}
	const double streamUs = timeline_.Line().IntervalUs();
	const double displayUs = 1.0e6 / (config.displayHz > 0 ? config.displayHz : 60);
	for(int turn = 0; turn < 64; turn++)
	{
		{
			std::lock_guard d3d(device_->Lock());
			ReadRefreshes(config);
			PollGpu(fgPictureTimer_);
			PollGpu(fgFinishedTimer_);
			if(const double ms = PictureTimer().ms; ms > 0.0)
				fgPictureMs_ = ms;
		}
		const int64_t now = NowUs();
		if(now < fgFullUntilUs_)
			break;
		if(now - fgNewestCameUs_ > kStalledUs)
		{
			PauseRefreshes();
			return;
		}
		fgPeriodUs_ = refreshClock_.Valid() ? refreshClock_.PeriodUs() : displayUs;
		const double period = fgPeriodUs_, lead = RefreshLeadUs();
		MotionTimeline::Rules rules;
		rules.periodUs = period;
		rules.step = RefreshStep(config, streamUs);
		rules.handOverUs = lead + kSpareUs;
		rules.carryUs = std::min(std::max(0.0, config.frameGenCarry) * timeline_.GapInUse() * streamUs, kCarryUs);
		rules.carryMostUs = MotionTimeline::CarryMostUs(config.frameGenBridge, rules.carryUs, kBridgeUs, rules.step * period);
		// (a picture that comes too late for its place is bridged by the motion carried on;
		// without that it has to be waited for)
		rules.reach = config.frameGenBridge ? 0.6 : 0.95;
		timeline_.SetRules(rules);

		// ---- the next refresh to be given a picture
		// (on the display's own grid: counted on from the one before, it would keep what the
		// first guess was off by, before anything was known of the refreshes)
		if(refreshClock_.Valid() && nextRefreshUs_ > 0.0)
			nextRefreshUs_ = refreshClock_.RefreshUs() + std::round((nextRefreshUs_ - refreshClock_.RefreshUs()) / period) * period;
		const double least = static_cast<double>(now) + lead;
		if(nextRefreshUs_ < least)
		{
			// Too late for that one (or the first of all): nothing waits for the display any
			// more, and the next is the first refresh there still is time for.
			double first = least;
			if(refreshClock_.Valid())
				first = refreshClock_.RefreshUs() + std::ceil((least - refreshClock_.RefreshUs()) / period) * period;
			if(nextRefreshUs_ > 0.0)
				fgMissed_ += static_cast<uint64_t>(std::clamp(std::lround((first - nextRefreshUs_) / period), 0L, 100L));
			nextRefreshUs_ = first;
		}
		const bool must = nextRefreshUs_ - rules.handOverUs <= static_cast<double>(untilUs);
		const bool ahead = !fgNoQueue_ && nextRefreshUs_ - least < std::min(kAheadUs, (queueLength_ - 1) * period) && timeline_.Settled(nextRefreshUs_);
		if((!must && !ahead) || !ShowRefresh(nextRefreshUs_))
			break;
		nextRefreshUs_ += period;
	}
	if(NowUs() - fgReportUs_ > 60000000)
		ReportRefreshes();
}

/// When this thread has to give the next refresh its picture (0: nothing to give).
int64_t Renderer::NextServeUs() const
{
	if(!fgLive_ || !fgShown_ || !windowPass_.usable || nextRefreshUs_ <= 0.0 || occluded_ || deviceLost_)
		return 0;
	return std::max(static_cast<int64_t>(nextRefreshUs_ - timeline_.GetRules().handOverUs), fgFullUntilUs_);
}

/// The picture of the refresh that begins at refreshUs, made and handed over. false: that
/// refresh is still to be served.
bool Renderer::ShowRefresh(double refreshUs)
{
	using Kind = MotionTimeline::Kind;
	// Everything the display can be given ahead still waits (it stopped taking pictures: a
	// screen asleep, a change of mode): one more would hold this thread until it takes them.
	if(!TakeRoom(0))
	{
		const int64_t now = NowUs();
		if(fgFullSinceUs_ == 0)
			fgFullSinceUs_ = now;
		if(now - fgFullSinceUs_ < kNoRoomUs)
		{
			fgFullUntilUs_ = now + 1000;
			return false;
		}
		// (nothing waits any more: whatever was expected never came. Otherwise the count stands,
		// what waits gives its signals back when the display takes it; unless it says nothing.)
		if(NothingWaits() || ++fgNoRoom_ >= 3)
		{
			extraSignals_ = 0;
			fgNoRoom_ = 0;
		}
	}
	else
		fgNoRoom_ = 0;
	fgFullSinceUs_ = 0;
	const MotionTimeline::Show show = timeline_.At(refreshUs);
	bool again = show.kind == Kind::Nothing || show.kind == Kind::Repeat;
	if(again && buffersNew_)
	{
		// (nothing on screen to repeat: the newest picture)
		std::lock_guard d3d(device_->Lock());
		again = !DrawToWindow(*fgShown_);
		if(again)
			return true;
	}
	else if(!again)
	{
		// (NVIDIA's network holds this thread while it works, and cannot begin before the pair is
		// ready: noted now, or it would seem ready only once that picture is made)
		if(show.kind == Kind::Between && vfgInUse_ && fgReadyValue_ != 0 && readyEvent_)
		{
			if(doneFence_->GetCompletedValue() < fgReadyValue_)
				WaitForSingleObject(readyEvent_, 40);
			PictureReady();
		}
		std::lock_guard d3d(device_->Lock());
		bool drawn = false;
		if(show.kind == Kind::Own)
			drawn = DrawToWindow(*fgShown_);
		else if(show.kind == Kind::Before)
			drawn = fgHavePrevious_ && DrawToWindow(fgPrevious_);
		else
		{
			// (NVIDIA's network first: Direct3D's timers see nothing of what it does)
			const float phase = static_cast<float>(show.phase);
			const bool network = show.kind == Kind::Between && AskNetwork(phase);
			// (one in a few is timed: they all cost the same. All of them as long as nothing is known:
			// it was begun on a guess.)
			GpuTimer &pictureTimer = PictureTimer();
			const bool timed = pictureTimer.ms <= 0.0 || (fgTimed_++ & 7) == 0;
			if(timed)
				BeginGpu(pictureTimer);
			if(PassTimer *timer = PassTimer::Get(device_->Device(), device_->Context()))
				timer->Begin();
			drawn = MakePicture(phase, network) && DrawToWindow(fgPicture_);
			if(PassTimer *timer = PassTimer::Get(device_->Device(), device_->Context()))
				timer->End();
			if(timed)
				EndGpu(pictureTimer);
		}
		// (the card starts on it now, whatever is still to be waited for)
		device_->Context()->Flush();
		again = !drawn; // (what could not be made: the picture on screen stays)
	}
	if(!again)
	{
		const bool before = show.kind == Kind::Before, own = show.kind == Kind::Own;
		TracePresentation(own ? fgNewest_ : fgBefore_, before ? fgBefore_ : fgNewest_, own || before ? 1.0 : show.phase, before ? fgBeforeCameUs_ : fgNewestCameUs_, refreshUs);
	}
	if(!Present(false, again))
		return true;
	UINT number = 0;
	if(SUCCEEDED(swapChain_->GetLastPresentCount(&number)))
	{
		Queued &entry = queuedPictures_[number % std::size(queuedPictures_)];
		entry.number = number;
		entry.refreshUs = refreshClock_.Valid() ? refreshUs : 0.0;
		entry.cameUs = !again && show.kind == Kind::Own ? fgNewestCameUs_ : 0;
	}
	if(!again)
	{
		shownPictures_++;
		shownWindowPictures_++;
	}
	return true;
}

void Renderer::TurnPicture(std::unique_lock<std::recursive_mutex> &d3d)
{
	// The refreshes that fall while the card works on the new picture are served now, from the
	// two pictures it still has at hand.
	d3d.unlock();
	PictureReady();
	ServeRefreshes(NowUs() + static_cast<int64_t>(fgBusyUs_));
	d3d.lock();
	fgBegunUs_ = NowUs();
	if(frameGen_.Ready())
		frameGen_.End();
	fgHavePrevious_ = false;
	if(fgShown_ && fgShown_->texture && EnsureTarget(fgPrevious_, fgShown_->width, fgShown_->height, false, fgShown_->format))
	{
		device_->Context()->CopyResource(fgPrevious_.texture.get(), fgShown_->texture.get());
		fgHavePrevious_ = true;
		fgPreviousHdr_ = fgShownHdr_;
	}
	fgShown_ = nullptr;
}

void Renderer::PictureBegun(Target &shown, bool hdr, int64_t index, int64_t arrivedUs, bool follows)
{
	fgBefore_ = follows ? fgNewest_ : index;
	fgBeforeCameUs_ = follows ? fgNewestCameUs_ : arrivedUs;
	fgNewest_ = index;
	fgNewestCameUs_ = arrivedUs;
	fgShown_ = &shown;
	fgShownHdr_ = hdr;
	timeline_.Newest(index, follows);
	// (the card says itself when it has done with it all: see PictureReady)
	fgReadyAtUs_ = 0;
	fgReadyValue_ = 0;
	if(EnsureDoneFence() && readyEvent_)
	{
		ResetEvent(readyEvent_);
		fgReadyValue_ = ++doneValue_;
		context4_->Signal(doneFence_.get(), fgReadyValue_);
		if(FAILED(doneFence_->SetEventOnCompletion(fgReadyValue_, readyEvent_)))
			SetEvent(readyEvent_);
	}
	device_->Context()->Flush();
}

/// The graphics card has done with the newest picture and all it takes to go on from it.
void Renderer::PictureReady()
{
	if(fgReadyValue_ == 0 || !doneFence_ || doneFence_->GetCompletedValue() < fgReadyValue_)
		return;
	fgReadyValue_ = 0;
	fgReadyAtUs_ = NowUs();
	timeline_.Ready(fgNewest_, static_cast<double>(fgReadyAtUs_));
	// (how long the card is busy with one: what has to be covered before it begins)
	const double took = static_cast<double>(fgReadyAtUs_ - fgBegunUs_);
	if(fgSettling_ > 0)
		fgSettling_--;
	else
		fgBusyUs_ = std::clamp(fgBusyUs_ + (took - fgBusyUs_) * (took > fgBusyUs_ ? 0.3 : 0.03), 500.0, 30000.0);
	if(TraceOn())
	{
		const double place = timeline_.Line().Place(static_cast<double>(fgNewest_));
		LogInfo("render", "Timeline: picture {} came {:.2f} ms after its place, begun {:.2f}, ready {:.2f}; motion {:.2f} ms behind, {:.2f} wanted; interval {:.1f} us, handed over {:.2f} ms ahead, next refresh in {:.2f} ms",
				fgNewest_, (static_cast<double>(fgNewestCameUs_) - place) / 1000.0, (static_cast<double>(fgBegunUs_) - place) / 1000.0,
				(static_cast<double>(fgReadyAtUs_) - place) / 1000.0, timeline_.DelayUs() / 1000.0, timeline_.WantedDelayUs() / 1000.0, timeline_.Line().IntervalUs(),
				timeline_.GetRules().handOverUs / 1000.0, (nextRefreshUs_ - static_cast<double>(fgReadyAtUs_)) / 1000.0);
	}
}

/// Whether the graphics card can keep that pace: when it cannot, it is given less to do.
void Renderer::JudgePace(const RenderConfig &config, double streamUs)
{
	const int step = RefreshStep(config, streamUs);
	const double period = fgPeriodUs_ > 0.0 ? fgPeriodUs_ : 1.0e6 / (config.displayHz > 0 ? config.displayHz : 60);
	const double gapUs = streamUs * timeline_.GapInUse();
	const double pictures = std::max(0.0, gapUs / (period * step) - 1.0);
	// The card's own account of its work for one picture of the game: nearly all the time there
	// is for it, and it cannot keep up, whatever this thread sees of it.
	// (NVIDIA's networks: what there is no time for was left out before that, see NetworkPlan)
	const double cardUs = 1000.0 * (vfgInUse_ ? NetworkPlan::CostMs(NetworkCosts(), pictures, vfgDetail_, vfgSide_ != Side::Whole, MotionAnyway(config))
			: upscaleGpuMs_ + fgMotionTimer_.ms + pictures * MadePictureMs());
	const bool late = cardUs > gapUs * 0.92 || fgMissed_ > fgMissedBefore_;
	fgMissedBefore_ = fgMissed_;
	// (something was just begun to see what it takes: if that is too much, it is what goes)
	if((finishing_ && fgOwnMotion_ && fgFinishedTimer_.ms <= 0.0) || (vfgInUse_ && vfgSide_ != Side::Whole && vfgFinestMs_ <= 0.0))
		return;
	fgLateCycles_ = late ? fgLateCycles_ + 1 : std::max(0, fgLateCycles_ - 2);
	if(fgLateCycles_ <= kLateCycles || !config.frameGenAdapt)
		return;
	fgLateCycles_ = 0;
	if(!motion_.Light() && fgOwnMotion_)
	{
		// First a motion field half as fine: less than half the work for about the same pictures.
		std::lock_guard d3d(device_->Lock());
		motion_.SetLight(true);
		frameGen_.Reset();
		PauseRefreshes();
		LogInfo("render", "Frame generation does not fit in the time this graphics card has: a coarser motion field from now on");
		return;
	}
	fgSlowNotice_ = true;
	// (nothing left between two pictures of the stream: there is nothing to generate)
	if(period * (step + 1) > gapUs * 0.8)
	{
		fgGivenUp_ = true;
		LogWarn("render", "Frame generation does not fit in the time this graphics card has: given up for this stream");
		return;
	}
	fgStepMore_++;
	LogWarn("render", "Frame generation does not fit in the time this graphics card has: a new picture every {} refreshes from now on", step + 1);
}

/// For the log, once a minute and at the end: how the refreshes were served.
void Renderer::ReportRefreshes()
{
	fgReportUs_ = NowUs();
	const MotionTimeline::Figures now = timeline_.GetFigures();
	const MotionTimeline::Figures &before = fgReported_;
	if(now.refreshes > before.refreshes)
	{
		const uint64_t refreshes = now.refreshes - before.refreshes;
		const double percent = 100.0 / static_cast<double>(refreshes);
		LogInfo("render",
				"Refreshes: {} served; the console's own pictures {:.1f} %, made between two {:.1f} %, carried on past the last one {:.1f} % ({:.1f} % because the next was late), "
				"nothing new to show {:.2f} %, {} missed, {} jump(s) of the motion; the motion {:.1f} ms behind the stream (its pictures {} apart), the card busy {:.1f} ms with one; "
				"pictures handed over {:.2f} ms before their refresh, {}",
				refreshes, static_cast<double>(now.own - before.own) * percent, static_cast<double>(now.between - before.between) * percent,
				static_cast<double>(now.beyond - before.beyond) * percent, static_cast<double>(now.bridged - before.bridged) * percent,
				static_cast<double>(now.frozen - before.frozen) * percent, fgMissed_ - fgReportedMissed_, now.jumps - before.jumps, timeline_.DelayUs() / 1000.0,
				timeline_.GapInUse(), fgBusyUs_ / 1000.0, timeline_.GetRules().handOverUs / 1000.0, fgComposed_ ? "the desktop composed" : "straight to the display");
		if(vfgInUse_)
		{
			LogInfo("render", "Refreshes: NVIDIA's network takes {:.1f} ms for a picture, Distalink {:.1f} for its fine detail{} and {:.1f} for the motion of one of the game; "
					"the finest network made the picture half-way for {:.0f} % of them{}",
					vfg_.PictureMs(), fgFinishedTimer_.ms, vfgDetail_ ? "" : " (no time for it now)", vfgMotionMs_, vfgPairs_ > 0 ? 100.0 * static_cast<double>(vfgPairsHalfWay_) / static_cast<double>(vfgPairs_) : 0.0,
					vfgFinestMs_ > 0.0 ? std::format(", in {:.1f} ms", vfgFinestMs_) : std::string());
			vfgPairs_ = vfgPairsHalfWay_ = 0;
		}
		else
			LogInfo("render", "Refreshes: a picture made in between takes {:.1f} ms{}, the motion {:.1f} ms per picture of the stream", fgPictureMs_, finishing_ ? "" : " (made at once)", fgMotionTimer_.ms);
	}
	fgReported_ = now;
	fgReportedMissed_ = fgMissed_;
}

/// Is this picture of the stream a new one of the game's, or a copy of the one before (a game
/// slower than the stream)? The graphics card compares the two, and is waited for: the decoder
/// has to be done with the picture before anything can be made of it anyway. The device is let
/// go meanwhile. (New as well when there is no telling.)
Renderer::Brings Renderer::JudgePicture(AVFrame *frame, int width, int height, bool tenBit, int64_t index, std::unique_lock<std::recursive_mutex> &d3d)
{
	cadenceOn_ = true;
	const int skipped = cadenceHavePrevious_ && cadenceLast_ >= 0 && index > cadenceLast_ ? static_cast<int>(std::min<int64_t>(index - cadenceLast_ - 1, 1000)) : 0;
	cadenceLast_ = index;
	cadencePictures_++;
	cadenceSkipped_ += skipped;
	double change = 0.0;
	bool known = IssueMeasure(frame, width, height, tenBit) && EnsureDoneFence();
	if(known)
	{
		const int64_t asked = NowUs();
		ResetEvent(doneEvent_);
		context4_->Signal(doneFence_.get(), ++doneValue_);
		if(FAILED(doneFence_->SetEventOnCompletion(doneValue_, doneEvent_)))
			SetEvent(doneEvent_);
		device_->Context()->Flush();
		d3d.unlock();
		known = WaitDone();
		d3d.lock();
		const double took = static_cast<double>(NowUs() - asked);
		fgJudgeUs_ = std::clamp(fgJudgeUs_ + (took - fgJudgeUs_) * (took > fgJudgeUs_ ? 0.3 : 0.03), 200.0, 12000.0);
		known = known && ReadMeasure(change);
	}
	const bool wasLocked = cadence_.Locked();
	if(!known)
		cadenceMissed_++;
	const CadenceDetector::Kind kind = known ? cadence_.Feed(change, skipped) : cadence_.Missed(skipped);
	const bool locked = cadence_.Locked();
	const int64_t now = NowUs();
	if(locked)
		cadenceLockedPictures_++;
	if(locked != wasLocked)
	{
		if(locked)
			cadenceLocks_++;
		// (a stream that keeps changing its mind is told once every few seconds)
		if(now - cadenceLogUs_ > 3000000)
		{
			cadenceLogUs_ = now;
			if(locked)
			{
				LogInfo("render", "Frame generation follows the game: one new picture in {} (new pictures differ by {:.3f}, repeated ones by {:.4f})", cadence_.Ratio(),
						cadence_.NewLevel(), cadence_.RepeatLevel());
			}
			else
				LogInfo("render", "Frame generation follows the stream again: {}", cadence_.LostBecause());
		}
	}
	if(cadenceReportUs_ == 0)
		cadenceReportUs_ = now;
	else if(now - cadenceReportUs_ > 60000000)
		ReportCadence();
	if(TraceOn())
	{
		LogInfo("render", "Cadence: picture {} differs by {:.5f}: {} ({}), known {:.2f} ms after it came in", index, change,
				kind == CadenceDetector::Kind::Repeat ? "a copy" : "new", locked ? "cadence known" : "no cadence", static_cast<double>(now - lastTakenUs_) / 1000.0);
	}
	cadenceStill_ = known && change < kTheSame ? cadenceStill_ + 1 : 0;
	if(cadenceStill_ > kFixedAfter && cadenceStill_ % kFixedEvery != 0)
		return Brings::Still;
	// (a game that has stopped without its picture being quite the same: every one is drawn
	// again, once the picture the cadence announced has failed to come for long)
	return known && kind == CadenceDetector::Kind::Repeat && cadence_.RepeatsSinceNew() < kFixedAfter ? Brings::Copy : Brings::New;
}

} // namespace psr
