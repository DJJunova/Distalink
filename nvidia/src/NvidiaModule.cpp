// distalink_nvidia.dll -- everything Distalink does with NVIDIA's RTX SDKs:
//
//  - RTX Video Super Resolution (RTX Video SDK), made for compressed video: the
//    quality level is chosen by Distalink and the result does not depend on a
//    switch in the NVIDIA app;
//  - RTX Video HDR (RTX Video SDK): an SDR picture turned into an HDR one;
//  - DLSS Super Resolution (DLSS SDK), made for games that hand it motion
//    vectors: used with motion Distalink estimates from the video itself.
//  - DLSS 5, NVIDIA Video Frame Generation and NVIDIA Reflex: see NeuralRendering.cpp,
//    FrameGen.cpp and Reflex.cpp.
//
// Each part is built only when its SDK is there (PSR_HAVE_RTX_VIDEO,
// PSR_HAVE_DLSS); otherwise the module reports it as not available.
//
// MIT licence (nvidia/LICENSE.txt). The NVIDIA components compiled into this
// library or shipped next to it are under NVIDIA's licence.
#include "psr_nvidia.h"

#include "FrameGen.h"
#include "NeuralRendering.h"
#include "Reflex.h"

#include <windows.h>

#include <d3d11_4.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// Both SDKs carry the NGX headers. When the DLSS SDK is there its folder comes
// first on the include path (its headers are the more recent ones) and the RTX
// Video SDK only contributes its own "_vsr" and "_truehdr" additions.
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_helpers.h>
#if defined(PSR_HAVE_RTX_VIDEO)
#include <nvsdk_ngx_defs_vsr.h>
#include <nvsdk_ngx_helpers_vsr.h>
#include <nvsdk_ngx_defs_truehdr.h>
#include <nvsdk_ngx_helpers_truehdr.h>
#endif

namespace {

// Identifies Distalink to NGX when no NVIDIA-assigned id is used.
constexpr char kProjectId[] = "7c1f4f8e-3b0a-4d5c-9c0e-5a6b1d2e9f41";

// ------------------------------------------------------------------------- log
// NGX's own log callback carries no user pointer: the destination is kept here.

std::mutex logMutex;
PsrNvLogFn logFunction = nullptr;
void *logUser = nullptr;

void Emit(int level, const std::string &text)
{
	std::lock_guard lock(logMutex);
	if(logFunction)
		logFunction(logUser, level, text.c_str());
}

template <typename... Args>
void LogInfo(std::format_string<Args...> format, Args &&...args)
{
	Emit(PSR_NV_LOG_INFO, std::format(format, std::forward<Args>(args)...));
}

template <typename... Args>
void LogWarn(std::format_string<Args...> format, Args &&...args)
{
	Emit(PSR_NV_LOG_WARNING, std::format(format, std::forward<Args>(args)...));
}

void NVSDK_CONV NgxLog(const char *message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
	if(!message)
		return;
	std::string text(message);
	while(!text.empty() && (text.back() == '\n' || text.back() == '\r'))
		text.pop_back();
	if(!text.empty())
		Emit(PSR_NV_LOG_DEBUG, text);
}

/// The folder this library was loaded from. NVIDIA's feature libraries
/// (nvngx_*.dll) are shipped next to it, and NGX is told to look there.
std::wstring ModuleFolder()
{
	HMODULE self = nullptr;
	if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			   reinterpret_cast<LPCWSTR>(&ModuleFolder), &self))
		return {};
	std::wstring path(MAX_PATH, L'\0');
	for(;;)
	{
		const DWORD length = GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size()));
		if(length == 0)
			return {};
		if(length < path.size())
		{
			path.resize(length);
			break;
		}
		path.resize(path.size() * 2);
	}
	return std::filesystem::path(path).parent_path().wstring();
}

class Nvidia
{
public:
	~Nvidia() { Shutdown(); }

	bool Init(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *dataDir, const char *appVersion);
	void Shutdown();

	uint32_t Features() const
	{
		return (vsrAvailable_ ? PSR_NV_FEATURE_VSR : 0u) | (hdrAvailable_ ? PSR_NV_FEATURE_HDR : 0u)
			| (dlssAvailable_ ? PSR_NV_FEATURE_DLSS : 0u);
	}

	bool PrepareVsr() { return EnsureVsrFeature(); }
	void ReleaseVsr();
	bool Upscale(ID3D11Texture2D *input, const PsrNvRect &inputRect, ID3D11Texture2D *output, const PsrNvRect &outputRect, int quality);

