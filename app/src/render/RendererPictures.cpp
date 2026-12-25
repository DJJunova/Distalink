// The pictures made between two of the stream: by Distalink's own generator (FrameGenerator), or
// by NVIDIA's networks (VideoFrameGen) and that generator together.
//
// A network tells from the two pictures alone what belongs in front of what, as long as nothing
// travels too far from one to the other. So:
//
//  - it is given them at one size, 1920 x 1080, whatever the window's: what moves goes through
//    fewer pixels than in a large one;
//  - with the finest network, that one makes the picture half-way, the hardest to guess, and the
//    next one those between it and the two real ones: half the motion for each;
//  - what a smaller picture loses, Distalink's own generator still has. Its making of the same
//    instant, at the full size, is read from the real pictures. It is taken wherever it is sure of
//    itself, but never with a colour the network does not have right there: a hole in a leg, or a
//    crumb of it next to it, does not pass, and the texts of the game stay as sharp as they are.
//
// What the graphics card has no time for is left out (see NetworkPlan).
#include "render/Renderer.h"

#include "render/D3DDevice.h"
#include "render/RenderTools.h"
#include "util/Log.h"

#include <dxgi1_4.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace psr {

namespace {

/// The size the networks are given the pictures at.
constexpr int kNetworkWidth = 1920;
constexpr int kNetworkHeight = 1080;
/// What the finest network needs on the graphics card, with some room left.
constexpr uint64_t kFinestBytes = 2ull << 30;
/// It is given back once there has been no time for it for that long.
constexpr int64_t kFinestKeptUs = 20000000;
/// No picture half-way for whoever chose to have the motion carried on further than this (see
/// RenderConfig::frameGenCarry): all the others wait for it, and they want no delay.
constexpr double kCarryMost = 0.3;

struct Tuning
{
	/// How sure Distalink's own making has to be of itself to be taken.
	float sureLow = 0.05f;
	float sureHigh = 0.3f;
	/// What a colour of its own may go past those the network has right there by: as it is, and as
	/// a share of what they span.
	float margin = 0.03f;
	float marginShare = 0.3f;
	/// (test only) The fine detail, and the picture half-way: 0 never, 1 always, 2 when there is time.
	float detail = 2.0f;
	float halfWay = 2.0f;
};

/// (test only) DISTALINK_VFG="name=value;name=value".
const Tuning &GetTuning()
{
	static const Tuning tuning = [] {
		Tuning values;
		char text[256];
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
		read("sureLow", values.sureLow);
		read("sureHigh", values.sureHigh);
		read("margin", values.margin);
		read("marginShare", values.marginShare);
		read("detail", values.detail);
		read("halfWay", values.halfWay);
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
	costs.enlarging = upscaleGpuMs_;
	costs.motion = vfgMotionMs_;
	costs.detail = vfgDetailMs_;
	costs.network = vfg_.PictureMs();
	costs.finest = vfgFinestMs_;
	return costs;
}

/// What there is time for until the next picture of the game, and the finest network there when
/// it is to be used.
void Renderer::PlanNetwork(const RenderConfig &config, double gapUs, double pictures)
{
	const Tuning &tuning = GetTuning();
	const bool halfWay = config.vfgMode >= PSR_NV_FRAMEGEN_HIGH && config.frameGenCarry < kCarryMost && tuning.halfWay > 0.5f;
	vfgPlan_.Decide(NetworkCosts(), gapUs / 1000.0, pictures, halfWay, config.frameGenBridge || config.frameGenCarry > 0.0);
	vfgDetail_ = tuning.detail > 1.5f ? vfgPlan_.Detail() : tuning.detail > 0.5f;
	vfgHalfWayPlanned_ = halfWay && (vfgPlan_.HalfWay() || (tuning.halfWay < 1.5f && pictures > 0.5));
	const int64_t now = NowUs();
	if(vfgHalfWayPlanned_)
		vfgFinestWantedUs_ = now;
	if(vfgFinestWantedUs_ == 0 || now - vfgFinestWantedUs_ > kFinestKeptUs || !vfg_.Ready())
	{
		if(vfg_.Ready() && vfgFinest_.Ready())
			LogInfo("render", "NVIDIA's finest network: no time for it here, given back");
		if(vfg_.Ready())
			vfgFinest_.Release();
		return;
	}
	// (one is loaded after the other; the second only where there is room for both)
	VideoFrameGen::Wanted finest = vfg_.InUse();
	finest.mode = PSR_NV_FRAMEGEN_HIGH;
	if(!vfgFinest_.Ready() && !vfgFinest_.Loading())
	{
		if(vfgNoRoom_ || !RoomOnCard(device_->Device(), kFinestBytes))
		{
			if(!vfgNoRoom_)
				LogInfo("render", "NVIDIA's finest network: not enough memory left on this graphics card for it as well");
			vfgNoRoom_ = true;
			return;
		}
	}
	vfgFinest_.Want(device_->Device(), finest);
	if(const double ms = vfgFinest_.PictureMs(); ms > 0.0)
		vfgFinestMs_ = ms;
}

void Renderer::ReleaseNetworks()
{
	vfg_.Release();
	vfgFinest_.Release();
	vfgFollows_ = vfgFinestFollows_ = false;
}

void Renderer::ReleaseNetworkPictures()
{
	vfgBefore_ = vfgCurrent_ = vfgHalfWay_ = vfgMade_ = vfgFine_ = vfgNarrow_ = {};
	vfgFollows_ = vfgFinestFollows_ = false;
	// (what everything takes is measured anew the next time: the card may have been busy with
	// something else)
	vfgPlan_.Reset();
	vfgMotionMs_ = vfgDetailMs_ = vfgFinestMs_ = 0.0;
}

/// A picture brought to the size the networks are given.
bool Renderer::ShrinkPicture(const Target &picture, Target &reduced)
{
	if(picture.width == reduced.width && picture.height == reduced.height && picture.format == reduced.format)
	{
		device_->Context()->CopyResource(reduced.texture.get(), picture.texture.get());
		return true;
	}
	if(!EnsureTarget(vfgNarrow_, reduced.width, picture.height, false, picture.format))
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
	along(picture, vfgNarrow_, 1.0f, 0.0f);
	along(vfgNarrow_, reduced, 0.0f, 1.0f);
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
	wanted.width = kNetworkWidth;
	wanted.height = kNetworkHeight;
	wanted.tenBit = shown.format == kWideFormat;
	wanted.mode = std::min<int>(config.vfgMode, PSR_NV_FRAMEGEN_MEDIUM);
	const VideoFrameGen::State state = vfg_.Want(device_->Device(), wanted);
	if(state == VideoFrameGen::State::Failed && !vfgFailed_)
		vfgFailedNotice_ = true;
	if(state == VideoFrameGen::State::Failed || state == VideoFrameGen::State::Ready)
		vfgFailed_ = state == VideoFrameGen::State::Failed;
	return state == VideoFrameGen::State::Ready;
}

/// The two pictures the next ones go between. follows: the previous one is what was current the
/// time before. The picture half-way is made at once: those on either side of it are made from it.
bool Renderer::GiveNetworkPair(const Target &shown, bool follows)
{
	const int width = kNetworkWidth, height = kNetworkHeight;
	if(!EnsureTarget(vfgCurrent_, width, height, false, shown.format) || !EnsureTarget(vfgBefore_, width, height, false, shown.format)
			|| !EnsureTarget(vfgMade_, width, height, false, shown.format) || !EnsureTarget(vfgHalfWay_, width, height, false, shown.format)
			|| !EnsureTarget(vfgFine_, shown.width, shown.height, false, shown.format))
		return false;
	if(follows)
		std::swap(vfgCurrent_, vfgBefore_);
	else if(!ShrinkPicture(fgPrevious_, vfgBefore_))
		return false;
	if(!ShrinkPicture(shown, vfgCurrent_))
		return false;
	vfgPairs_++;
	vfgSide_ = Side::Whole;
	// (the network keeps the current picture of the last pair it was given: of any use only when
	// that was the pair right before this one)
	const bool kept = follows && vfgKeeps_;
	vfgKeeps_ = false;
	if(vfgHalfWayPlanned_ && vfgFinest_.Ready())
	{
		if(vfgFinest_.Pair(vfgBefore_.texture.get(), vfgCurrent_.texture.get(), follows && vfgFinestFollows_) && vfgFinest_.Picture(0.5f, vfgHalfWay_.texture.get()))
		{
			vfgFinestFollows_ = true;
			vfgSide_ = Side::None;
			vfgPairsHalfWay_++;
			return true;
		}
		LogWarn("render", "NVIDIA's finest network does not run any more: the next one makes all the pictures");
	}
	vfgFinestFollows_ = false;
	vfgKeeps_ = vfg_.Pair(vfgBefore_.texture.get(), vfgCurrent_.texture.get(), kept);
	return vfgKeeps_;
}

/// Has the network make the picture at that instant (between 0, the previous one, and 1, the
/// current one). It holds this thread meanwhile. false: Distalink's own generator is to do it.
bool Renderer::AskNetwork(float phase)
{
	if(!vfgInUse_ || phase <= 0.0f || phase >= 1.0f)
		return false;
	vfgSource_ = &vfgMade_;
	if(vfgSide_ == Side::Whole)
		return vfg_.Picture(phase, vfgMade_.texture.get());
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
		ID3D11Texture2D *first = side == Side::Before ? vfgBefore_.texture.get() : vfgHalfWay_.texture.get();
		ID3D11Texture2D *second = side == Side::Before ? vfgHalfWay_.texture.get() : vfgCurrent_.texture.get();
		vfgKeeps_ = false;
		if(!vfg_.Pair(first, second, kept))
			return false;
		vfgSide_ = side;
		vfgKeeps_ = side == Side::After;
	}
	return vfg_.Picture(side == Side::Before ? phase * 2.0f : phase * 2.0f - 1.0f, vfgMade_.texture.get());
}

/// The picture at that instant into fgPicture_, from what the network just made (network) or
/// without it; past 1, the motion carried on. false: it could not be made.
bool Renderer::MakePicture(float phase, bool network)
{
	if(!network)
		return fgOwnMotion_ && frameGen_.Generate(std::min(phase, FrameGenerator::kFurthest), fgPicture_.view.get());
	const Tuning &tuning = GetTuning();
	ShaderParams params{};
	params.srcSize[0] = static_cast<float>(kNetworkWidth);
	params.srcSize[1] = static_cast<float>(kNetworkHeight);
	params.srcSize[2] = 1.0f / params.srcSize[0];
	params.srcSize[3] = 1.0f / params.srcSize[1];
	if(!vfgDetail_ || !fgOwnMotion_ || !frameGen_.Generate(phase, vfgFine_.view.get()))
	{
		// (no time for the fine detail, or no motion of Distalink's own for this pair)
		params.dir[2] = 1.0f; // no colour past those around
		RunPass(psBicubic_.get(), vfgSource_->resource.get(), nullptr, fgPicture_.view.get(), fgPicture_.width, fgPicture_.height, params);
		return true;
	}
	params.extra[0] = tuning.sureLow;
	params.extra[1] = tuning.sureHigh;
	params.extra[2] = tuning.margin;
	params.extra[3] = tuning.marginShare;
	RunPass(psJoin_.get(), vfgFine_.resource.get(), vfgSource_->resource.get(), fgPicture_.view.get(), fgPicture_.width, fgPicture_.height, params);
	return true;
}

/// What one of the pictures made in between takes.
double Renderer::MadePictureMs() const
{
	if(!vfgInUse_)
		return fgPictureTimer_.ms;
	// (the one half-way is made ahead of all the others)
	const bool alone = vfgSide_ != Side::Whole && vfgPictures_ < 1.5;
	return fgPictureTimer_.ms + (alone ? 0.0 : vfg_.PictureMs());
}

} // namespace psr
