// The pictures made between two of the stream: by Distalink's own generator (FrameGenerator), or
// by NVIDIA's networks (VideoFrameGen) with what goes around them (PictureGuide).
//
// A network tells from the two pictures alone what belongs in front of what, as long as nothing
// travels too far from one to the other. So:
//
//  - it is given them at one size, 1920 x 1080, whatever the window's: what moves goes through
//    fewer pixels than in a large one. A stream of that size is given as it came;
//  - it is given them without the texts and the bars the game lays over its scene, which stay where
//    they are while everything behind them moves;
//  - with the finest network, that one makes the picture half-way, the hardest to guess, and the
//    next one those between it and the two real ones: half the motion for each;
//  - what it made says what is where, and the picture shown is read from the two real ones, at
//    their full size, wherever they are found to have the same thing. The places to look at come
//    from the motion Distalink's own generator has for that instant.
//
// Distalink's own pictures go the same way: made at that size, without the texts and the bars, then
// finished. What the graphics card has no time for is left out (see NetworkPlan, OwnPlan).
#include "render/Renderer.h"

#include "render/D3DDevice.h"
#include "render/RenderTools.h"
#include "util/Log.h"

#include <dxgi1_4.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>

namespace psr {

namespace {

/// The size the pictures are made at before they are finished: the one the networks are given them at.
constexpr int kPairWidth = 1920;
constexpr int kPairHeight = 1080;
/// What the finest network needs on the graphics card, with some room left.
constexpr uint64_t kFinestBytes = 2ull << 30;
/// It is given back once there has been no time for it for that long; much later where there is
/// memory to spare (loading it holds the card up for a moment, and a few refreshes go without their
/// picture: a game at 30 whose menus are at 60 would have it loaded again after each of them); soon
/// when it is not chosen any more.
constexpr int64_t kFinestKeptUs = 20000000;
constexpr int64_t kFinestKeptLongUs = 600000000;
constexpr int64_t kFinestLeftUs = 3000000;
constexpr uint64_t kToSpareBytes = 3ull << 30;
/// No picture half-way for whoever chose to have the motion carried on further than this (see
/// RenderConfig::frameGenCarry): all the others wait for it, and they want no delay.
constexpr double kCarryMost = 0.3;

/// (test only) DISTALINK_VFG="name=value;name=value".
struct Tuning
{
	/// What goes around the networks, and the picture half-way: 0 never, 1 always, 2 when there is time.
	float detail = 2.0f;
	float halfWay = 2.0f;
	/// Distalink's own pictures made small and finished: 0 never, 1 always, 2 when there is time.
	float own = 2.0f;
	/// What there is time for is decided as for a card so many times slower.
	float slower = 1.0f;
	PictureGuide::Tuning guide;
};

const Tuning &GetTuning()
{
	static const Tuning tuning = [] {
		Tuning values;
		char text[512];
		size_t length = 0;
		if(getenv_s(&length, text, sizeof(text), "DISTALINK_VFG") != 0 || length == 0)
			return values;
		const std::string all = std::string(";") + text;
		const auto read = [&all](const char *name, float &value) {
			const std::string key = std::string(";") + name + "=";
			if(const size_t at = all.find(key); at != std::string::npos)
			{
				value = static_cast<float>(std::atof(all.c_str() + at + key.size()));
				LogInfo("render", "NVIDIA's network tuned: {} = {}", name, value);
			}
		};
		read("detail", values.detail);
		read("halfWay", values.halfWay);
		read("own", values.own);
		read("slower", values.slower);
		read("screen", values.guide.screen);
		read("alike", values.guide.alike);
		read("alikeHigh", values.guide.alikeHigh);
		read("least", values.guide.least);
		read("memoryMs", values.guide.memoryMs);
		read("share", values.guide.share);
		read("shareHigh", values.guide.shareHigh);
		read("goes", values.guide.goes);
		read("goesHigh", values.guide.goesHigh);
		read("about", values.guide.about);
		read("aboutHigh", values.guide.aboutHigh);
		read("moving", values.guide.moving);
		read("movingHigh", values.guide.movingHigh);
		read("back", values.guide.back);
		read("backHigh", values.guide.backHigh);
		read("spread", values.guide.spread);
		read("behind", values.guide.behind);
		read("trust", values.guide.trust);
		read("trustHigh", values.guide.trustHigh);
		read("noise", values.guide.noise);
		read("refine", values.guide.refine);
		read("margin", values.guide.margin);
		read("marginShare", values.guide.marginShare);
		read("share1", values.guide.share1);
		read("share2", values.guide.share2);
		read("calm1", values.guide.calm1);
		read("calm2", values.guide.calm2);
		read("view", values.guide.view);
		return values;
	}();
	return tuning;
}

/// Room for that much more on the graphics card, as Windows counts it for this program.
bool RoomOnCard(ID3D11Device *device, uint64_t bytes)
{
	wil::com_ptr<IDXGIDevice> dxgi;
	wil::com_ptr<IDXGIAdapter> adapter;
	if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)))
		return true;
	DXGI_QUERY_VIDEO_MEMORY_INFO info{};
	auto adapter3 = adapter.try_query<IDXGIAdapter3>();
	if(!adapter3 || FAILED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
		return true;
	return info.CurrentUsage + bytes < info.Budget;
}

} // namespace