	bool ToHdr(ID3D11Texture2D *input, ID3D11Texture2D *output, int width, int height, int contrast, int saturation, int middleGray,
			int peakNits);
	void ReleaseHdr();

	bool Dlss(const PsrNvDlssFrame &frame);
	char DlssModel() const { return dlssModelInUse_; }
	void ReleaseDlss();

private:
	/// Another thread may be using NGX for two or three seconds (see NgxTurn): the network
	/// then goes the next time it is this thread's turn.
	void GiveBack(NVSDK_NGX_Handle *network)
	{
		leaving_.push_back(network);
		if(NgxTurn().try_lock())
		{
			LetGo();
			NgxTurn().unlock();
		}
	}
	/// In this thread's turn.
	void LetGo()
	{
		for(NVSDK_NGX_Handle *network : leaving_)
			NVSDK_NGX_D3D11_ReleaseFeature(network);
		leaving_.clear();
	}
	std::vector<NVSDK_NGX_Handle *> leaving_;

	bool EnsureVsrFeature();
	bool EnsureHdrFeature();
	bool EnsureDlssFeature(const PsrNvDlssFrame &frame);

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	// Where NGX looks for the feature libraries; it must outlive NGX.
	std::wstring folder_;
	const wchar_t *pathList_[1] = { nullptr };

	NVSDK_NGX_Parameter *parameters_ = nullptr;
	NVSDK_NGX_Handle *vsr_ = nullptr;
	bool initialised_ = false;
	bool vsrAvailable_ = false;
	bool vsrCreateFailed_ = false;
	int reportedFailures_ = 0;

	NVSDK_NGX_Handle *hdr_ = nullptr;
	bool hdrAvailable_ = false;
	bool hdrCreateFailed_ = false;
	int hdrReportedFailures_ = 0;

	// DLSS keeps its own parameter list: both features write under the same names.
	NVSDK_NGX_Parameter *dlssParameters_ = nullptr;
	NVSDK_NGX_Handle *dlss_ = nullptr;
	bool dlssAvailable_ = false;
	int dlssInWidth_ = 0, dlssInHeight_ = 0, dlssOutWidth_ = 0, dlssOutHeight_ = 0;
	char dlssModel_ = 0;
	char dlssModelInUse_ = 0;
	bool dlssFresh_ = false;
	// The last combination that could not be created: not tried again on every frame.
	int dlssFailedIn_[2] = { 0, 0 };
	int dlssFailedOut_[2] = { 0, 0 };
	char dlssFailedModel_ = 0;
	bool dlssFailedSet_ = false;
	int dlssReportedFailures_ = 0;
};

bool Nvidia::Init(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *dataDir, const char *appVersion)
{
	if(initialised_)
		return true;
	device_ = device;
	context_ = context;

	std::error_code ec;
	std::filesystem::create_directories(dataDir, ec);

	NVSDK_NGX_FeatureCommonInfo info{};
	folder_ = ModuleFolder();
	if(!folder_.empty())
	{
		pathList_[0] = folder_.c_str();
		info.PathListInfo.Path = pathList_;
		info.PathListInfo.Length = 1;
	}
	info.LoggingInfo.LoggingCallback = NgxLog;
	info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
	info.LoggingInfo.DisableOtherLoggingSinks = true;

	std::lock_guard turn(NgxTurn());
	NVSDK_NGX_Result result = NVSDK_NGX_D3D11_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, appVersion, dataDir, device_,
			&info);
	if(NVSDK_NGX_FAILED(result))
	{
		LogWarn("NVIDIA NGX could not start (0x{:08x}); a recent NVIDIA driver is required", static_cast<unsigned>(result));
		return false;
	}
	initialised_ = true;

	result = NVSDK_NGX_D3D11_GetCapabilityParameters(&parameters_);
	if(NVSDK_NGX_FAILED(result) || !parameters_)
	{
		LogWarn("NVIDIA NGX gave no capability list (0x{:08x})", static_cast<unsigned>(result));
		Shutdown();
		return false;
	}

