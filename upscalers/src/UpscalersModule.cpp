// distalink_upscalers.dll -- the upscalers that only exist for Direct3D 12 (AMD
// FSR, Intel XeSS), run for a program that draws with Direct3D 11.
//
// The module opens a Direct3D 12 device of its own on the same graphics card.
// Pictures go from one device to the other through textures both see (created by
// Direct3D 11 with a handle Direct3D 12 opens), and a fence both know tells each
// when the other has finished: Direct3D 11 copies the picture and its motion in
// and signals, Direct3D 12 waits for that, runs the upscaler and signals, and
// Direct3D 11 waits for that before it copies the result out. Nothing is read
// back to the processor.
//
// Each technology is built only when its headers are there (PSR_HAVE_FSR,
// PSR_HAVE_XESS) and used only when its libraries are next to the module.
//
// MIT licence (upscalers/LICENSE.txt). The AMD and Intel components shipped next
// to this library are under their own licences.
#include "psr_upscalers.h"

#include <windows.h>

#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#if defined(PSR_HAVE_FSR)
#include <ffx_api.h>
#include <ffx_upscale.h>
#include <dx12/ffx_api_dx12.h>
#endif
#if defined(PSR_HAVE_XESS)
#include <xess/xess.h>
#include <xess/xess_d3d12.h>
#endif

using Microsoft::WRL::ComPtr;

namespace {

// ------------------------------------------------------------------------- log

std::mutex logMutex;
PsrUpLogFn logFunction = nullptr;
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
	Emit(PSR_UP_LOG_INFO, std::format(format, std::forward<Args>(args)...));
}

template <typename... Args>
void LogWarn(std::format_string<Args...> format, Args &&...args)
{
	Emit(PSR_UP_LOG_WARNING, std::format(format, std::forward<Args>(args)...));
}

/// The folder this library was loaded from: the technologies' own libraries are
/// shipped next to it.
std::filesystem::path ModuleFolder()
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
	return std::filesystem::path(path).parent_path();
}

// ---------------------------------------------------------------------- bridge

/// A texture both devices see.
struct Shared
{
	ComPtr<ID3D11Texture2D> d3d11;
	ComPtr<ID3D12Resource> d3d12;
	int width = 0;
	int height = 0;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	bool writable = false;
};

class Bridge
{
public:
	~Bridge() { Shutdown(); }

	bool Init(ID3D11Device *device, ID3D11DeviceContext *context);
	void Shutdown();

	uint32_t Features() const { return features_; }
	const char *Name(uint32_t technology) const;
	bool Upscale(const PsrUpFrame &frame);
	void Release();

private:
	bool EnsureShared(Shared &shared, int width, int height, DXGI_FORMAT format, bool writable);
	bool EnsureDepth(int width, int height);
	/// Waits until the graphics card has finished what was handed to it up to `value`.
	/// false: it has not after two seconds; what it may still be using is then left alone.
	bool WaitFor(uint64_t value);
	void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to);
	bool RunCopy(const PsrUpFrame &frame);
	/// What the inputs are read as and the output written as while an upscaler runs.
	void InputsForCompute(bool begin);
	bool LoadFsr();
	bool EnsureFsr(const PsrUpFrame &frame);
	bool RunFsr(const PsrUpFrame &frame);
	void ReleaseFsr();
	/// Forgets FSR's context without freeing it: the card never finished with it.
	void AbandonFsr();
	bool LoadXess();
	bool EnsureXess(const PsrUpFrame &frame);
	bool RunXess(const PsrUpFrame &frame);
	void ReleaseXess();

	ComPtr<ID3D11Device5> device11_;
	ComPtr<ID3D11DeviceContext4> context11_;
	ComPtr<ID3D12Device> device12_;
	ComPtr<ID3D12CommandQueue> queue_;
	ComPtr<ID3D12GraphicsCommandList> list_;
	/// Three lists' worth of memory in turn: one cannot be reused before the card
	/// has finished the list that was recorded with it.
	struct Slot
	{
		ComPtr<ID3D12CommandAllocator> allocator;
		uint64_t value = 0;
	};
	Slot slots_[3];
	unsigned turn_ = 0;
	/// The fence both devices know, and the last value signalled on it.
	ComPtr<ID3D11Fence> fence11_;
	ComPtr<ID3D12Fence> fence12_;
	uint64_t value_ = 0;
	HANDLE event_ = nullptr;

	Shared color_, motion_, depth_, output_;
	bool depthCleared_ = false;
	uint32_t features_ = 0;
	uint32_t current_ = 0; // the technology the upscaler was last created for
	int reportedFailures_ = 0;
	/// The Direct3D 12 device is gone (the driver restarted it, the card ran out of
	/// memory): nothing more is asked of it, and nothing is waited for.
	bool lost_ = false;
	unsigned pictures_ = 0;
	std::string names_[2];
	// The sizes and choices the current upscaler was created for.
	int inWidth_ = 0, inHeight_ = 0, outWidth_ = 0, outHeight_ = 0;
	int generation_ = 0;