/// What each thing takes the graphics card, as last measured.
NetworkPlan::Costs Renderer::NetworkCosts() const
{
	NetworkPlan::Costs costs;
	const double slower = GetTuning().slower;
	// (DLSS, FSR and XeSS have the motion estimated: it is counted once, with the motion)
	costs.enlarging = std::max(0.0, upscaleGpuMs_ - sharedMotionMs_) * slower;
	costs.motion = vfgMotionMs_ * slower;
	costs.detail = fgFinishedTimer_.ms * slower;
	costs.network = vfg_.PictureMs() * slower;
	costs.finest = vfgFinestMs_ * slower;
	return costs;
}

/// What there is time for until the next picture of the game, and the finest network there when
/// it is to be used.
void Renderer::PlanNetwork(const RenderConfig &config, const PairTimes &times)
{
	const Tuning &tuning = GetTuning();
	const bool chosen = config.vfgMode >= PSR_NV_FRAMEGEN_HIGH && config.frameGenCarry < kCarryMost && tuning.halfWay > 0.5f;
	const bool motionAnyway = MotionAnyway(config);
	const int64_t now = NowUs();
	const double nearMs = times.nearUs / 1000.0, between = times.Between(times.nearUs);
	const NetworkPlan::Costs costs = NetworkCosts();
	// (given back for want of time, it is not asked for again before a while: loading it holds the
	// card up. And not in an uneven game: used for one pair in two, it has the pictures ready now
	// early, now late, and refreshes go without theirs: four a second, measured at 45.)
	const bool possible = chosen && times.even && !vfgNoRoom_ && (vfgFinest_.Ready() || vfgFinest_.Loading() || vfgFinestRest_.Allowed(now, nearMs));
	// (decided on the pace of the game: one picture missed, or one sooner than the others, says
	// nothing of the next ones)
	const bool hadDetail = vfgPlan_.Detail(), hadHalfWay = vfgPlan_.HalfWay();
	vfgPlan_.Decide(costs, nearMs, between, possible, motionAnyway, now);
	if(vfgPlan_.DetailBegun())
	{
		fgFinishedTimer_.Forget();
		if(!motionAnyway)
		{
			fgMotionTimer_.Forget();
			vfgMotionMs_ = 0.0;
		}
	}
	if(vfgPlan_.Detail() != hadDetail || vfgPlan_.HalfWay() != hadHalfWay)
	{
		LogInfo("render", "NVIDIA's networks: {} and {} ({:.1f} ms there are, {:.1f} of them for the enlarging, {:.1f} the motion, {:.1f} x {:.1f} the network, {:.1f} the finest one, {:.1f} finishing a picture)",
				vfgPlan_.HalfWay() ? "the finest one for the picture half-way" : "one for them all", vfgPlan_.Detail() ? "every picture finished" : "none finished", nearMs, costs.enlarging, costs.motion,
				between, costs.network, costs.finest, costs.detail);
	}
	const auto fits = [&](bool detail, bool halfWay) {
		return !PairTimes::Shorter(times.gapUs, times.nearUs) || NetworkPlan::Fits(costs, times.gapUs / 1000.0, times.Between(times.gapUs), detail, halfWay, motionAnyway);
	};
	vfgDetail_ = tuning.detail > 1.5f ? vfgPlan_.Detail() && fits(true, false) : tuning.detail > 0.5f;
	const bool wanted = possible && (vfgPlan_.HalfWay() || (tuning.halfWay < 1.5f && between > 0.5));
	vfgFinestReady_ = false;
	if(vfgPlan_.HalfWayBegun())
	{
		vfgFinest_.ForgetTime();
		vfgFinestMs_ = 0.0;
	}
	vfgHalfWayPlanned_ = wanted && (vfgDetail_ || tuning.halfWay < 1.5f) && times.Between(times.gapUs) > 0.5 && fits(vfgDetail_, true);
	if(wanted)
		vfgFinestWantedUs_ = now;
	const int64_t unused = now - vfgFinestWantedUs_;
	const int64_t kept = !chosen ? kFinestLeftUs : RoomOnCard(device_->Device(), kToSpareBytes) ? kFinestKeptLongUs : kFinestKeptUs;
	if(vfgFinestWantedUs_ == 0 || !vfg_.Ready() || unused > kept)
	{
		// (given back for an uneven game, or because it is not chosen any more, it needs no rest)
		if(vfg_.Ready() && vfgFinest_.Ready() && chosen && times.even)
		{
			vfgFinestRest_.GivenBack(now, nearMs);
			LogInfo("render", "NVIDIA's finest network: no time for it here ({:.1f} ms a picture, {:.1f} from one of the game to the next), given back for {} s", vfgFinestMs_, nearMs,
					vfgFinestRest_.RestUs() / 1000000);
		}
		if(vfg_.Ready())
			vfgFinest_.Release();
		return;
	}
	// (one is loaded after the other; the second only where there is room for both)
	VideoFrameGen::Wanted finest = vfg_.InUse();
	finest.mode = PSR_NV_FRAMEGEN_HIGH;
	if(!vfgFinest_.Ready() && !vfgFinest_.Loading())
	{
		if(!wanted)
			return;
		if(!RoomOnCard(device_->Device(), kFinestBytes))
		{
			LogInfo("render", "NVIDIA's finest network: not enough memory left on this graphics card for it as well");
			vfgNoRoom_ = true;
			return;
		}
	}
	// (the one made for pictures of another precision stays there until this one is loaded: it is not
	// to be given these)
	vfgFinestReady_ = vfgFinest_.Want(device_->Device(), finest) == VideoFrameGen::State::Ready;
	if(const double ms = vfgFinest_.PictureMs(); ms > 0.0)
		vfgFinestMs_ = ms;
}