#if defined(PSR_HAVE_RTX_VIDEO)
	{
		int available = 0;
		parameters_->Get(NVSDK_NGX_Parameter_VSR_Available, &available);
		vsrAvailable_ = available != 0;
		if(vsrAvailable_)
			LogInfo("RTX Video Super Resolution is available (RTX Video SDK)");
		else
		{
			int needsDriver = 0;
			unsigned int major = 0, minor = 0;
			parameters_->Get(NVSDK_NGX_Parameter_VSR_NeedsUpdatedDriver, &needsDriver);
			parameters_->Get(NVSDK_NGX_Parameter_VSR_MinDriverVersionMajor, &major);
			parameters_->Get(NVSDK_NGX_Parameter_VSR_MinDriverVersionMinor, &minor);
			if(needsDriver)
				LogWarn("RTX Video Super Resolution needs NVIDIA driver {}.{} or later", major, minor);
			else
				LogInfo("RTX Video Super Resolution is not available on this graphics card");
		}

		int hdrAvailable = 0;
		parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_Available, &hdrAvailable);
		hdrAvailable_ = hdrAvailable != 0;
		if(hdrAvailable_)
			LogInfo("RTX Video HDR is available (RTX Video SDK)");
		else
		{
			int needsDriver = 0;
			unsigned int major = 0, minor = 0;
			parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_NeedsUpdatedDriver, &needsDriver);
			parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_MinDriverVersionMajor, &major);
			parameters_->Get(NVSDK_NGX_Parameter_TrueHDR_MinDriverVersionMinor, &minor);
			if(needsDriver)
				LogWarn("RTX Video HDR needs NVIDIA driver {}.{} or later", major, minor);
			else
				LogInfo("RTX Video HDR is not available on this graphics card");
		}
	}
#endif

#if defined(PSR_HAVE_DLSS)
	result = NVSDK_NGX_D3D11_GetCapabilityParameters(&dlssParameters_);
	if(NVSDK_NGX_FAILED(result) || !dlssParameters_)
	{
		dlssParameters_ = nullptr;
		LogWarn("NVIDIA NGX gave no parameter list for DLSS (0x{:08x})", static_cast<unsigned>(result));
	}
	else
	{
		int available = 0;
		dlssParameters_->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
		dlssAvailable_ = available != 0;
		if(dlssAvailable_)
			LogInfo("DLSS Super Resolution is available (DLSS SDK)");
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
				LogWarn("DLSS needs NVIDIA driver {}.{} or later", major, minor);
			else
				LogInfo("DLSS is not available on this graphics card (0x{:08x})", static_cast<unsigned>(initResult));
		}
	}
#endif
	return true;
}

// ---------------------------------------------------- RTX Video Super Resolution

#if defined(PSR_HAVE_RTX_VIDEO)