#if defined(PSR_HAVE_FSR)
	HMODULE fsrLibrary_ = nullptr;
	PfnFfxCreateContext fsrCreate_ = nullptr;
	PfnFfxDestroyContext fsrDestroy_ = nullptr;
	PfnFfxQuery fsrQuery_ = nullptr;
	PfnFfxDispatch fsrDispatch_ = nullptr;
	ffxContext fsr_ = nullptr;
	// (what the context was created from must stay alive as long as it does)
	ffxCreateContextDescUpscale fsrDesc_{};
	ffxCreateBackendDX12Desc fsrBackend_{};
	ffxCreateContextDescUpscaleVersion fsrVersion_{};
	ffxOverrideVersion fsrOverride_{};
	int fsrFailedIn_[2] = { 0, 0 };
	int fsrFailedOut_[2] = { 0, 0 };
#endif
#if defined(PSR_HAVE_XESS)
	HMODULE xessLibrary_ = nullptr;
	decltype(&xessD3D12CreateContext) xessCreate_ = nullptr;
	decltype(&xessD3D12Init) xessInit_ = nullptr;
	decltype(&xessD3D12Execute) xessExecute_ = nullptr;
	decltype(&xessDestroyContext) xessDestroy_ = nullptr;
	decltype(&xessGetVersion) xessVersion_ = nullptr;
	decltype(&xessGetOptimalInputResolution) xessOptimal_ = nullptr;
	decltype(&xessSetVelocityScale) xessVelocityScale_ = nullptr;
	xess_context_handle_t xess_ = nullptr;
	bool xessReady_ = false;
	int xessFailedIn_[2] = { 0, 0 };
	int xessFailedOut_[2] = { 0, 0 };
#endif
};

bool Bridge::Init(ID3D11Device *device, ID3D11DeviceContext *context)
{
	// (ID3D11Device5 and ID3D11DeviceContext4: Windows 10 version 1703, where a
	// texture can be shared by handle without a keyed mutex and fences exist)
	if(FAILED(device->QueryInterface(IID_PPV_ARGS(&device11_))) || FAILED(context->QueryInterface(IID_PPV_ARGS(&context11_))))
	{
		LogWarn("This version of Windows cannot share pictures between Direct3D 11 and Direct3D 12");
		return false;
	}
	ComPtr<IDXGIDevice> dxgiDevice;
	ComPtr<IDXGIAdapter> adapter;
	if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) || FAILED(dxgiDevice->GetAdapter(&adapter)))
		return false;
	HRESULT hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12_));
	if(FAILED(hr))
	{
		LogWarn("No Direct3D 12 device on this graphics card (0x{:08x})", static_cast<unsigned>(hr));
		return false;
	}
	D3D12_COMMAND_QUEUE_DESC queueDesc{};
	queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	hr = device12_->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue_));
	for(Slot &slot : slots_)
	{
		if(SUCCEEDED(hr))
			hr = device12_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator));
	}
	if(SUCCEEDED(hr))
		hr = device12_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slots_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_));
	if(SUCCEEDED(hr))
		hr = list_->Close();
	if(SUCCEEDED(hr))
		hr = device11_->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence11_));
	HANDLE handle = nullptr;
	if(SUCCEEDED(hr))
		hr = fence11_->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &handle);
	if(SUCCEEDED(hr))
	{
		hr = device12_->OpenSharedHandle(handle, IID_PPV_ARGS(&fence12_));
		CloseHandle(handle);
	}
	if(FAILED(hr))
	{
		LogWarn("Direct3D 12 could not be set up beside Direct3D 11 (0x{:08x})", static_cast<unsigned>(hr));
		Shutdown();
		return false;
	}
	event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	features_ = PSR_UP_COPY;
	if(LoadFsr())
		features_ |= PSR_UP_FSR;
	if(LoadXess())
		features_ |= PSR_UP_XESS;
	return true;
}

void Bridge::Shutdown()
{
	Release();
#if defined(PSR_HAVE_XESS)
	if(xess_ && xessDestroy_)
		xessDestroy_(xess_);
	xess_ = nullptr;
#endif
	color_ = motion_ = depth_ = output_ = Shared{};
	list_.Reset();
	for(Slot &slot : slots_)
		slot = Slot{};
	queue_.Reset();
	fence12_.Reset();
	fence11_.Reset();
	device12_.Reset();
	context11_.Reset();
	device11_.Reset();
	if(event_)
	{
		CloseHandle(event_);
		event_ = nullptr;
	}
	features_ = 0;
}