void Renderer::ReleaseNetworks()
{
	vfg_.Release();
	vfgFinest_.Release();
	vfgFollows_ = vfgFinestFollows_ = vfgFinestReady_ = false;
}

void Renderer::ReleaseNetworkPictures()
{
	pairBefore_ = pairCurrent_ = vfgHalfWay_ = pairMade_ = pairOwn_ = pairNarrow_ = {};
	guide_.Release();
	screenOff_ = finishing_ = ownReady_ = ownFollows_ = false;
	vfgFollows_ = vfgFinestFollows_ = vfgGivenOff_ = false;
	motionGapUs_ = 0.0;
	pairPace_.Reset();
	ForgetPlans();
}

/// What there is time for is judged afresh, and what everything takes measured anew: something else
/// was chosen, or another stream begins (the card may have been busy with something else).
void Renderer::ForgetPlans()
{
	ownPlan_.Reset();
	vfgPlan_.Reset();
	vfgFinestRest_.Reset();
	vfgNoRoom_ = false;
	vfgMotionMs_ = vfgFinestMs_ = 0.0;
	vfgFinest_.ForgetTime();
	fgPictureTimer_.Forget();
	fgFinishedTimer_.Forget();
}

/// A picture brought to the size the networks are given.
bool Renderer::ShrinkPicture(const Target &picture, Target &reduced)
{
	if(picture.width == reduced.width && picture.height == reduced.height && picture.format == reduced.format)
	{
		device_->Context()->CopyResource(reduced.texture.get(), picture.texture.get());
		return true;
	}
	if(!EnsureTarget(pairNarrow_, reduced.width, picture.height, false, picture.format))
		return false;
	const auto along = [this](const Target &from, const Target &to, float x, float y) {
		ShaderParams params{};
		params.srcSize[0] = static_cast<float>(from.width);
		params.srcSize[1] = static_cast<float>(from.height);
		params.dstSize[0] = static_cast<float>(to.width);
		params.dstSize[1] = static_cast<float>(to.height);
		for(int i = 0; i < 2; i++)
		{
			params.srcSize[i + 2] = 1.0f / params.srcSize[i];
			params.dstSize[i + 2] = 1.0f / params.dstSize[i];
		}
		params.dir[0] = x;
		params.dir[1] = y;
		RunPass(psShrink_.get(), from.resource.get(), nullptr, to.view.get(), to.width, to.height, params);
	};
	along(picture, pairNarrow_, 1.0f, 0.0f);
	along(pairNarrow_, reduced, 0.0f, 1.0f);
	return true;
}

