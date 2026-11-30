#include "render/RtxVideo.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <algorithm>
#include <filesystem>

#if defined(PSR_HAVE_RTX_VIDEO) || defined(PSR_HAVE_DLSS)

#include <d3d11_4.h>

// Both SDKs carry the NGX headers. When the DLSS SDK is there its folder comes
// first on the include path (its headers are the more recent ones) and the RTX
// Video SDK only contributes its own "_vsr" additions.
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_helpers.h>
#if defined(PSR_HAVE_RTX_VIDEO)
#include <nvsdk_ngx_defs_vsr.h>
#include <nvsdk_ngx_helpers_vsr.h>
#include <nvsdk_ngx_defs_truehdr.h>
#include <nvsdk_ngx_helpers_truehdr.h>
#endif

namespace psr {

namespace {

// Identifies this application to NGX when no NVIDIA-assigned id is used.
constexpr char kProjectId[] = "7c1f4f8e-3b0a-4d5c-9c0e-5a6b1d2e9f41";

void NVSDK_CONV NgxLog(const char *message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
	if(!message)
		return;
	std::string text(message);
	while(!text.empty() && (text.back() == '\n' || text.back() == '\r'))
		text.pop_back();
	if(!text.empty())
		LogDebug("ngx", "{}", text);
}

} // namespace

bool RtxVideo::Compiled()
{
	return true;
}

RtxVideo::~RtxVideo()
{
	Shutdown();
}

bool RtxVideo::Init(ID3D11Device *device, ID3D11DeviceContext *context, const std::wstring &dataDir)
{
	if(initialised_)
		return true;
	device_ = device;
	context_ = context;

	std::error_code ec;
	std::filesystem::create_directories(dataDir, ec);

	NVSDK_NGX_FeatureCommonInfo info{};
	info.LoggingInfo.LoggingCallback = NgxLog;
	info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
	info.LoggingInfo.DisableOtherLoggingSinks = true;

	NVSDK_NGX_Result result = NVSDK_NGX_D3D11_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, PSR_VERSION, dataDir.c_str(),
			device_, &info);
	if(NVSDK_NGX_FAILED(result))
	{
		LogWarn("rtx", "NVIDIA NGX could not start (0x{:08x}); a recent NVIDIA driver is required", static_cast<unsigned>(result));
		return false;
	}
	initialised_ = true;

	result = NVSDK_NGX_D3D11_GetCapabilityParameters(&parameters_);
	if(NVSDK_NGX_FAILED(result) || !parameters_)
	{
		LogWarn("rtx", "NVIDIA NGX gave no capability list (0x{:08x})", static_cast<unsigned>(result));
		Shutdown();
		return false;
	}

#if defined(PSR_HAVE_RTX_VIDEO)
	{
		int available = 0;
		parameters_->Get(NVSDK_NGX_Parameter_VSR_Available, &available);
		vsrAvailable_ = available != 0;
		if(vsrAvailable_)
			LogInfo("rtx", "RTX Video Super Resolution is available (RTX Video SDK)");
		else
		{
			int needsDriver = 0;
			unsigned int major = 0, minor = 0;
			parameters_->Get(NVSDK_NGX_Parameter_VSR_NeedsUpdatedDriver, &needsDriver);
			parameters_->Get(NVSDK_NGX_Parameter_VSR_MinDriverVersionMajor, &major);
			parameters_->Get(NVSDK_NGX_Parameter_VSR_MinDriverVersionMinor, &minor);
			if(needsDriver)
				LogWarn("rtx", "RTX Video Super Resolution needs NVIDIA driver {}.{} or later", major, minor);
			else
				LogInfo("rtx", "RTX Video Super Resolution is not available on this graphics card");
		}

		int hdrAvailable = 0;
		parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_Available, &hdrAvailable);
		hdrAvailable_ = hdrAvailable != 0;
		if(hdrAvailable_)
			LogInfo("rtx", "RTX Video HDR is available (RTX Video SDK)");
		else
		{
			int needsDriver = 0;
			unsigned int major = 0, minor = 0;
			parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_NeedsUpdatedDriver, &needsDriver);
			parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_MinDriverVersionMajor, &major);
			parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_MinDriverVersionMinor, &minor);
			if(needsDriver)
				LogWarn("rtx", "RTX Video HDR needs NVIDIA driver {}.{} or later", major, minor);
			else
				LogInfo("rtx", "RTX Video HDR is not available on this graphics card");
		}
	}