void Bridge::Release()
{
	// (the card may still be running the last picture through them; when it has not
	// finished after the wait, what FSR holds is left to it rather than freed under it)
	if(!queue_ || !fence12_ || value_ == 0 || WaitFor(value_))
		ReleaseFsr();
	else
		AbandonFsr();
	ReleaseXess();
	current_ = 0;
}

void Bridge::InputsForCompute(bool begin)
{
	const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
	for(ID3D12Resource *input : { color_.d3d12.Get(), motion_.d3d12.Get(), depth_.d3d12.Get() })
		Transition(input, begin ? D3D12_RESOURCE_STATE_COMMON : read, begin ? read : D3D12_RESOURCE_STATE_COMMON);
	Transition(output_.d3d12.Get(), begin ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
			begin ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COMMON);
}

// ------------------------------------------------------------------------- FSR

#if defined(PSR_HAVE_FSR)

void FsrMessage(uint32_t type, const wchar_t *message)
{
	if(!message)
		return;
	std::string text;
	for(const wchar_t *c = message; *c; c++)
		text += *c < 128 ? static_cast<char>(*c) : '?';
	Emit(type == FFX_API_MESSAGE_TYPE_ERROR ? PSR_UP_LOG_WARNING : PSR_UP_LOG_DEBUG, "FSR: " + text);
}

bool Bridge::LoadFsr()
{
	// AMD's own loader, signed by AMD: it hands the work to the upscaler library
	// next to it, or to the one a Radeon driver brings (FSR 4).
	const std::filesystem::path file = ModuleFolder() / L"amd_fidelityfx_loader_dx12.dll";
	fsrLibrary_ = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
	if(!fsrLibrary_)
		return false;
	fsrCreate_ = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(fsrLibrary_, "ffxCreateContext"));
	fsrDestroy_ = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(fsrLibrary_, "ffxDestroyContext"));
	fsrQuery_ = reinterpret_cast<PfnFfxQuery>(GetProcAddress(fsrLibrary_, "ffxQuery"));
	fsrDispatch_ = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(fsrLibrary_, "ffxDispatch"));
	if(!fsrCreate_ || !fsrDestroy_ || !fsrQuery_ || !fsrDispatch_)
		return false;
	// The versions this card can be given, the first being the one chosen by default.
	uint64_t count = 0;
	ffxQueryDescGetVersions versions{};
	versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
	versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	versions.device = device12_.Get();
	versions.outputCount = &count;
	if(fsrQuery_(nullptr, &versions.header) != FFX_API_RETURN_OK || count == 0)
	{
		LogWarn("FSR is there but offers no version for this graphics card");
		return false;
	}
	std::vector<uint64_t> ids(count);
	std::vector<const char *> names(count);
	versions.versionIds = ids.data();
	versions.versionNames = names.data();
	if(fsrQuery_(nullptr, &versions.header) != FFX_API_RETURN_OK)
		return false;
	std::string list;
	for(uint64_t i = 0; i < count; i++)
		list += std::string(i ? ", " : "") + (names[i] ? names[i] : "?");
	names_[0] = std::string("FSR ") + (names[0] ? names[0] : "");
	LogInfo("AMD FSR is available: versions {} (the first one by default)", list);
	return true;
}

void Bridge::ReleaseFsr()
{
	if(fsr_ && fsrDestroy_)
		fsrDestroy_(&fsr_, nullptr);
	fsr_ = nullptr;
}

void Bridge::AbandonFsr()
{
	if(fsr_)
		LogWarn("The graphics card did not finish in time: FSR's memory is left to it");
	fsr_ = nullptr;
}