/// The network for the pictures of now. false: none, or not yet.
bool Renderer::WantNetwork(const RenderConfig &config, const Target &shown)
{
	if(config.frameGenEngine != "nvidia" || config.vfgFolder.empty() || !config.debugView.empty())
	{
		ReleaseNetworks();
		return false;
	}
	VideoFrameGen::Wanted wanted;
	wanted.folder = config.vfgFolder;
	wanted.width = kPairWidth;
	wanted.height = kPairHeight;
	wanted.tenBit = shown.format == kWideFormat;
	wanted.mode = std::min<int>(config.vfgMode, PSR_NV_FRAMEGEN_MEDIUM);
	const VideoFrameGen::State state = vfg_.Want(device_->Device(), wanted);
	if(state == VideoFrameGen::State::Failed && !vfgFailed_)
		vfgFailedNotice_ = true;
	if(state == VideoFrameGen::State::Failed || state == VideoFrameGen::State::Ready)
		vfgFailed_ = state == VideoFrameGen::State::Failed;
	return state == VideoFrameGen::State::Ready;
}

/// The two pictures the next ones go between, at the size the networks are given them. stream: the
/// current one as it came, when it holds the same colours as the one shown. follows: the previous
/// one is what was current the time before.
bool Renderer::ReadyPair(const Target &shown, const Target *stream, bool follows)
{
	const int width = kPairWidth, height = kPairHeight;
	if(!EnsureTarget(pairCurrent_, width, height, false, shown.format) || !EnsureTarget(pairBefore_, width, height, false, shown.format)
			|| !EnsureTarget(pairMade_, width, height, false, shown.format))
		return false;
	if(follows)
		std::swap(pairCurrent_, pairBefore_);
	else if(!ShrinkPicture(fgPrevious_, pairBefore_))
		return false;
	return ReadyCurrent(shown, stream);
}

/// The current one alone.
bool Renderer::ReadyCurrent(const Target &shown, const Target *stream)
{
	const int width = kPairWidth, height = kPairHeight;
	if(!EnsureTarget(pairCurrent_, width, height, false, shown.format))
		return false;
	// (that size already: as good without being enlarged and brought back, measured)
	const bool asItCame = stream && stream->texture && stream->width == width && stream->height == height && stream->format == shown.format;
	return ShrinkPicture(asItCame ? *stream : shown, pairCurrent_);
}

/// What a game lays over its scene taken off the two, from the last motion known: the one between
/// them, or the one before when it is still to be estimated, without the texts and the bars then.
void Renderer::TakeScreenOff(bool follows, double gapUs)
{
	screenOff_ = false;
	if(!guide_.Init(device_->Device(), device_->Context()))
		return;
	guide_.Tune(GetTuning().guide);
	if(!follows)
		guide_.Reset();
	PictureGuide::Pair pair;
	pair.before = pairBefore_.resource.get();
	pair.current = pairCurrent_.resource.get();
	pair.width = pairCurrent_.width;
	pair.height = pairCurrent_.height;
	pair.format = pairCurrent_.format;
	pair.hdr = fgPreviousHdr_;
	pair.gapMs = gapUs / 1000.0;
	// (the motion between two pictures twice as far apart is twice as long)
	pair.motionTimes = motionThisFrame_ || motionGapUs_ <= 0.0 ? 1.0 : std::clamp(gapUs / motionGapUs_, 0.25, 4.0);
	screenOff_ = guide_.Begin(pair, motion_.LastField());
}

