// The still picture behind the interface: the last picture of the game, kept when its stream
// ends, or another the application gives. It is drawn here, under the (transparent) page, for
// what that spares the page: a picture to decode and to hold at the size of the window. Nothing
// is drawn while nothing changes.
#include "render/Renderer.h"

#include "render/D3DDevice.h"
#include "render/RenderTools.h"
#include "shaders/backdrop.h"
#include "util/Log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace psr {

namespace {

/// The soft version of the picture, for the pages that cover it with text.
constexpr int kSoftWidth = 320;
constexpr int kSoftHeight = 180;
/// The largest picture kept of a stream.
constexpr int kKeptWidth = 1920;
constexpr int kKeptHeight = 1080;
/// From the end of a stream to the interface's own look.
constexpr int64_t kLeaveUs = 320000;
/// The console's own menu was called that long ago at most: the picture kept then is the
/// game's, and the last one that menu's.
constexpr int64_t kMenuKeptUs = 90 * 1000000ll;
/// Called again within that time, it is most likely being left, or walked through.
constexpr int64_t kMenuAgainUs = 15 * 1000000ll;
/// How often a picture is kept on the way, for a stream that ends on a black screen.
constexpr int64_t kSpareEveryUs = 20 * 1000000ll;

} // namespace

// ------------------------------------------------------------------- asked for (any thread)

void Renderer::SetBackdrop(std::shared_ptr<const StillPicture> picture, int fadeMs)
{
	{
		std::lock_guard lock(stateMutex_);
		backdropAsked_ = picture && picture->Usable() ? std::move(picture) : nullptr;
		backdropNew_ = true;
		backdropFadeMs_ = std::max(backdropFadeMs_, fadeMs);
		redrawPending_ = true;
	}
	if(wakeEvent_)
		SetEvent(wakeEvent_);
}

void Renderer::SetBackdropLook(const BackdropLook &look, int fadeMs)
{
	{
		std::lock_guard lock(stateMutex_);
		if(lookAsked_ == look)
			return;
		lookAsked_ = look;
		backdropFadeMs_ = std::max(backdropFadeMs_, fadeMs);
		redrawPending_ = true;
	}
	if(wakeEvent_)
		SetEvent(wakeEvent_);
}

void Renderer::SetLastPicture(LastPicture sink)
{
	std::lock_guard lock(stateMutex_);
	lastPictureSink_ = std::move(sink);
}

void Renderer::SetStreamName(std::string name)
{
	std::lock_guard lock(stateMutex_);
	streamNameAsked_ = std::move(name);
}

// ------------------------------------------------------------------------ the render thread

/// What was asked for since the last time becomes what is shown, from what the window shows
/// now. false: nothing was. Called with the Direct3D lock held.
bool Renderer::TakeBackdrop()
{
	std::shared_ptr<const StillPicture> picture;
	BackdropLook look;
	bool fresh;
	int fadeMs;
	{
		std::lock_guard lock(stateMutex_);
		fresh = std::exchange(backdropNew_, false);
		picture = std::exchange(backdropAsked_, nullptr); // (the graphics card has its own copy from here on)
		look = lookAsked_;
		fadeMs = std::exchange(backdropFadeMs_, 0);
	}
	if(!fresh && look == look_)
		return false;
	if(fadeMs > 0 && !occluded_ && !IsIconic(window_))
	{
		// (a change that comes during another begins from where that one is)
		Target now;
		if(EnsureTarget(now, backWidth_, backHeight_))
		{
			DrawStill(now.view.get());
			backdropBefore_ = std::move(now);
			backdropSinceUs_ = NowUs();
			backdropFadeUs_ = fadeMs * 1000ll;
		}
	}
	else
	{
		backdropBefore_ = {};
		backdropFadeUs_ = 0;
	}
	look_ = look;
	if(fresh)
	{
		backdrop_ = {};
		backdropSoft_ = {};
		backdropLight_ = {};
		if(picture && GiveBackdrop(*picture))
			backdropLight_ = LightOf(*picture);
	}
	return true;
}

/// The picture handed to the graphics card.
bool Renderer::GiveBackdrop(const StillPicture &picture)
{
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(picture.width);
	desc.Height = static_cast<UINT>(picture.height);
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = kNarrowFormat;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	const D3D11_SUBRESOURCE_DATA data{ picture.pixels.data(), static_cast<UINT>(picture.width) * 4, 0 };
	Target given;
	if(FAILED(device_->Device()->CreateTexture2D(&desc, &data, &given.texture))
			|| FAILED(device_->Device()->CreateShaderResourceView(given.texture.get(), nullptr, &given.resource)))
	{
		LogWarn("render", "The picture behind the interface could not be handed to the graphics card");
		return false;
	}
	given.width = picture.width;
	given.height = picture.height;
	given.format = desc.Format;
	backdrop_ = std::move(given);
	return true;
}

