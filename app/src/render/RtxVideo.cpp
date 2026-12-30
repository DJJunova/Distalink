#include "render/RtxVideo.h"

#include "psr_nvidia.h"
#include "util/Log.h"

#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <vector>

namespace psr {

namespace {

/// <program folder>\nvidia\distalink_nvidia.dll; empty when the program's own path is unknown.
std::filesystem::path ModulePath()
{
	std::wstring exe(MAX_PATH, L'\0');
	for(;;)
	{
		const DWORD length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
		if(length == 0)
			return {};
		if(length < exe.size())
		{
			exe.resize(length);
			break;
		}
		exe.resize(exe.size() * 2);
	}
	return std::filesystem::path(exe).parent_path() / L"nvidia" / L"distalink_nvidia.dll";
}

std::once_flag loadOnce;
const PsrNvidiaApi *moduleApi = nullptr;
std::atomic<bool> moduleRefused{ false };

void ModuleLog(void *, int level, const char *message)
{
	if(!message)
		return;
	if(level == PSR_NV_LOG_DEBUG)
		LogDebug("ngx", "{}", message);
	else if(level == PSR_NV_LOG_WARNING)
		LogWarn("rtx", "{}", message);
	else
		LogInfo("rtx", "{}", message);
}

/// Loads the module the first time it is asked for. It then stays loaded until
/// the program ends: NVIDIA NGX keeps threads of its own.
const PsrNvidiaApi *LoadModule()
{
	std::call_once(loadOnce, [] {
		const std::filesystem::path path = ModulePath();
		std::error_code ec;
		if(path.empty() || !std::filesystem::exists(path, ec))
		{
			LogInfo("rtx", "NVIDIA module not installed: no DLSS or RTX Video HDR, RTX Video Super Resolution through the driver only");
			return;
		}
		// Its own folder first: the NVIDIA libraries it needs are next to it.
		HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if(!module)
		{
			moduleRefused = true;
			LogWarn("rtx", "The NVIDIA module could not be loaded (error {})", GetLastError());
			return;
		}
		const auto getApi = reinterpret_cast<PsrNvidiaGetApiFn>(GetProcAddress(module, PSR_NVIDIA_ENTRY_POINT));
		const PsrNvidiaApi *api = getApi ? getApi(PSR_NVIDIA_API_VERSION) : nullptr;
		if(!api || api->version != PSR_NVIDIA_API_VERSION || api->size < sizeof(PsrNvidiaApi))
		{
			moduleRefused = true;
			FreeLibrary(module);
			LogWarn("rtx", "The NVIDIA module installed is not made for this version of Distalink: install the module of the same version");
			return;
		}
		moduleApi = api;
		LogInfo("rtx", "NVIDIA module loaded ({})", api->description ? api->description : "no description");
	});
	return moduleApi;
}

} // namespace

/// NGX unloads its networks' libraries when it is shut down, and each of them leaves what it had
/// allocated behind: some sixty megabytes every time (measured: a program that had shown four
/// streams held 290 MB instead of 110). Loaded once and for all, they find it again.
void KeepNetworksLoaded()
{
	std::vector<HMODULE> modules(1024);
	DWORD size = 0;
	if(!K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &size))
		return;
	modules.resize(std::min<size_t>(modules.size(), size / sizeof(HMODULE)));
	for(const HMODULE module : modules)
	{
		wchar_t path[1024] = {};
		if(GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path))) == 0)
			continue;
		const std::wstring_view file(path);
		// (the networks the driver brings, those NVIDIA's updates put in ProgramData, and CUDA)
		if(file.find(L"\\NGX\\models\\") == std::wstring_view::npos && file.find(L"nvngx") == std::wstring_view::npos && file.find(L"nvcuda") == std::wstring_view::npos)
			continue;
		HMODULE kept = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(module), &kept);
	}
}

const PsrNvidiaApi *NvidiaModule()
{
	return LoadModule();
}

bool RtxVideo::ModuleInstalled()
{
	const std::filesystem::path path = ModulePath();
	std::error_code ec;
	return !path.empty() && std::filesystem::exists(path, ec);
}

const char *RtxVideo::ModuleState()
{
	if(moduleRefused)
		return "incompatible";
	return ModuleInstalled() ? "installed" : "missing";
}

RtxVideo::~RtxVideo()
{
	Shutdown();
}

bool RtxVideo::Init(ID3D11Device *device, ID3D11DeviceContext *context, const std::wstring &dataDir)
{
	if(context_)
		return true;
	api_ = LoadModule();
	if(!api_)
		return false;
	context_ = api_->Create(device, context, dataDir.c_str(), PSR_VERSION, ModuleLog, nullptr);
	if(!context_)
		return false;
	const uint32_t features = api_->Features(context_);
	vsrAvailable_ = (features & PSR_NV_FEATURE_VSR) != 0;
	hdrAvailable_ = (features & PSR_NV_FEATURE_HDR) != 0;
	dlssAvailable_ = (features & PSR_NV_FEATURE_DLSS) != 0;
	return true;
}

void RtxVideo::Shutdown()
{
	if(api_ && context_)
		api_->Destroy(context_);
	context_ = nullptr;
	vsrAvailable_ = false;
	hdrAvailable_ = false;
	dlssAvailable_ = false;
}

void RtxVideo::GiveBack()
{
	if(!context_)
		return;
	KeepNetworksLoaded();
	Shutdown();
}

bool RtxVideo::PrepareVsr()
{
	return context_ && vsrAvailable_ && api_->PrepareVsr(context_) != 0;
}

void RtxVideo::ReleaseVsr()
{
	if(context_)
		api_->ReleaseVsr(context_);
}

bool RtxVideo::Upscale(ID3D11Texture2D *input, const RECT &inputRect, ID3D11Texture2D *output, const RECT &outputRect, int quality)
{
	if(!context_ || !vsrAvailable_)
		return false;
	const PsrNvRect in{ inputRect.left, inputRect.top, inputRect.right, inputRect.bottom };
	const PsrNvRect out{ outputRect.left, outputRect.top, outputRect.right, outputRect.bottom };
	return api_->Upscale(context_, input, &in, output, &out, quality) != 0;
}

bool RtxVideo::ToHdr(ID3D11Texture2D *input, ID3D11Texture2D *output, int width, int height, int contrast, int saturation, int middleGray,
		int peakNits)
{
	if(!context_ || !hdrAvailable_)
		return false;
	return api_->ToHdr(context_, input, output, width, height, contrast, saturation, middleGray, peakNits) != 0;
}

void RtxVideo::ReleaseHdr()
{
	if(context_)
		api_->ReleaseHdr(context_);
}

bool RtxVideo::Dlss(const DlssFrame &frame)
{
	if(!context_ || !dlssAvailable_)
		return false;
	PsrNvDlssFrame nv{};
	nv.color = frame.color;
	nv.motion = frame.motion;
	nv.depth = frame.depth;
	nv.output = frame.output;
	nv.inWidth = frame.inWidth;
	nv.inHeight = frame.inHeight;
	nv.outWidth = frame.outWidth;
	nv.outHeight = frame.outHeight;
	nv.model = frame.model;
	nv.reset = frame.reset ? 1 : 0;
	nv.frameMs = frame.frameMs;
	nv.motionScaleX = frame.motionScaleX;
	nv.motionScaleY = frame.motionScaleY;
	return api_->Dlss(context_, &nv) != 0;
}

char RtxVideo::DlssModel() const
{
	return context_ ? api_->DlssModel(context_) : 0;
}

void RtxVideo::ReleaseDlss()
{
	if(context_)
		api_->ReleaseDlss(context_);
}

} // namespace psr