/// Distalink's own pictures are made at that size too when there is time for it, from the two without
/// what the game lays over its scene, and finished as the networks' are. false: at once, at the full
/// size, from the two as they are. pair: false for a first picture, which has none before it.
bool Renderer::ReadyOwnPair(const Target &shown, const Target *stream, bool pair, const PairTimes &times)
{
	screenOff_ = false;
	const bool follows = ownFollows_;
	OwnPlan::Costs costs;
	const double slower = GetTuning().slower;
	costs.enlarging = upscaleGpuMs_ * slower;
	costs.motion = fgMotionTimer_.ms * slower;
	costs.atOnce = fgPictureTimer_.ms * slower;
	costs.finished = fgFinishedTimer_.ms * slower;
	// (decided on the nearer pictures of an uneven game, so that all of them go the same way)
	const bool had = ownPlan_.Finished();
	ownPlan_.Decide(costs, times.nearUs / 1000.0, times.Between(times.nearUs), NowUs());
	if(ownPlan_.FinishedBegun())
		fgFinishedTimer_.Forget();
	if(ownPlan_.Finished() != had)
	{
		LogInfo("render", "Pictures in between: {} ({:.1f} ms there are, {:.1f} of them for the enlarging, {:.1f} the motion, {:.1f} pictures at {:.1f} each made at once, {:.1f} finished)",
				had ? "made at once from now on" : "made small, then finished", times.nearUs / 1000.0, costs.enlarging, costs.motion, times.Between(times.nearUs), costs.atOnce, costs.finished);
	}
	const float wanted = GetTuning().own;
	// (both are made ready at that size as long as that is the rule, even where there is no time to
	// finish the pictures between these two: the motion is estimated from them all along)
	ownReady_ = (wanted > 1.5f ? ownPlan_.Finished() : wanted > 0.5f) && guide_.Init(device_->Device(), device_->Context()) && (pair ? ReadyPair(shown, stream, follows) : ReadyCurrent(shown, stream));
	if(!pair)
		guide_.Reset(); // (after a pause, another kind of picture: what was fixed on the screen is not known any more)
	if(!pair || !ownReady_ || (wanted > 1.5f && PairTimes::Shorter(times.gapUs, times.nearUs) && !OwnPlan::Fits(costs, times.gapUs / 1000.0, times.Between(times.gapUs), true)))
		return false;
	TakeScreenOff(follows, times.gapUs);
	return guide_.Usable();
}

/// Waits until the graphics card has done with all it was asked so far. The device is let go
/// meanwhile.
void Renderer::WaitForCard(std::unique_lock<std::recursive_mutex> &d3d)
{
	if(!EnsureDoneFence())
		return;
	ResetEvent(doneEvent_);
	context4_->Signal(doneFence_.get(), ++doneValue_);
	if(FAILED(doneFence_->SetEventOnCompletion(doneValue_, doneEvent_)))
		SetEvent(doneEvent_);
	device_->Context()->Flush();
	d3d.unlock();
	WaitDone();
	d3d.lock();
}

/// Hands that pair to the networks. The picture half-way is made at once: those on either side of
/// it are made from it.
bool Renderer::GiveNetworkPair(bool follows, std::unique_lock<std::recursive_mutex> &d3d)
{
	ID3D11Texture2D *before = PairBefore(), *current = PairCurrent();
	// (what is taken off is not the same from one pair to the next, and they may still have the current
	// picture of the last one without it: both pictures are then new to them)
	const bool wasOff = std::exchange(vfgGivenOff_, screenOff_);
	if(screenOff_ || wasOff)
		follows = false;
	vfgPairs_++;
	vfgSide_ = Side::Whole;
	// (the network keeps the current picture of the last pair it was given: of any use only when
	// that was the pair right before this one)
	const bool kept = follows && vfgKeeps_;
	vfgKeeps_ = false;
	if(vfgHalfWayPlanned_ && vfgFinestReady_ && EnsureTarget(vfgHalfWay_, pairCurrent_.width, pairCurrent_.height, false, pairCurrent_.format))
	{
		// (what Direct3D still has to do of this picture comes first. It would be taken for the
		// network's own time, and there would never be enough of it: with RTX Video in front, the
		// finest network was hardly ever used before 0.8.4.)
		WaitForCard(d3d);
		if(vfgFinest_.Pair(before, current, follows && vfgFinestFollows_) && vfgFinest_.Picture(0.5f, vfgHalfWay_.texture.get()))
		{
			vfgFinestFollows_ = true;
			vfgSide_ = Side::None;
			vfgPairsHalfWay_++;
			return true;
		}
		LogWarn("render", "NVIDIA's finest network does not run any more: the next one makes all the pictures");
	}
	vfgFinestFollows_ = false;
	vfgKeeps_ = vfg_.Pair(before, current, kept);
	return vfgKeeps_;
}

ID3D11Texture2D *Renderer::PairBefore() const
{
	return screenOff_ ? guide_.Before() : pairBefore_.texture.get();
}

ID3D11Texture2D *Renderer::PairCurrent() const
{
	return screenOff_ ? guide_.Current() : pairCurrent_.texture.get();
}