bool Bridge::EnsureFsr(const PsrUpFrame &frame)
{
	if(fsr_ && inWidth_ == frame.inWidth && inHeight_ == frame.inHeight && outWidth_ == frame.outWidth && outHeight_ == frame.outHeight
			&& generation_ == frame.generation)
		return true;
	if(fsrFailedIn_[0] == frame.inWidth && fsrFailedIn_[1] == frame.inHeight && fsrFailedOut_[0] == frame.outWidth
			&& fsrFailedOut_[1] == frame.outHeight)
		return false;
	Release();

	fsrDesc_ = {};
	fsrDesc_.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	// A picture already made for a display (gamma-coded, no exposure to speak of).
	fsrDesc_.flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
	fsrDesc_.maxRenderSize = { static_cast<uint32_t>(frame.inWidth), static_cast<uint32_t>(frame.inHeight) };
	fsrDesc_.maxUpscaleSize = { static_cast<uint32_t>(frame.outWidth), static_cast<uint32_t>(frame.outHeight) };
	fsrDesc_.fpMessage = FsrMessage;
	fsrBackend_ = {};
	fsrBackend_.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
	fsrBackend_.device = device12_.Get();
	fsrVersion_ = {};
	fsrVersion_.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
	fsrVersion_.version = FFX_UPSCALER_VERSION;
	fsrDesc_.header.pNext = &fsrBackend_.header;
	fsrBackend_.header.pNext = &fsrVersion_.header;
	if(frame.generation == 3)
	{
		// Kept to FSR 3.1: the version of that name among those offered.
		uint64_t count = 0;
		ffxQueryDescGetVersions versions{};
		versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
		versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
		versions.device = device12_.Get();
		versions.outputCount = &count;
		if(fsrQuery_(nullptr, &versions.header) == FFX_API_RETURN_OK && count > 0)
		{
			std::vector<uint64_t> ids(count);
			std::vector<const char *> names(count);
			versions.versionIds = ids.data();
			versions.versionNames = names.data();
			if(fsrQuery_(nullptr, &versions.header) == FFX_API_RETURN_OK)
			{
				for(uint64_t i = 0; i < count; i++)
				{
					if(names[i] && names[i][0] == '3')
					{
						fsrOverride_ = {};
						fsrOverride_.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
						fsrOverride_.versionId = ids[i];
						fsrVersion_.header.pNext = &fsrOverride_.header;
						break;
					}
				}
			}
		}
	}
	const ffxReturnCode_t created = fsrCreate_(&fsr_, &fsrDesc_.header, nullptr);
	if(created != FFX_API_RETURN_OK || !fsr_)
	{
		fsr_ = nullptr;
		fsrFailedIn_[0] = frame.inWidth;
		fsrFailedIn_[1] = frame.inHeight;
		fsrFailedOut_[0] = frame.outWidth;
		fsrFailedOut_[1] = frame.outHeight;
		LogWarn("FSR could not be created for {}x{} -> {}x{} (code {})", frame.inWidth, frame.inHeight, frame.outWidth, frame.outHeight, created);
		return false;
	}
	inWidth_ = frame.inWidth;
	inHeight_ = frame.inHeight;
	outWidth_ = frame.outWidth;
	outHeight_ = frame.outHeight;
	generation_ = frame.generation;
	// What really runs: the driver may have put a newer one in place of ours.
	ffxQueryGetProviderVersion provider{};
	provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	if(fsrQuery_(&fsr_, &provider.header) == FFX_API_RETURN_OK && provider.versionName)
		names_[0] = std::string("FSR ") + provider.versionName;
	LogInfo("{} created: {}x{} -> {}x{}", names_[0], frame.inWidth, frame.inHeight, frame.outWidth, frame.outHeight);
	return true;
}

