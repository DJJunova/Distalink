#include "render/Upscalers.h"

#include "psr_upscalers.h"
#include "util/Log.h"

#include <atomic>
#include <filesystem>
#include <mutex>

namespace psr {

namespace {

/// <program folder>\upscalers\distalink_upscalers.dll; empty when the program's own path is unknown.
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
	return std::filesystem::path(exe).parent_path() / L"upscalers" / L"distalink_upscalers.dll";
}

std::once_flag loadOnce;
const PsrUpscalersApi *moduleApi = nullptr;
std::atomic<bool> moduleRefused{ false };

void ModuleLog(void *, int level, const char *message)
{
	if(!message)
		return;
	if(level == PSR_UP_LOG_DEBUG)
		LogDebug("upscalers", "{}", message);
	else if(level == PSR_UP_LOG_WARNING)
		LogWarn("upscalers", "{}", message);
	else
		LogInfo("upscalers", "{}", message);
}

/// Loads the module the first time it is asked for. It then stays loaded until
/// the program ends: the technologies' libraries keep threads of their own.
const PsrUpscalersApi *LoadModule()
{
	std::call_once(loadOnce, [] {
		const std::filesystem::path path = ModulePath();
		std::error_code ec;
		if(path.empty() || !std::filesystem::exists(path, ec))
		{
			LogInfo("upscalers", "Upscalers module not installed: no FSR, no XeSS");
			return;
		}
		// Its own folder first: the libraries it needs are next to it.
		HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if(!module)
		{
			moduleRefused = true;
			LogWarn("upscalers", "The upscalers module could not be loaded (error {})", GetLastError());
			return;
		}
		const auto getApi = reinterpret_cast<PsrUpscalersGetApiFn>(GetProcAddress(module, PSR_UPSCALERS_ENTRY_POINT));
		const PsrUpscalersApi *api = getApi ? getApi(PSR_UPSCALERS_API_VERSION) : nullptr;
		if(!api || api->version != PSR_UPSCALERS_API_VERSION || api->size < sizeof(PsrUpscalersApi))
		{
			moduleRefused = true;
			FreeLibrary(module);
			LogWarn("upscalers", "The upscalers module installed is not made for this version of Distalink");
			return;
		}
		moduleApi = api;
		LogInfo("upscalers", "Upscalers module loaded ({})", api->description ? api->description : "no description");
	});
	return moduleApi;
}

} // namespace

bool Upscalers::ModuleInstalled()
{
	const std::filesystem::path path = ModulePath();
	std::error_code ec;
	return !path.empty() && std::filesystem::exists(path, ec);
}

const char *Upscalers::ModuleState()
{
	if(moduleRefused)
		return "incompatible";
	return ModuleInstalled() ? "installed" : "missing";
}

Upscalers::~Upscalers()
{
	Shutdown();
}

bool Upscalers::Init(ID3D11Device *device, ID3D11DeviceContext *context)
{
	if(context_)
		return true;
	api_ = LoadModule();
	if(!api_)
		return false;
	context_ = api_->Create(device, context, ModuleLog, nullptr);
	if(!context_)
		return false;
	features_ = api_->Features(context_);
	return true;
}

void Upscalers::Shutdown()
{
	if(api_ && context_)
		api_->Destroy(context_);
	context_ = nullptr;
	features_ = 0;
}

std::string Upscalers::Name(Technology technology) const
{
	if(!context_)
		return {};
	const char *name = api_->Name(context_, technology);
	return name ? name : "";
}

bool Upscalers::Upscale(const UpscalerFrame &frame)
{
	if(!context_ || (features_ & frame.technology) == 0)
		return false;
	PsrUpFrame up{};
	up.technology = frame.technology;
	up.color = frame.color;
	up.motion = frame.motion;
	up.output = frame.output;
	up.inWidth = frame.inWidth;
	up.inHeight = frame.inHeight;
	up.outWidth = frame.outWidth;
	up.outHeight = frame.outHeight;
	up.reset = frame.reset ? 1 : 0;
	up.frameMs = frame.frameMs;
	up.generation = frame.generation;
	up.sharpness = frame.sharpness;
	up.motionScaleX = frame.motionScaleX;
	up.motionScaleY = frame.motionScaleY;
	return api_->Upscale(context_, &up) != 0;
}

void Upscalers::Release()
{
	if(context_)
		api_->Release(context_);
}

} // namespace psr