/// Has the network make the picture at that instant (between 0, the previous one, and 1, the
/// current one). It holds this thread meanwhile. false: Distalink's own generator is to do it.
bool Renderer::AskNetwork(float phase)
{
	if(!vfgInUse_ || phase <= 0.0f || phase >= 1.0f)
		return false;
	vfgSource_ = &pairMade_;
	if(vfgSide_ == Side::Whole)
		return vfg_.Picture(phase, pairMade_.texture.get());
	if(std::fabs(phase - 0.5f) < 0.01f)
	{
		vfgSource_ = &vfgHalfWay_;
		return true;
	}
	// Between the previous picture and the one half-way, then between that one and the current.
	const Side side = phase < 0.5f ? Side::Before : Side::After;
	if(vfgSide_ != side)
	{
		const bool kept = vfgSide_ == Side::Before; // (the one half-way ended the pair before)
		ID3D11Texture2D *first = side == Side::Before ? PairBefore() : vfgHalfWay_.texture.get();
		ID3D11Texture2D *second = side == Side::Before ? vfgHalfWay_.texture.get() : PairCurrent();
		vfgKeeps_ = false;
		if(!vfg_.Pair(first, second, kept))
			return false;
		vfgSide_ = side;
		vfgKeeps_ = side == Side::After;
	}
	return vfg_.Picture(side == Side::Before ? phase * 2.0f : phase * 2.0f - 1.0f, pairMade_.texture.get());
}

/// The picture at that instant into fgPicture_, from what the network just made (network) or
/// without it; past 1, the motion carried on. false: it could not be made.
bool Renderer::MakePicture(float phase, bool network)
{
	phase = std::min(phase, FrameGenerator::kFurthest);
	if(!network && !finishing_)
		return fgOwnMotion_ && frameGen_.Generate(phase, fgPicture_.view.get());
	// (at that size, one of Distalink's own costs next to nothing: made as well when a network made
	// the picture, for the places it was at a loss for. How sure of itself it is goes with it, for
	// which the two bits left by a 10-bit picture are not enough.)
	const bool made = finishing_ && fgOwnMotion_ && fgShown_
			&& EnsureTarget(pairOwn_, pairMade_.width, pairMade_.height, false, pairMade_.format == kWideFormat ? DXGI_FORMAT_R16G16B16A16_FLOAT : pairMade_.format)
			&& frameGen_.Generate(phase, pairOwn_.view.get());
	if(!network && !made)
		return false;
	if(finishing_ && fgOwnMotion_ && fgShown_ && guide_.Ready())
	{
		PictureGuide::Making making;
		making.t = phase;
		making.made = !network ? guide_.Calm(pairOwn_.resource.get()) : made ? guide_.Share(vfgSource_->resource.get(), pairOwn_.resource.get()) : vfgSource_->resource.get();
		making.before = pairBefore_.resource.get();
		making.current = pairCurrent_.resource.get();
		making.vectors = made ? frameGen_.LastMotion() : frameGen_.Motion(phase);
		making.fieldWidth = frameGen_.FieldWidth();
		making.fieldHeight = frameGen_.FieldHeight();
		making.scene = frameGen_.Scene();
		making.beforeFull = fgPrevious_.resource.get();
		making.currentFull = fgShown_->resource.get();
		making.outWidth = fgPicture_.width;
		making.outHeight = fgPicture_.height;
		if(guide_.Finish(making, fgPicture_.view.get()))
			return true;
	}
	if(!network)
		return false;
	// (no time for it, or no motion of Distalink's own for this pair: as the network made it)
	ShaderParams params{};
	params.srcSize[0] = static_cast<float>(kPairWidth);
	params.srcSize[1] = static_cast<float>(kPairHeight);
	params.srcSize[2] = 1.0f / params.srcSize[0];
	params.srcSize[3] = 1.0f / params.srcSize[1];
	params.dir[2] = 1.0f; // no colour past those around
	RunPass(psBicubic_.get(), vfgSource_->resource.get(), nullptr, fgPicture_.view.get(), fgPicture_.width, fgPicture_.height, params);
	return true;
}

/// What one of the pictures made in between takes.
double Renderer::MadePictureMs() const
{
	if(!vfgInUse_)
		return fgPictureMs_;
	// (the one half-way is made ahead of all the others)
	const bool alone = vfgSide_ != Side::Whole && vfgPictures_ < 1.5;
	return fgPictureMs_ + (alone ? 0.0 : vfg_.PictureMs());
}

} // namespace psr