#endif

#if defined(PSR_HAVE_DLSS)
	result = NVSDK_NGX_D3D11_GetCapabilityParameters(&dlssParameters_);
	if(NVSDK_NGX_FAILED(result) || !dlssParameters_)
	{
		dlssParameters_ = nullptr;
		LogWarn("rtx", "NVIDIA NGX gave no parameter list for DLSS (0x{:08x})", static_cast<unsigned>(result));
	}
	else
	{
		int available = 0;
		dlssParameters_->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
		dlssAvailable_ = available != 0;
		if(dlssAvailable_)
			LogInfo("rtx", "DLSS Super Resolution is available (DLSS SDK)");
		else
		{
			int needsDriver = 0;
			int initResult = 0;
			unsigned int major = 0, minor = 0;
			dlssParameters_->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver);
			dlssParameters_->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major);
			dlssParameters_->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor);
			dlssParameters_->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &initResult);
			if(needsDriver)
				LogWarn("rtx", "DLSS needs NVIDIA driver {}.{} or later", major, minor);
			else
				LogInfo("rtx", "DLSS is not available on this graphics card (0x{:08x})", static_cast<unsigned>(initResult));
		}
	}
#endif
	return true;
}

// ---------------------------------------------------- RTX Video Super Resolution

#if defined(PSR_HAVE_RTX_VIDEO)