/// Its soft version, made the first time a page wants it.
bool Renderer::SoftenBackdrop()
{
	if(backdropSoft_.texture)
		return true;
	Target turn;
	if(!backdrop_.resource || !EnsureTarget(backdropSoft_, kSoftWidth, kSoftHeight) || !EnsureTarget(turn, kSoftWidth, kSoftHeight))
		return false;
	ShaderParams params{};
	params.srcSize[0] = static_cast<float>(backdrop_.width);
	params.srcSize[1] = static_cast<float>(backdrop_.height);
	params.dstSize[0] = static_cast<float>(kSoftWidth);
	params.dstSize[1] = static_cast<float>(kSoftHeight);
	params.dstSize[2] = 1.0f / kSoftWidth;
	params.dstSize[3] = 1.0f / kSoftHeight;
	RunPass(psSoft_.get(), backdrop_.resource.get(), nullptr, backdropSoft_.view.get(), kSoftWidth, kSoftHeight, params);
	for(int pass = 0; pass < 2; pass++)
	{
		params.dir[0] = 1.0f / kSoftWidth; // (`axis` of the shader)
		params.dir[1] = 0.0f;
		RunPass(psSoft_.get(), backdropSoft_.resource.get(), nullptr, turn.view.get(), kSoftWidth, kSoftHeight, params);
		params.dir[0] = 0.0f;
		params.dir[1] = 1.0f / kSoftHeight;
		RunPass(psSoft_.get(), turn.resource.get(), nullptr, backdropSoft_.view.get(), kSoftWidth, kSoftHeight, params);
	}
	return true;
}

/// The shades of the page, as the shaders take them.
void Renderer::ShadeParams(ShaderParams &params) const
{
	// (the fields of backdrop.hlsl, in the order of those of video.hlsl)
	const auto edge = [](const BackdropLook::Edge &e, float out[4]) {
		out[0] = e.edge;
		out[1] = e.middle;
		out[2] = e.near_;
		out[3] = e.far_;
	};
	// (a light picture is darkened more where there are words)
	const auto readable = [this](BackdropLook::Edge e, float light) {
		if(e.edge > 0.0f)
		{
			const float least = ShadeFor(light, look_.veil);
			e.middle = std::max(e.middle, least);
			e.edge = std::max(e.edge, std::min(0.95f, least * 1.08f));
		}
		return e;
	};
	edge(readable(look_.left, backdropLight_.left), params.yuvRow1);
	edge(look_.right, params.yuvRow2);
	edge(readable(look_.top, backdropLight_.top), params.adjust);
	edge(readable(look_.bottom, backdropLight_.bottom), params.misc);
	params.yuvRow0[3] = std::clamp(look_.veil, 0.0f, 1.0f);
	std::lock_guard lock(stateMutex_);
	std::memcpy(params.yuvRow0, idleColor_, 3 * sizeof(float));
}

bool Renderer::BackdropMoving() const
{
	return backdropFadeUs_ > 0;
}