bool Bridge::RunFsr(const PsrUpFrame &frame)
{
	InputsForCompute(true);
	ffxDispatchDescUpscale dispatch{};
	dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
	dispatch.commandList = list_.Get();
	dispatch.color = ffxApiGetResourceDX12(color_.d3d12.Get(), FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
	dispatch.depth = ffxApiGetResourceDX12(depth_.d3d12.Get(), FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
	dispatch.motionVectors = ffxApiGetResourceDX12(motion_.d3d12.Get(), FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
	dispatch.output = ffxApiGetResourceDX12(output_.d3d12.Get(), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
	// The stream's pictures are all sampled on the same grid: no sub-pixel jitter.
	dispatch.jitterOffset = { 0.0f, 0.0f };
	dispatch.motionVectorScale = { frame.motionScaleX > 0.0f ? frame.motionScaleX : 1.0f, frame.motionScaleY > 0.0f ? frame.motionScaleY : 1.0f };
	dispatch.renderSize = { static_cast<uint32_t>(frame.inWidth), static_cast<uint32_t>(frame.inHeight) };
	dispatch.upscaleSize = { static_cast<uint32_t>(frame.outWidth), static_cast<uint32_t>(frame.outHeight) };
	dispatch.enableSharpening = frame.sharpness > 0.0f;
	dispatch.sharpness = std::clamp(frame.sharpness, 0.0f, 1.0f);
	dispatch.frameTimeDelta = frame.frameMs > 0.0f ? frame.frameMs : 16.7f;
	dispatch.preExposure = 1.0f;
	dispatch.reset = frame.reset != 0;
	// A video has no camera: everything sits on one plane, seen through an ordinary lens.
	dispatch.cameraNear = 0.1f;
	dispatch.cameraFar = 1000.0f;
	dispatch.cameraFovAngleVertical = 1.0f;
	dispatch.viewSpaceToMetersFactor = 1.0f;
	dispatch.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
	const ffxReturnCode_t result = fsrDispatch_(&fsr_, &dispatch.header);
	InputsForCompute(false);
	if(result != FFX_API_RETURN_OK)
	{
		if(reportedFailures_++ < 3)
			LogWarn("FSR failed on a picture (code {})", result);
		return false;
	}
	return true;
}

#else

bool Bridge::LoadFsr() { return false; }
bool Bridge::EnsureFsr(const PsrUpFrame &) { return false; }
bool Bridge::RunFsr(const PsrUpFrame &) { return false; }
void Bridge::ReleaseFsr() {}
void Bridge::AbandonFsr() {}

#endif

// ------------------------------------------------------------------------ XeSS

#if defined(PSR_HAVE_XESS)

bool Bridge::LoadXess()
{
	const std::filesystem::path file = ModuleFolder() / L"libxess.dll";
	xessLibrary_ = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
	if(!xessLibrary_)
		return false;
	xessCreate_ = reinterpret_cast<decltype(xessCreate_)>(GetProcAddress(xessLibrary_, "xessD3D12CreateContext"));
	xessInit_ = reinterpret_cast<decltype(xessInit_)>(GetProcAddress(xessLibrary_, "xessD3D12Init"));
	xessExecute_ = reinterpret_cast<decltype(xessExecute_)>(GetProcAddress(xessLibrary_, "xessD3D12Execute"));
	xessDestroy_ = reinterpret_cast<decltype(xessDestroy_)>(GetProcAddress(xessLibrary_, "xessDestroyContext"));
	xessVersion_ = reinterpret_cast<decltype(xessVersion_)>(GetProcAddress(xessLibrary_, "xessGetVersion"));
	xessOptimal_ = reinterpret_cast<decltype(xessOptimal_)>(GetProcAddress(xessLibrary_, "xessGetOptimalInputResolution"));
	xessVelocityScale_ = reinterpret_cast<decltype(xessVelocityScale_)>(GetProcAddress(xessLibrary_, "xessSetVelocityScale"));
	if(!xessCreate_ || !xessInit_ || !xessExecute_ || !xessDestroy_ || !xessVersion_ || !xessOptimal_ || !xessVelocityScale_)
		return false;
	xess_version_t version{};
	if(xessVersion_(&version) != XESS_RESULT_SUCCESS)
		return false;
	// (whether this card can run it is only known when its context is made)
	xess_context_handle_t probe = nullptr;
	const xess_result_t made = xessCreate_(device12_.Get(), &probe);
	if(made != XESS_RESULT_SUCCESS && made != XESS_RESULT_WARNING_OLD_DRIVER)
	{
		LogInfo("Intel XeSS is there but cannot run on this graphics card (code {})", static_cast<int>(made));
		return false;
	}
	xess_ = probe;
	names_[1] = std::format("XeSS {}.{}.{}", version.major, version.minor, version.patch);
	LogInfo("Intel {} is available", names_[1]);
	return true;
}

void Bridge::ReleaseXess()
{
	// (the context is kept: making it again is what costs; only its set-up is forgotten)
	xessReady_ = false;
}

bool Bridge::EnsureXess(const PsrUpFrame &frame)
{
	if(xess_ && xessReady_ && inWidth_ == frame.inWidth && inHeight_ == frame.inHeight && outWidth_ == frame.outWidth
			&& outHeight_ == frame.outHeight)
		return true;
	if(xessFailedIn_[0] == frame.inWidth && xessFailedIn_[1] == frame.inHeight && xessFailedOut_[0] == frame.outWidth
			&& xessFailedOut_[1] == frame.outHeight)
		return false;
	Release();
	if(!xess_ && xessCreate_(device12_.Get(), &xess_) != XESS_RESULT_SUCCESS)
	{
		xess_ = nullptr;
		return false;
	}
	// XeSS names its modes after the enlargement each is made for, and takes a range
	// of input sizes around it: the mode whose own size is the nearest to this
	// stream's, among those that accept it.
	const xess_2d_t output = { static_cast<uint32_t>(frame.outWidth), static_cast<uint32_t>(frame.outHeight) };
	xess_quality_settings_t chosen = XESS_QUALITY_SETTING_PERFORMANCE;
	double nearest = 1e30;
	bool found = false;
	for(const xess_quality_settings_t quality : { XESS_QUALITY_SETTING_AA, XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS, XESS_QUALITY_SETTING_ULTRA_QUALITY,
				XESS_QUALITY_SETTING_QUALITY, XESS_QUALITY_SETTING_BALANCED, XESS_QUALITY_SETTING_PERFORMANCE,
				XESS_QUALITY_SETTING_ULTRA_PERFORMANCE })
	{
		xess_2d_t optimal{}, lowest{}, highest{};
		if(xessOptimal_(xess_, &output, quality, &optimal, &lowest, &highest) != XESS_RESULT_SUCCESS)
			continue;
		const bool accepted = static_cast<uint32_t>(frame.inWidth) >= lowest.x && static_cast<uint32_t>(frame.inWidth) <= highest.x
				&& static_cast<uint32_t>(frame.inHeight) >= lowest.y && static_cast<uint32_t>(frame.inHeight) <= highest.y;
		const double distance = std::fabs(static_cast<double>(optimal.x) - frame.inWidth) + (accepted ? 0.0 : 1e9);
		if(distance < nearest)
		{
			nearest = distance;
			chosen = quality;
			found = accepted;
		}
	}
	xess_d3d12_init_params_t init{};
	init.outputResolution = output;
	init.qualitySetting = chosen;
	// A picture already made for a display; motion at the input's size, with the depth.
	init.initFlags = XESS_INIT_FLAG_LDR_INPUT_COLOR;
	const xess_result_t result = found ? xessInit_(xess_, &init) : XESS_RESULT_ERROR_INVALID_ARGUMENT;
	if(result != XESS_RESULT_SUCCESS)
	{
		xessFailedIn_[0] = frame.inWidth;
		xessFailedIn_[1] = frame.inHeight;
		xessFailedOut_[0] = frame.outWidth;
		xessFailedOut_[1] = frame.outHeight;
		LogWarn("XeSS could not be set up for {}x{} -> {}x{} (code {})", frame.inWidth, frame.inHeight, frame.outWidth, frame.outHeight,
				static_cast<int>(result));
		return false;
	}
	xessReady_ = true;
	inWidth_ = frame.inWidth;
	inHeight_ = frame.inHeight;
	outWidth_ = frame.outWidth;
	outHeight_ = frame.outHeight;
	LogInfo("{} set up: {}x{} -> {}x{}, mode {}", names_[1], frame.inWidth, frame.inHeight, frame.outWidth, frame.outHeight,
			static_cast<int>(chosen));
	return true;
}

bool Bridge::RunXess(const PsrUpFrame &frame)
{
	xessVelocityScale_(xess_, frame.motionScaleX > 0.0f ? frame.motionScaleX : 1.0f, frame.motionScaleY > 0.0f ? frame.motionScaleY : 1.0f);
	InputsForCompute(true);
	xess_d3d12_execute_params_t execute{};
	execute.pColorTexture = color_.d3d12.Get();
	execute.pVelocityTexture = motion_.d3d12.Get();
	execute.pDepthTexture = depth_.d3d12.Get();
	execute.pOutputTexture = output_.d3d12.Get();
	execute.jitterOffsetX = 0.0f;
	execute.jitterOffsetY = 0.0f;
	execute.exposureScale = 1.0f;
	execute.resetHistory = frame.reset ? 1u : 0u;
	execute.inputWidth = static_cast<uint32_t>(frame.inWidth);
	execute.inputHeight = static_cast<uint32_t>(frame.inHeight);
	const xess_result_t result = xessExecute_(xess_, list_.Get(), &execute);
	InputsForCompute(false);
	if(result != XESS_RESULT_SUCCESS)
	{
		if(reportedFailures_++ < 3)
			LogWarn("XeSS failed on a picture (code {})", static_cast<int>(result));
		return false;
	}
	return true;
}

#else

bool Bridge::LoadXess() { return false; }
bool Bridge::EnsureXess(const PsrUpFrame &) { return false; }
bool Bridge::RunXess(const PsrUpFrame &) { return false; }
void Bridge::ReleaseXess() {}

#endif

const char *Bridge::Name(uint32_t technology) const
{
	if(technology == PSR_UP_FSR)
		return names_[0].c_str();
	if(technology == PSR_UP_XESS)
		return names_[1].c_str();
	return "";
}

bool Bridge::EnsureShared(Shared &shared, int width, int height, DXGI_FORMAT format, bool writable)
{
	if(shared.d3d11 && shared.width == width && shared.height == height && shared.format == format && shared.writable == writable)
		return true;
	// (the card may still be reading the one this replaces: it is not replaced under it)
	if(shared.d3d12 && value_ != 0 && !WaitFor(value_))
		return false;
	shared = Shared{};
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | (writable ? D3D11_BIND_UNORDERED_ACCESS : 0);
	desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
	HRESULT hr = device11_->CreateTexture2D(&desc, nullptr, &shared.d3d11);
	ComPtr<IDXGIResource1> resource;
	if(SUCCEEDED(hr))
		hr = shared.d3d11.As(&resource);
	HANDLE handle = nullptr;
	if(SUCCEEDED(hr))
		hr = resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &handle);
	if(SUCCEEDED(hr))
	{
		hr = device12_->OpenSharedHandle(handle, IID_PPV_ARGS(&shared.d3d12));
		CloseHandle(handle);
	}
	if(FAILED(hr))
	{
		if(reportedFailures_++ < 3)
			LogWarn("A {}x{} picture could not be shared between Direct3D 11 and Direct3D 12 (format {}, 0x{:08x})", width, height,
					static_cast<int>(format), static_cast<unsigned>(hr));
		shared = Shared{};
		return false;
	}
	shared.width = width;
	shared.height = height;
	shared.format = format;
	shared.writable = writable;
	return true;
}

bool Bridge::EnsureDepth(int width, int height)
{
	const bool fresh = !depth_.d3d11 || depth_.width != width || depth_.height != height;
	if(!EnsureShared(depth_, width, height, DXGI_FORMAT_R32_FLOAT, false))
		return false;
	if(fresh || !depthCleared_)
	{
		// A video has no depth: everything sits on one plane.
		ComPtr<ID3D11RenderTargetView> view;
		if(FAILED(device11_->CreateRenderTargetView(depth_.d3d11.Get(), nullptr, &view)))
			return false;
		const float plane[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
		context11_->ClearRenderTargetView(view.Get(), plane);
		depthCleared_ = true;
	}
	return true;
}

bool Bridge::WaitFor(uint64_t value)
{
	if(lost_ || !fence12_ || fence12_->GetCompletedValue() >= value)
		return true;
	if(!event_ || FAILED(fence12_->SetEventOnCompletion(value, event_)))
		return false;
	return WaitForSingleObject(event_, 2000) == WAIT_OBJECT_0;
}

/// Development aid (DISTALINK_UP_REMOVE=<n>): the Direct3D 12 device is removed while
/// picture n goes through, to see the program carry on without the module.
unsigned RemoveAfter()
{
	static const unsigned after = [] {
		wchar_t text[16];
		size_t length = 0;
		if(_wgetenv_s(&length, text, std::size(text), L"DISTALINK_UP_REMOVE") != 0 || length == 0)
			return 0u;
		return static_cast<unsigned>(std::max(0, _wtoi(text)));
	}();
	return after;
}

void Bridge::Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
	D3D12_RESOURCE_BARRIER barrier{};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = resource;
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = from;
	barrier.Transition.StateAfter = to;
	list_->ResourceBarrier(1, &barrier);
}

bool Bridge::RunCopy(const PsrUpFrame &frame)
{
	if(frame.inWidth != frame.outWidth || frame.inHeight != frame.outHeight)
		return false;
	Transition(color_.d3d12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
	Transition(output_.d3d12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
	list_->CopyResource(output_.d3d12.Get(), color_.d3d12.Get());
	Transition(color_.d3d12.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
	Transition(output_.d3d12.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
	return true;
}

bool Bridge::Upscale(const PsrUpFrame &frame)
{
	if(lost_ || !device12_ || !frame.color || !frame.motion || !frame.output || frame.inWidth <= 0 || frame.inHeight <= 0 || frame.outWidth <= 0
			|| frame.outHeight <= 0 || (features_ & frame.technology) == 0)
		return false;
	D3D11_TEXTURE2D_DESC colorDesc{};
	frame.color->GetDesc(&colorDesc);
	D3D11_TEXTURE2D_DESC outputDesc{};
	frame.output->GetDesc(&outputDesc);
	if(outputDesc.Format != colorDesc.Format)
		return false;
	if(!EnsureShared(color_, frame.inWidth, frame.inHeight, colorDesc.Format, false)
			|| !EnsureShared(motion_, frame.inWidth, frame.inHeight, DXGI_FORMAT_R16G16_FLOAT, false) || !EnsureDepth(frame.inWidth, frame.inHeight)
			|| !EnsureShared(output_, frame.outWidth, frame.outHeight, colorDesc.Format, true))
		return false;
	// (another technology than the last picture's: the one before gives its memory back)
	if(current_ != frame.technology && current_ != 0)
		Release();
	if(frame.technology == PSR_UP_FSR && !EnsureFsr(frame))
		return false;
	if(frame.technology == PSR_UP_XESS && !EnsureXess(frame))
		return false;

	// ---- Direct3D 11: the picture and its motion in, then the signal
	const D3D11_BOX whole{ 0, 0, 0, static_cast<UINT>(frame.inWidth), static_cast<UINT>(frame.inHeight), 1 };
	context11_->CopySubresourceRegion(color_.d3d11.Get(), 0, 0, 0, 0, frame.color, 0, &whole);
	context11_->CopySubresourceRegion(motion_.d3d11.Get(), 0, 0, 0, 0, frame.motion, 0, &whole);
	const uint64_t handed = ++value_;
	context11_->Signal(fence11_.Get(), handed);
	context11_->Flush();

	// ---- Direct3D 12: wait for it, run, signal
	Slot &slot = slots_[turn_++ % 3];
	// (its memory cannot be reused while the card still runs what was recorded with it)
	if(!WaitFor(slot.value))
	{
		if(reportedFailures_++ < 3)
			LogWarn("The graphics card did not finish an earlier picture in time");
		return false;
	}
	if(FAILED(slot.allocator->Reset()) || FAILED(list_->Reset(slot.allocator.Get(), nullptr)))
		return false;
	bool recorded = false;
	if(frame.technology == PSR_UP_COPY)
		recorded = RunCopy(frame);
	else if(frame.technology == PSR_UP_FSR)
		recorded = RunFsr(frame);
	else if(frame.technology == PSR_UP_XESS)
		recorded = RunXess(frame);
	current_ = frame.technology;
	if(FAILED(list_->Close()))
		recorded = false;
	const uint64_t done = ++value_;
	slot.value = done;
	// (test: the device goes at the worst moment, between Direct3D 11's signal and its own)
	if(RemoveAfter() != 0 && ++pictures_ == RemoveAfter())
	{
		ComPtr<ID3D12Device5> removable;
		if(SUCCEEDED(device12_.As(&removable)))
			removable->RemoveDevice();
	}
	HRESULT hr = queue_->Wait(fence12_.Get(), handed);
	if(SUCCEEDED(hr) && recorded)
	{
		ID3D12CommandList *lists[] = { list_.Get() };
		queue_->ExecuteCommandLists(1, lists);
	}
	if(SUCCEEDED(hr))
		hr = queue_->Signal(fence12_.Get(), done);
	if(SUCCEEDED(hr))
		hr = device12_->GetDeviceRemovedReason();
	if(FAILED(hr))
	{
		// A Direct3D 12 device that is gone never signals: Direct3D 11 is not made to
		// wait for it, or every picture after this one would wait with it.
		lost_ = true;
		LogWarn("The Direct3D 12 device of the upscalers is gone (0x{:08x})", static_cast<unsigned>(hr));
		return false;
	}

	// ---- Direct3D 11: wait for it, then the result out
	context11_->Wait(fence11_.Get(), done);
	if(!recorded)
	{
		if(reportedFailures_++ < 3)
			LogWarn("The upscaler could not run on this picture");
		return false;
	}
	const D3D11_BOX result{ 0, 0, 0, static_cast<UINT>(frame.outWidth), static_cast<UINT>(frame.outHeight), 1 };
	context11_->CopySubresourceRegion(frame.output, 0, 0, 0, 0, output_.d3d11.Get(), 0, &result);
	return true;
}

} // namespace

// ------------------------------------------------------------------ the C table

struct PsrUpContext
{
	Bridge bridge;
};

namespace {

PsrUpContext *Create(ID3D11Device *device, ID3D11DeviceContext *deviceContext, PsrUpLogFn log, void *user)
{
	{
		std::lock_guard lock(logMutex);
		logFunction = log;
		logUser = user;
	}
	if(!device || !deviceContext)
		return nullptr;
	auto *context = new PsrUpContext;
	if(!context->bridge.Init(device, deviceContext))
	{
		delete context;
		return nullptr;
	}
	return context;
}

void Destroy(PsrUpContext *context)
{
	delete context;
}

uint32_t Features(PsrUpContext *context)
{
	return context ? context->bridge.Features() : 0;
}

const char *Name(PsrUpContext *context, uint32_t technology)
{
	return context ? context->bridge.Name(technology) : "";
}

int Upscale(PsrUpContext *context, const PsrUpFrame *frame)
{
	return context && frame && context->bridge.Upscale(*frame) ? 1 : 0;
}

void Release(PsrUpContext *context)
{
	if(context)
		context->bridge.Release();
}

constexpr char kDescription[] = "Distalink upscalers module " PSR_VERSION;

constexpr PsrUpscalersApi kApi = {
	sizeof(PsrUpscalersApi), PSR_UPSCALERS_API_VERSION, kDescription, Create, Destroy, Features, Name, Upscale, Release,
};

} // namespace

extern "C" __declspec(dllexport) const PsrUpscalersApi *PsrUpscalersGetApi(uint32_t version)
{
	return version == PSR_UPSCALERS_API_VERSION ? &kApi : nullptr;
}