bool RtxVideo::EnsureVsrFeature()
{
	if(vsr_)
		return true;
	if(!vsrAvailable_ || vsrCreateFailed_)
		return false;
	NVSDK_NGX_Feature_Create_Params create{};
	const NVSDK_NGX_Result result = NGX_D3D11_CREATE_VSR_EXT(context_, &vsr_, parameters_, &create);
	if(NVSDK_NGX_FAILED(result) || !vsr_)
	{
		vsr_ = nullptr;
		vsrCreateFailed_ = true;
		LogWarn("rtx", "RTX Video Super Resolution could not be created (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	LogInfo("rtx", "RTX Video Super Resolution created");
	return true;
}

bool RtxVideo::Upscale(ID3D11Texture2D *input, const RECT &inputRect, ID3D11Texture2D *output, const RECT &outputRect, int quality)
{
	if(!input || !output || !EnsureVsrFeature())
		return false;

	NVSDK_NGX_D3D11_VSR_Eval_Params params{};
	params.pInput = input;
	params.pOutput = output;
	params.InputSubrectBase.X = static_cast<unsigned int>(inputRect.left);
	params.InputSubrectBase.Y = static_cast<unsigned int>(inputRect.top);
	params.InputSubrectSize.Width = static_cast<unsigned int>(inputRect.right - inputRect.left);
	params.InputSubrectSize.Height = static_cast<unsigned int>(inputRect.bottom - inputRect.top);
	params.OutputSubrectBase.X = static_cast<unsigned int>(outputRect.left);
	params.OutputSubrectBase.Y = static_cast<unsigned int>(outputRect.top);
	params.OutputSubrectSize.Width = static_cast<unsigned int>(outputRect.right - outputRect.left);
	params.OutputSubrectSize.Height = static_cast<unsigned int>(outputRect.bottom - outputRect.top);
	if(quality < 1)
		quality = 1;
	if(quality > 4)
		quality = 4;
	params.QualityLevel = static_cast<NVSDK_NGX_VSR_QualityLevel>(quality);

	const NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_VSR_EXT(context_, vsr_, parameters_, &params);
	if(NVSDK_NGX_FAILED(result))
	{
		if(reportedFailures_++ < 3)
			LogWarn("rtx", "RTX Video Super Resolution failed on a frame (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	return true;
}

// ------------------------------------------------------------------ RTX Video HDR

bool RtxVideo::EnsureHdrFeature()
{
	if(hdr_)
		return true;
	if(!hdrAvailable_ || hdrCreateFailed_)
		return false;
	NVSDK_NGX_Feature_Create_Params create{};
	const NVSDK_NGX_Result result = NGX_D3D11_CREATE_TRUEHDR_EXT(context_, &hdr_, parameters_, &create);
	if(NVSDK_NGX_FAILED(result) || !hdr_)
	{
		hdr_ = nullptr;
		hdrCreateFailed_ = true;
		LogWarn("rtx", "RTX Video HDR could not be created (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	LogInfo("rtx", "RTX Video HDR created");
	return true;
}

bool RtxVideo::ToHdr(ID3D11Texture2D *input, ID3D11Texture2D *output, int width, int height, int contrast, int saturation, int middleGray,
		int peakNits)
{
	if(!input || !output || width <= 0 || height <= 0 || !EnsureHdrFeature())
		return false;

	NVSDK_NGX_D3D11_TRUEHDR_Eval_Params params{};
	params.pInput = input;
	params.pOutput = output;
	// Both rectangles are given by their corners (the "BR" fields hold the right
	// and bottom edges, as in NVIDIA's own sample).
	params.InputSubrectTL.X = 0;
	params.InputSubrectTL.Y = 0;
	params.InputSubrectBR.Width = static_cast<unsigned int>(width);
	params.InputSubrectBR.Height = static_cast<unsigned int>(height);
	params.OutputSubrectTL.X = 0;
	params.OutputSubrectTL.Y = 0;
	params.OutputSubrectBR.Width = static_cast<unsigned int>(width);
	params.OutputSubrectBR.Height = static_cast<unsigned int>(height);
	params.Contrast = static_cast<unsigned int>(std::clamp(contrast, 0, 200));
	params.Saturation = static_cast<unsigned int>(std::clamp(saturation, 0, 200));
	params.MiddleGray = static_cast<unsigned int>(std::clamp(middleGray, 10, 100));
	params.MaxLuminance = static_cast<unsigned int>(std::clamp(peakNits, 400, 2000));

	const NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_TRUEHDR_EXT(context_, hdr_, parameters_, &params);
	if(NVSDK_NGX_FAILED(result))
	{
		if(hdrReportedFailures_++ < 3)
			LogWarn("rtx", "RTX Video HDR failed on a frame (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	return true;
}

void RtxVideo::ReleaseHdr()
{
	if(hdr_)
	{
		NVSDK_NGX_D3D11_ReleaseFeature(hdr_);
		hdr_ = nullptr;
		LogInfo("rtx", "RTX Video HDR released");
	}
}

#else

bool RtxVideo::EnsureVsrFeature()
{
	return false;
}

bool RtxVideo::Upscale(ID3D11Texture2D *, const RECT &, ID3D11Texture2D *, const RECT &, int)
{
	return false;
}

bool RtxVideo::EnsureHdrFeature()
{
	return false;
}

bool RtxVideo::ToHdr(ID3D11Texture2D *, ID3D11Texture2D *, int, int, int, int, int, int)
{
	return false;
}

void RtxVideo::ReleaseHdr()
{
}

#endif

// -------------------------------------------------------------------------- DLSS

#if defined(PSR_HAVE_DLSS)

bool RtxVideo::DlssCompiled()
{
	return true;
}

bool RtxVideo::EnsureDlssFeature(const DlssFrame &frame)
{
	if(dlss_ && dlssInWidth_ == frame.inWidth && dlssInHeight_ == frame.inHeight && dlssOutWidth_ == frame.outWidth
			&& dlssOutHeight_ == frame.outHeight && dlssModel_ == frame.model)
		return true;
	if(!dlssAvailable_ || !dlssParameters_)
		return false;
	if(dlssFailedSet_ && dlssFailedIn_[0] == frame.inWidth && dlssFailedIn_[1] == frame.inHeight && dlssFailedOut_[0] == frame.outWidth
			&& dlssFailedOut_[1] == frame.outHeight && dlssFailedModel_ == frame.model)
		return false;
	ReleaseDlss();

	// DLSS names its modes after the enlargement they were trained for; each
	// comes with a recommended model.
	const double ratio = std::max(static_cast<double>(frame.outWidth) / frame.inWidth, static_cast<double>(frame.outHeight) / frame.inHeight);
	NVSDK_NGX_PerfQuality_Value quality;
	const char *modeName;
	char recommended;
	if(frame.outWidth == frame.inWidth && frame.outHeight == frame.inHeight)
	{
		quality = NVSDK_NGX_PerfQuality_Value_DLAA;
		modeName = "DLAA";
		recommended = 'K';
	}
	else if(ratio < 1.6)
	{
		quality = NVSDK_NGX_PerfQuality_Value_MaxQuality;
		modeName = "Quality";
		recommended = 'K';
	}
	else if(ratio < 1.85)
	{
		quality = NVSDK_NGX_PerfQuality_Value_Balanced;
		modeName = "Balanced";
		recommended = 'K';
	}
	else if(ratio < 2.5)
	{
		quality = NVSDK_NGX_PerfQuality_Value_MaxPerf;
		modeName = "Performance";
		recommended = 'M';
	}
	else
	{
		quality = NVSDK_NGX_PerfQuality_Value_UltraPerformance;
		modeName = "Ultra Performance";
		recommended = 'L';
	}

	unsigned int preset = NVSDK_NGX_DLSS_Hint_Render_Preset_Default;
	if(frame.model == 'K')
		preset = NVSDK_NGX_DLSS_Hint_Render_Preset_K;
	else if(frame.model == 'L')
		preset = NVSDK_NGX_DLSS_Hint_Render_Preset_L;
	else if(frame.model == 'M')
		preset = NVSDK_NGX_DLSS_Hint_Render_Preset_M;
	for(const char *name : { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
				NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
				NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality })
		NVSDK_NGX_Parameter_SetUI(dlssParameters_, name, preset);
	// Give the video memory back as soon as the network is released.
	NVSDK_NGX_Parameter_SetI(dlssParameters_, NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, 1);

	unsigned int optimalWidth = 0, optimalHeight = 0, maxWidth = 0, maxHeight = 0, minWidth = 0, minHeight = 0;
	float sharpness = 0;
	const NVSDK_NGX_Result optimal = NGX_DLSS_GET_OPTIMAL_SETTINGS(dlssParameters_, static_cast<unsigned int>(frame.outWidth),
			static_cast<unsigned int>(frame.outHeight), quality, &optimalWidth, &optimalHeight, &maxWidth, &maxHeight, &minWidth, &minHeight,
			&sharpness);
	if(NVSDK_NGX_SUCCEED(optimal))
		LogInfo("rtx", "DLSS {} towards {}x{}: made for a {}x{} input (accepts {}x{} to {}x{})", modeName, frame.outWidth, frame.outHeight,
				optimalWidth, optimalHeight, minWidth, minHeight, maxWidth, maxHeight);

	NVSDK_NGX_DLSS_Create_Params create{};
	create.Feature.InWidth = static_cast<unsigned int>(frame.inWidth);
	create.Feature.InHeight = static_cast<unsigned int>(frame.inHeight);
	create.Feature.InTargetWidth = static_cast<unsigned int>(frame.outWidth);
	create.Feature.InTargetHeight = static_cast<unsigned int>(frame.outHeight);
	create.Feature.InPerfQualityValue = quality;
	// 8-bit, display-referred colours (not HDR); motion vectors at the input's resolution.
	create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
	create.InEnableOutputSubrects = false;
	const NVSDK_NGX_Result result = NGX_D3D11_CREATE_DLSS_EXT(context_, &dlss_, dlssParameters_, &create);
	if(NVSDK_NGX_FAILED(result) || !dlss_)
	{
		dlss_ = nullptr;
		dlssFailedSet_ = true;
		dlssFailedIn_[0] = frame.inWidth;
		dlssFailedIn_[1] = frame.inHeight;
		dlssFailedOut_[0] = frame.outWidth;
		dlssFailedOut_[1] = frame.outHeight;
		dlssFailedModel_ = frame.model;
		LogWarn("rtx", "DLSS could not be created for {}x{} -> {}x{} (0x{:08x})", frame.inWidth, frame.inHeight, frame.outWidth,
				frame.outHeight, static_cast<unsigned>(result));
		return false;
	}
	dlssInWidth_ = frame.inWidth;
	dlssInHeight_ = frame.inHeight;
	dlssOutWidth_ = frame.outWidth;
	dlssOutHeight_ = frame.outHeight;
	dlssModel_ = frame.model;
	dlssModelInUse_ = frame.model ? frame.model : recommended;
	dlssFresh_ = true;
	LogInfo("rtx", "DLSS created: {}x{} -> {}x{}, {} mode, model {}{}", frame.inWidth, frame.inHeight, frame.outWidth, frame.outHeight,
			modeName, dlssModelInUse_, frame.model ? "" : " (NVIDIA's choice for this mode)");
	return true;
}

bool RtxVideo::Dlss(const DlssFrame &frame)
{
	if(!frame.color || !frame.motion || !frame.depth || !frame.output || frame.inWidth <= 0 || frame.inHeight <= 0)
		return false;
	if(!EnsureDlssFeature(frame))
		return false;

	NVSDK_NGX_D3D11_DLSS_Eval_Params eval{};
	eval.Feature.pInColor = frame.color;
	eval.Feature.pInOutput = frame.output;
	eval.pInDepth = frame.depth;
	eval.pInMotionVectors = frame.motion;
	// The stream's pictures are all sampled on the same grid: no sub-pixel jitter.
	eval.InJitterOffsetX = 0.0f;
	eval.InJitterOffsetY = 0.0f;
	eval.InRenderSubrectDimensions.Width = static_cast<unsigned int>(frame.inWidth);
	eval.InRenderSubrectDimensions.Height = static_cast<unsigned int>(frame.inHeight);
	// A network that has just been created has no history either.
	eval.InReset = (frame.reset || dlssFresh_) ? 1 : 0;
	eval.InMVScaleX = 1.0f;
	eval.InMVScaleY = 1.0f;
	eval.InFrameTimeDeltaInMsec = frame.frameMs;

	const NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_DLSS_EXT(context_, dlss_, dlssParameters_, &eval);
	if(NVSDK_NGX_FAILED(result))
	{
		if(dlssReportedFailures_++ < 3)
			LogWarn("rtx", "DLSS failed on a frame (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	dlssFresh_ = false;
	return true;
}

void RtxVideo::ReleaseDlss()
{
	if(dlss_)
	{
		NVSDK_NGX_D3D11_ReleaseFeature(dlss_);
		dlss_ = nullptr;
		LogInfo("rtx", "DLSS released");
	}
	dlssInWidth_ = dlssInHeight_ = dlssOutWidth_ = dlssOutHeight_ = 0;
	dlssModel_ = 0;
	dlssModelInUse_ = 0;
}

#else

bool RtxVideo::DlssCompiled()
{
	return false;
}

bool RtxVideo::EnsureDlssFeature(const DlssFrame &)
{
	return false;
}

bool RtxVideo::Dlss(const DlssFrame &)
{
	return false;
}

void RtxVideo::ReleaseDlss()
{
}

#endif

void RtxVideo::ReleaseVsr()
{
	if(vsr_)
	{
		NVSDK_NGX_D3D11_ReleaseFeature(vsr_);
		vsr_ = nullptr;
	}
}

void RtxVideo::Shutdown()
{
	ReleaseDlss();
	ReleaseHdr();
	ReleaseVsr();
	if(initialised_)
	{
		// Same order as NVIDIA's own samples.
		NVSDK_NGX_D3D11_Shutdown1(device_);
		if(parameters_)
			NVSDK_NGX_D3D11_DestroyParameters(parameters_);
		if(dlssParameters_)
			NVSDK_NGX_D3D11_DestroyParameters(dlssParameters_);
		initialised_ = false;
	}
	parameters_ = nullptr;
	dlssParameters_ = nullptr;
	vsrAvailable_ = false;
	vsrCreateFailed_ = false;
	hdrAvailable_ = false;
	hdrCreateFailed_ = false;
	dlssAvailable_ = false;
	dlssFailedSet_ = false;
}

} // namespace psr

#else // no NGX SDK at all

namespace psr {

bool RtxVideo::Compiled()
{
	return false;
}

bool RtxVideo::DlssCompiled()
{
	return false;
}

RtxVideo::~RtxVideo() = default;

void RtxVideo::ReleaseVsr()
{
}

bool RtxVideo::Init(ID3D11Device *, ID3D11DeviceContext *, const std::wstring &)
{
	return false;
}

bool RtxVideo::EnsureVsrFeature()
{
	return false;
}

bool RtxVideo::Upscale(ID3D11Texture2D *, const RECT &, ID3D11Texture2D *, const RECT &, int)
{
	return false;
}

bool RtxVideo::EnsureHdrFeature()
{
	return false;
}

bool RtxVideo::ToHdr(ID3D11Texture2D *, ID3D11Texture2D *, int, int, int, int, int, int)
{
	return false;
}

void RtxVideo::ReleaseHdr()
{
}

bool RtxVideo::EnsureDlssFeature(const DlssFrame &)
{
	return false;
}

bool RtxVideo::Dlss(const DlssFrame &)
{
	return false;
}

void RtxVideo::ReleaseDlss()
{
}

void RtxVideo::Shutdown()
{
}

} // namespace psr

#endif