/// All the window shows without a stream, into this target of the window's size.
void Renderer::DrawStill(ID3D11RenderTargetView *target)
{
	ShaderParams params{};
	params.dstSize[0] = static_cast<float>(backWidth_);
	params.dstSize[1] = static_cast<float>(backHeight_);
	params.dstSize[2] = 1.0f / backWidth_;
	params.dstSize[3] = 1.0f / backHeight_;
	ShadeParams(params);
	const bool picture = backdrop_.resource != nullptr;
	if(picture)
	{
		// The picture fills the window, whatever the shape of either; what is cut is shared
		// between its two sides.
		const float window = static_cast<float>(backWidth_) / static_cast<float>(backHeight_);
		const float shape = static_cast<float>(backdrop_.width) / static_cast<float>(backdrop_.height);
		const float across = window > shape ? 1.0f : window / shape;
		const float down = window > shape ? shape / window : 1.0f;
		params.srcSize[0] = static_cast<float>(backdrop_.width);
		params.srcSize[1] = static_cast<float>(backdrop_.height);
		params.yuvOffset[0] = across;
		params.yuvOffset[1] = down;
		params.yuvOffset[2] = (1.0f - across) * 0.5f;
		params.yuvOffset[3] = (1.0f - down) * 0.5f;
	}
	else
		params.yuvRow0[3] = 1.0f; // (nothing but the colour)
	float share = 1.0f;
	if(backdropFadeUs_ > 0 && backdropBefore_.resource)
	{
		const float t = std::clamp(static_cast<float>(NowUs() - backdropSinceUs_) / static_cast<float>(backdropFadeUs_), 0.0f, 1.0f);
		share = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); // (it leaves at once and lands gently)
	}
	const bool soft = picture && look_.blur > 0.0f && SoftenBackdrop();
	params.extra[0] = share; // (`blend` of the shader)
	params.extra[1] = soft ? std::clamp(look_.blur, 0.0f, 1.0f) : 0.0f;
	params.extra[2] = std::clamp(look_.colour, 0.0f, 1.0f);
	RunPass(psStill_.get(), backdrop_.resource.get(), soft ? backdropSoft_.resource.get() : nullptr, target, backWidth_, backHeight_, params, nullptr, false,
			share < 1.0f ? backdropBefore_.resource.get() : nullptr);
	if(backdropFadeUs_ > 0 && NowUs() - backdropSinceUs_ >= backdropFadeUs_ && share >= 1.0f)
	{
		backdropFadeUs_ = 0;
		backdropBefore_ = {};
	}
}

/// The shades over a picture the video path has just drawn in the window: a still picture
/// shown through it, for the settings of the picture.
void Renderer::DrawShade(ID3D11RenderTargetView *target)
{
	ShaderParams params{};
	ShadeParams(params);
	RunPass(psShade_.get(), nullptr, nullptr, target, backWidth_, backHeight_, params, nullptr, true);
}

// ------------------------------------------------------------------ what a stream leaves

void Renderer::HoldPicture()
{
	holdAsked_ = true;
}

/// Pictures are kept on the way, after one of them was drawn: when the console's own menu is
/// called, and now and then for a stream that ends on a black screen. A copy inside the
/// graphics card each time (some fifty microseconds of it). Called with the lock held.
void Renderer::KeepOnTheWay()
{
	const int64_t now = NowUs();
	if(holdAsked_.exchange(false) && (keptMenuUs_ == 0 || now - keptMenuUs_ > kMenuAgainUs))
	{
		if(KeepPicture(keptMenu_))
			keptMenuUs_ = now;
	}
	if(now - keptSpareUs_ >= kSpareEveryUs)
	{
		// (not the very first pictures: a console that wakes shows its own)
		if(keptSpareUs_ != 0 && KeepPicture(keptSpare_[keptSpareNext_]))
			keptSpareNext_ ^= 1;
		keptSpareUs_ = now;
	}
}

/// The stream's own picture of now as an ordinary one, 1080 lines at most.
bool Renderer::KeepPicture(Target &kept)
{
	const Target *from = rgbNow_ && rgb_.resource ? &rgb_ : lastShown_;
	if(!from || !from->resource)
		return false;
	const double scale = std::min({ 1.0, static_cast<double>(kKeptWidth) / from->width, static_cast<double>(kKeptHeight) / from->height });
	const int width = std::max(16, static_cast<int>(std::lround(from->width * scale)) & ~1);
	const int height = std::max(16, static_cast<int>(std::lround(from->height * scale)) & ~1);
	if(!EnsureTarget(kept, width, height))
		return false;
	ShaderParams plain{};
	plain.srcSize[0] = static_cast<float>(from->width);
	plain.srcSize[1] = static_cast<float>(from->height);
	plain.srcSize[2] = 1.0f / from->width;
	plain.srcSize[3] = 1.0f / from->height;
	plain.dstSize[0] = static_cast<float>(width);
	plain.dstSize[1] = static_cast<float>(height);
	plain.dstSize[2] = 1.0f / width;
	plain.dstSize[3] = 1.0f / height;
	plain.yuvRow0[0] = plain.yuvRow1[1] = plain.yuvRow2[2] = 1.0f;
	plain.adjust[1] = 1.0f;
	plain.adjust[2] = (from == &rgb_ ? rgbHdr_ : outputHdr_) ? 1.0f : 0.0f;
	plain.adjust[3] = 1.0f;
	plain.misc[1] = -1.0f;
	plain.dir[3] = 203.0f; // (the HDR level shown as SDR white: kSdrWhiteNits)
	RunPass(psFinal_.get(), from->resource.get(), nullptr, kept.view.get(), width, height, plain);
	return true;
}