bool Nvidia::EnsureVsrFeature()
{
	if(vsr_)
		return true;
	if(!vsrAvailable_ || vsrCreateFailed_)
		return false;
	NVSDK_NGX_Feature_Create_Params create{};
	std::lock_guard turn(NgxTurn());
	LetGo();
	const NVSDK_NGX_Result result = NGX_D3D11_CREATE_VSR_EXT(context_, &vsr_, parameters_, &create);
	if(NVSDK_NGX_FAILED(result) || !vsr_)
	{
		vsr_ = nullptr;
		vsrCreateFailed_ = true;
		LogWarn("RTX Video Super Resolution could not be created (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	LogInfo("RTX Video Super Resolution created");
	return true;
}

bool Nvidia::Upscale(ID3D11Texture2D *input, const PsrNvRect &inputRect, ID3D11Texture2D *output, const PsrNvRect &outputRect, int quality)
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
	params.QualityLevel = static_cast<NVSDK_NGX_VSR_QualityLevel>(std::clamp(quality, 1, 4));

	std::lock_guard turn(NgxTurn());
	LetGo();
	const NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_VSR_EXT(context_, vsr_, parameters_, &params);
	if(NVSDK_NGX_FAILED(result))
	{
		if(reportedFailures_++ < 3)
			LogWarn("RTX Video Super Resolution failed on a frame (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	return true;
}

// ------------------------------------------------------------------ RTX Video HDR

bool Nvidia::EnsureHdrFeature()
{
	if(hdr_)
		return true;
	if(!hdrAvailable_ || hdrCreateFailed_)
		return false;
	NVSDK_NGX_Feature_Create_Params create{};
	std::lock_guard turn(NgxTurn());
	LetGo();
	const NVSDK_NGX_Result result = NGX_D3D11_CREATE_TRUEHDR_EXT(context_, &hdr_, parameters_, &create);
	if(NVSDK_NGX_FAILED(result) || !hdr_)
	{
		hdr_ = nullptr;
		hdrCreateFailed_ = true;
		LogWarn("RTX Video HDR could not be created (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	LogInfo("RTX Video HDR created");
	return true;
}

bool Nvidia::ToHdr(ID3D11Texture2D *input, ID3D11Texture2D *output, int width, int height, int contrast, int saturation, int middleGray,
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

	std::lock_guard turn(NgxTurn());
	LetGo();
	const NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_TRUEHDR_EXT(context_, hdr_, parameters_, &params);
	if(NVSDK_NGX_FAILED(result))
	{
		if(hdrReportedFailures_++ < 3)
			LogWarn("RTX Video HDR failed on a frame (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	return true;
}

void Nvidia::ReleaseHdr()
{
	if(hdr_)
	{
		GiveBack(hdr_);
		hdr_ = nullptr;
		LogInfo("RTX Video HDR released");
	}
	// A creation that failed is tried again the next time the network is asked
	// for: Distalink releases it at the end of each stream and asks again for the
	// next one, and what failed may have been a passing lack of video memory.
	hdrCreateFailed_ = false;
}

#else

bool Nvidia::EnsureVsrFeature()
{
	return false;
}

bool Nvidia::Upscale(ID3D11Texture2D *, const PsrNvRect &, ID3D11Texture2D *, const PsrNvRect &, int)
{
	return false;
}

bool Nvidia::EnsureHdrFeature()
{
	return false;
}

bool Nvidia::ToHdr(ID3D11Texture2D *, ID3D11Texture2D *, int, int, int, int, int, int)
{
	return false;
}

void Nvidia::ReleaseHdr()
{
}

#endif

// -------------------------------------------------------------------------- DLSS

#if defined(PSR_HAVE_DLSS)

bool Nvidia::EnsureDlssFeature(const PsrNvDlssFrame &frame)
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

	std::lock_guard turn(NgxTurn());
	LetGo();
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
		LogInfo("DLSS {} towards {}x{}: made for a {}x{} input (accepts {}x{} to {}x{})", modeName, frame.outWidth, frame.outHeight,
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
		LogWarn("DLSS could not be created for {}x{} -> {}x{} (0x{:08x})", frame.inWidth, frame.inHeight, frame.outWidth, frame.outHeight,
				static_cast<unsigned>(result));
		return false;
	}
	dlssInWidth_ = frame.inWidth;
	dlssInHeight_ = frame.inHeight;
	dlssOutWidth_ = frame.outWidth;
	dlssOutHeight_ = frame.outHeight;
	dlssModel_ = frame.model;
	dlssModelInUse_ = frame.model ? frame.model : recommended;
	dlssFresh_ = true;
	LogInfo("DLSS created: {}x{} -> {}x{}, {} mode, model {}{}", frame.inWidth, frame.inHeight, frame.outWidth, frame.outHeight, modeName,
			dlssModelInUse_, frame.model ? "" : " (NVIDIA's choice for this mode)");
	return true;
}

bool Nvidia::Dlss(const PsrNvDlssFrame &frame)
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
	eval.InMVScaleX = frame.motionScaleX > 0.0f ? frame.motionScaleX : 1.0f;
	eval.InMVScaleY = frame.motionScaleY > 0.0f ? frame.motionScaleY : 1.0f;
	eval.InFrameTimeDeltaInMsec = frame.frameMs;

	std::lock_guard turn(NgxTurn());
	LetGo();
	const NVSDK_NGX_Result result = NGX_D3D11_EVALUATE_DLSS_EXT(context_, dlss_, dlssParameters_, &eval);
	if(NVSDK_NGX_FAILED(result))
	{
		if(dlssReportedFailures_++ < 3)
			LogWarn("DLSS failed on a frame (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	dlssFresh_ = false;
	return true;
}

void Nvidia::ReleaseDlss()
{
	if(dlss_)
	{
		GiveBack(dlss_);
		dlss_ = nullptr;
		LogInfo("DLSS released");
	}
	dlssInWidth_ = dlssInHeight_ = dlssOutWidth_ = dlssOutHeight_ = 0;
	dlssModel_ = 0;
	dlssModelInUse_ = 0;
	// (a combination that could not be created is tried again once released: see
	// ReleaseHdr. EnsureDlssFeature checks it before it releases.)
	dlssFailedSet_ = false;
}

#else

bool Nvidia::EnsureDlssFeature(const PsrNvDlssFrame &)
{
	return false;
}

bool Nvidia::Dlss(const PsrNvDlssFrame &)
{
	return false;
}

void Nvidia::ReleaseDlss()
{
}

#endif

void Nvidia::ReleaseVsr()
{
	if(vsr_)
	{
		GiveBack(vsr_);
		vsr_ = nullptr;
	}
	// (a creation that failed is tried again the next time: see ReleaseHdr)
	vsrCreateFailed_ = false;
}

void Nvidia::Shutdown()
{
	ReleaseDlss();
	ReleaseHdr();
	ReleaseVsr();
	if(initialised_)
	{
		std::lock_guard turn(NgxTurn());
		LetGo();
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

} // namespace

// ------------------------------------------------------------------ the C table

struct PsrNvContext
{
	Nvidia nvidia;
};

namespace {

Nvidia &Of(PsrNvContext *context)
{
	return context->nvidia;
}

PsrNvContext *Create(ID3D11Device *device, ID3D11DeviceContext *deviceContext, const wchar_t *dataDir, const char *appVersion,
		PsrNvLogFn log, void *user)
{
	{
		std::lock_guard lock(logMutex);
		logFunction = log;
		logUser = user;
	}
	if(!device || !deviceContext || !dataDir)
		return nullptr;
	auto *context = new PsrNvContext;
	if(!Of(context).Init(device, deviceContext, dataDir, appVersion ? appVersion : "0"))
	{
		delete context;
		return nullptr;
	}
	return context;
}

void Destroy(PsrNvContext *context)
{
	delete context;
}

uint32_t Features(PsrNvContext *context)
{
	return context ? Of(context).Features() : 0;
}

int PrepareVsr(PsrNvContext *context)
{
	return context && Of(context).PrepareVsr() ? 1 : 0;
}

void ReleaseVsr(PsrNvContext *context)
{
	if(context)
		Of(context).ReleaseVsr();
}

int Upscale(PsrNvContext *context, ID3D11Texture2D *input, const PsrNvRect *inputRect, ID3D11Texture2D *output, const PsrNvRect *outputRect,
		int quality)
{
	if(!context || !inputRect || !outputRect)
		return 0;
	return Of(context).Upscale(input, *inputRect, output, *outputRect, quality) ? 1 : 0;
}

int ToHdr(PsrNvContext *context, ID3D11Texture2D *input, ID3D11Texture2D *output, int width, int height, int contrast, int saturation,
		int middleGray, int peakNits)
{
	return context && Of(context).ToHdr(input, output, width, height, contrast, saturation, middleGray, peakNits) ? 1 : 0;
}

void ReleaseHdr(PsrNvContext *context)
{
	if(context)
		Of(context).ReleaseHdr();
}

int Dlss(PsrNvContext *context, const PsrNvDlssFrame *frame)
{
	return context && frame && Of(context).Dlss(*frame) ? 1 : 0;
}

char DlssModel(PsrNvContext *context)
{
	return context ? Of(context).DlssModel() : 0;
}

void ReleaseDlss(PsrNvContext *context)
{
	if(context)
		Of(context).ReleaseDlss();
}

#if defined(PSR_HAVE_DLSS) && defined(PSR_HAVE_RTX_VIDEO)
constexpr char kDescription[] = "Distalink NVIDIA module " PSR_VERSION ": DLSS SDK, RTX Video SDK";
#elif defined(PSR_HAVE_DLSS)
constexpr char kDescription[] = "Distalink NVIDIA module " PSR_VERSION ": DLSS SDK";
#else
constexpr char kDescription[] = "Distalink NVIDIA module " PSR_VERSION ": RTX Video SDK";
#endif

constexpr PsrNvidiaApi kApi = {
	sizeof(PsrNvidiaApi),
	PSR_NVIDIA_API_VERSION,
	kDescription,
	Create,
	Destroy,
	Features,
	PrepareVsr,
	ReleaseVsr,
	Upscale,
	ToHdr,
	ReleaseHdr,
	Dlss,
	DlssModel,
	ReleaseDlss,
	psr_reflex::Open,
	psr_reflex::SetMode,
	psr_reflex::Sleep,
	psr_reflex::Marker,
	psr_reflex::Status,
	psr_reflex::Reports,
	psr_framegen::Create,
	psr_framegen::Destroy,
	psr_framegen::Pair,
	psr_framegen::Picture,
	psr_neural::Create,
	psr_neural::Destroy,
	psr_neural::Render,
};

} // namespace

extern "C" __declspec(dllexport) const PsrNvidiaApi *PsrNvidiaGetApi(uint32_t version)
{
	return version == PSR_NVIDIA_API_VERSION ? &kApi : nullptr;
}