/// A picture back in the computer's own memory.
std::shared_ptr<StillPicture> Renderer::ReadPicture(const Target &picture)
{
	if(!picture.texture || picture.format != kNarrowFormat)
		return nullptr;
	D3D11_TEXTURE2D_DESC desc{};
	picture.texture->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	desc.MiscFlags = 0;
	wil::com_ptr<ID3D11Texture2D> staging;
	if(FAILED(device_->Device()->CreateTexture2D(&desc, nullptr, &staging)))
		return nullptr;
	device_->Context()->CopyResource(staging.get(), picture.texture.get());
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(device_->Context()->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped)))
		return nullptr;
	auto still = std::make_shared<StillPicture>();
	still->width = picture.width;
	still->height = picture.height;
	const size_t row = static_cast<size_t>(picture.width) * 4;
	still->pixels.resize(row * picture.height);
	for(int y = 0; y < picture.height; y++)
		std::memcpy(still->pixels.data() + row * y, static_cast<const uint8_t *>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, row);
	device_->Context()->Unmap(staging.get(), 0);
	return still;
}

/// A stream is over, and its last picture is still in the window: it stays there, becomes what
/// is behind the interface, and is handed over to be kept. Called with the lock held, before
/// what the stream used is given back.
void Renderer::LeavePicture(bool still)
{
	LastPicture sink;
	{
		std::lock_guard lock(stateMutex_);
		sink = lastPictureSink_;
	}
	const int64_t now = NowUs();
	// ---- what the window shows is where the interface's own look starts from
	Target before;
	const Target *shown = fgShown_ ? fgShown_ : lastShown_;
	if(shown && shown->resource && windowPass_.usable && !occluded_ && !IsIconic(window_) && EnsureTarget(before, backWidth_, backHeight_))
	{
		const float black[4] = { 0, 0, 0, 1 };
		device_->Context()->ClearRenderTargetView(before.view.get(), black);
		ShaderParams last = windowPass_.params;
		last.adjust[2] = outputHdr_ ? 1.0f : 0.0f;
		DrawFinal(*shown, windowPass_.compare ? rgb_.resource.get() : nullptr, before.view.get(), backWidth_, backHeight_, last, &windowPass_.viewport);
		if(still)
			DrawShade(before.view.get());
		backdropBefore_ = std::move(before);
		backdropSinceUs_ = now;
		backdropFadeUs_ = kLeaveUs;
	}
	if(still)
		return; // (what is behind the interface never left)

	// ---- which picture is kept: that of the game rather than of the console's menu, and one
	// that shows something rather than the black of a screen that loads
	Target last;
	KeepPicture(last);
	const bool menu = keptMenuUs_ != 0 && now - keptMenuUs_ < kMenuKeptUs;
	Target *const candidates[] = { menu ? &keptMenu_ : &last, menu ? &last : nullptr, &keptSpare_[keptSpareNext_ ^ 1], &keptSpare_[keptSpareNext_] };
	std::shared_ptr<StillPicture> kept;
	for(Target *candidate : candidates)
	{
		if(!candidate || !candidate->texture)
			continue;
		std::shared_ptr<StillPicture> read = ReadPicture(*candidate);
		if(!read || !LookAt(*read).Worth())
			continue;
		kept = std::move(read);
		backdropLight_ = LightOf(*kept);
		backdrop_ = std::move(*candidate);
		backdropSoft_ = {};
		break;
	}
	{
		// (a picture asked for before this one is of no use any more; the look stays asked for)
		std::lock_guard lock(stateMutex_);
		if(kept)
		{
			backdropNew_ = false;
			backdropAsked_ = nullptr;
		}
		look_ = lookAsked_;
		backdropFadeMs_ = 0;
	}
	if(sink)
		sink(streamName_, std::move(kept));
}

/// The stream has its own pictures: the one behind the interface is not seen any more.
void Renderer::ReleaseBackdrop()
{
	backdrop_ = {};
	backdropSoft_ = {};
	backdropBefore_ = {};
	backdropFadeUs_ = 0;
}

void Renderer::ForgetKept()
{
	keptMenu_ = {};
	keptSpare_[0] = keptSpare_[1] = {};
	keptMenuUs_ = keptSpareUs_ = 0;
	keptSpareNext_ = 0;
	holdAsked_ = false;
	lastShown_ = nullptr;
	rgbNow_ = false;
	std::lock_guard lock(stateMutex_);
	streamName_ = streamNameAsked_;
}

} // namespace psr
