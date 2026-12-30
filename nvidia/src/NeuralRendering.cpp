// DLSS 5 (3D-Guided Neural Rendering) for distalink_nvidia.dll: the light, the shadows and the
// materials of a picture drawn again by a neural network of NVIDIA's, at the picture's own size.
//
// NVIDIA has not published a development kit for it: its library, nvngx_dlssnr.dll, only comes
// with the games that use it. Nothing of it is in this file, in this module or shipped with
// either: whoever has it gives it to Distalink, and it is found at run time in the folder it is
// kept in. It is started the ordinary way, by NVIDIA NGX, which decides whether it may run on
// this card, with this driver and for this program; nothing here goes round that decision. The
// names of its parameters are the ones the library itself reads.
//
// It only exists for Direct3D 12 (and Vulkan), and Distalink draws with Direct3D 11: a Direct3D
// 12 device is opened beside the other on the same card. Pictures go from one to the other
// through textures both see, and a fence both know tells each when the other has finished.
// Nothing is read back to the processor.
//
// MIT licence (nvidia/LICENSE.txt).
#include "NeuralRendering.h"

#include <windows.h>

#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <utility>

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>

using Microsoft::WRL::ComPtr;

namespace {

// Identifies Distalink to NGX when no NVIDIA-assigned id is used (as in NvidiaModule.cpp).
constexpr char kProjectId[] = "7c1f4f8e-3b0a-4d5c-9c0e-5a6b1d2e9f41";
/// The number NGX knows it by (named "Reserved18" in the published headers).
constexpr auto kNeuralRendering = static_cast<NVSDK_NGX_Feature>(18);

/// NGX's own messages. Its callback carries no user pointer, and it wants one to be given as
/// soon as it is not to write anywhere else: the destination is kept here.
std::atomic<PsrNvLogFn> ngxLog{ nullptr };
std::atomic<void *> ngxLogUser{ nullptr };

void NVSDK_CONV NgxMessage(const char *message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
	const PsrNvLogFn log = ngxLog;
	if(!log || !message)
		return;
	std::string text(message);
	while(!text.empty() && (text.back() == '\n' || text.back() == '\r'))
		text.pop_back();
	if(!text.empty())
		log(ngxLogUser, PSR_NV_LOG_DEBUG, text.c_str());
}

/// A texture both devices see.
struct Shared
{
	ComPtr<ID3D11Texture2D> d3d11;
	ComPtr<ID3D12Resource> d3d12;
	int width = 0;
	int height = 0;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

/// Development aid (DISTALINK_DLSS5_REMOVE=<n>): the Direct3D 12 device is removed while picture
/// n goes through, to see the program carry on without it.
unsigned RemoveAfter()
{
	static const unsigned after = [] {
		wchar_t text[16];
		size_t length = 0;
		if(_wgetenv_s(&length, text, std::size(text), L"DISTALINK_DLSS5_REMOVE") != 0 || length == 0)
			return 0u;
		return static_cast<unsigned>(std::max(0, _wtoi(text)));
	}();
	return after;
}

} // namespace

std::recursive_mutex &NgxTurn()
{
	static std::recursive_mutex turn;
	return turn;
}

struct PsrNvNeural
{
public:
	~PsrNvNeural() { Shutdown(); }

	bool Init(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *folder, const wchar_t *dataDir, const char *appVersion);
	bool Render(const PsrNvNeuralFrame &frame);
	/// Has the network ready for pictures of that size.
	void Prepare(int width, int height)
	{
		std::lock_guard turn(NgxTurn());
		if(EnsureNetwork(width, height))
			WaitFor(value_);
	}

	PsrNvLogFn log = nullptr;
	void *logUser = nullptr;

private:
	template <typename... Args>
	void Say(int level, std::format_string<Args...> format, Args &&...args)
	{
		if(log)
			log(logUser, level, std::format(format, std::forward<Args>(args)...).c_str());
	}

	bool OpenDevice(ID3D11Device *device, ID3D11DeviceContext *context);
	void Shutdown();
	bool EnsureShared(Shared &shared, int width, int height, DXGI_FORMAT format, bool writable);
	bool EnsureDepth(int width, int height);
	bool EnsureNetwork(int width, int height);
	/// Waits until the card has finished what was handed to it up to `value`. false: it has not
	/// after two seconds; what it may still be using is then left alone.
	bool WaitFor(uint64_t value);
	/// Opens the command list on memory the card has finished with.
	bool Begin();
	/// Hands the list to the card, after `after` has been signalled (0: at once). The value that
	/// is signalled once it has run; 0 when the device is gone.
	uint64_t Submit(uint64_t after, bool recorded);
	void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to);

	ComPtr<ID3D11Device5> device11_;
	ComPtr<ID3D11DeviceContext4> context11_;
	ComPtr<ID3D12Device> device12_;
	ComPtr<ID3D12CommandQueue> queue_;
	ComPtr<ID3D12GraphicsCommandList> list_;
	/// Three lists' worth of memory in turn: one cannot be used again before the card has
	/// finished the list that was recorded with it.
	struct Slot
	{
		ComPtr<ID3D12CommandAllocator> allocator;
		uint64_t value = 0;
	};
	Slot slots_[3];
	unsigned turn_ = 0;
	Slot *slot_ = nullptr;
	ComPtr<ID3D11Fence> fence11_;
	ComPtr<ID3D12Fence> fence12_;
	uint64_t value_ = 0;
	HANDLE event_ = nullptr;

	Shared color_, motion_, depth_, output_;
	bool depthCleared_ = false;

	// (where NGX looks for the library: it must outlive NGX)
	std::wstring folder_;
	const wchar_t *paths_[1] = { nullptr };
	bool started_ = false;
	NVSDK_NGX_Parameter *parameters_ = nullptr;
	NVSDK_NGX_Handle *network_ = nullptr;
	int width_ = 0, height_ = 0;
	bool fresh_ = false;

	/// The Direct3D 12 device is gone (the driver restarted it, the card ran out of memory):
	/// nothing more is asked of it, and nothing is waited for.
	bool lost_ = false;
	unsigned pictures_ = 0;
	int reportedFailures_ = 0;
};

bool PsrNvNeural::OpenDevice(ID3D11Device *device, ID3D11DeviceContext *context)
{
	// (ID3D11Device5 and ID3D11DeviceContext4: Windows 10 version 1703, where a texture can be
	// shared by handle without a keyed mutex and fences exist)
	if(FAILED(device->QueryInterface(IID_PPV_ARGS(&device11_))) || FAILED(context->QueryInterface(IID_PPV_ARGS(&context11_))))
	{
		Say(PSR_NV_LOG_WARNING, "DLSS 5: this version of Windows cannot share pictures between Direct3D 11 and Direct3D 12");
		return false;
	}
	ComPtr<IDXGIDevice> dxgiDevice;
	ComPtr<IDXGIAdapter> adapter;
	if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) || FAILED(dxgiDevice->GetAdapter(&adapter)))
		return false;
	// (looked for here rather than linked: nothing else in this module needs Direct3D 12)
	const HMODULE library = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	const auto create = library ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(library, "D3D12CreateDevice")) : nullptr;
	HRESULT hr = create ? create(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device12_)) : E_NOINTERFACE;
	D3D12_COMMAND_QUEUE_DESC queueDesc{};
	queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	if(SUCCEEDED(hr))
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
	if(SUCCEEDED(hr) && !(event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr)))
		hr = HRESULT_FROM_WIN32(GetLastError());
	if(FAILED(hr))
	{
		Say(PSR_NV_LOG_WARNING, "DLSS 5: Direct3D 12 could not be set up beside Direct3D 11 (0x{:08x})", static_cast<unsigned>(hr));
		return false;
	}
	return true;
}

bool PsrNvNeural::Init(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *folder, const wchar_t *dataDir, const char *appVersion)
{
	if(!OpenDevice(device, context))
		return false;
	std::error_code ec;
	std::filesystem::create_directories(dataDir, ec);
	std::lock_guard turn(NgxTurn());
	folder_ = folder;
	paths_[0] = folder_.c_str();
	NVSDK_NGX_FeatureCommonInfo info{};
	info.PathListInfo.Path = paths_;
	info.PathListInfo.Length = 1;
	info.LoggingInfo.LoggingCallback = NgxMessage;
	info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
	info.LoggingInfo.DisableOtherLoggingSinks = true;
	NVSDK_NGX_Result result = NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, appVersion, dataDir, device12_.Get(), &info);
	if(NVSDK_NGX_FAILED(result))
	{
		Say(PSR_NV_LOG_WARNING, "DLSS 5: NVIDIA NGX could not start for Direct3D 12 (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	started_ = true;
	result = NVSDK_NGX_D3D12_GetCapabilityParameters(&parameters_);
	if(NVSDK_NGX_FAILED(result) || !parameters_)
	{
		parameters_ = nullptr;
		Say(PSR_NV_LOG_WARNING, "DLSS 5: NVIDIA NGX gave no capability list (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	int available = 0;
	parameters_->Get("DLSSNR.Available", &available);
	if(!available)
	{
		int needsDriver = 0, why = 0;
		unsigned int major = 0, minor = 0;
		parameters_->Get("DLSSNR.NeedsUpdatedDriver", &needsDriver);
		parameters_->Get("DLSSNR.MinDriverVersionMajor", &major);
		parameters_->Get("DLSSNR.MinDriverVersionMinor", &minor);
		parameters_->Get("DLSSNR.FeatureInitResult", &why);
		if(needsDriver)
			Say(PSR_NV_LOG_WARNING, "DLSS 5 needs NVIDIA driver {}.{} or later", major, minor);
		else
			Say(PSR_NV_LOG_WARNING, "DLSS 5 is not available on this graphics card, or not with this library (0x{:08x})", static_cast<unsigned>(why));
		return false;
	}
	return true;
}

void PsrNvNeural::Shutdown()
{
	// (the card may still be running the last picture through the network; when it has not
	// finished after the wait, what it holds is left to it rather than freed under it)
	const bool finished = !fence12_ || value_ == 0 || WaitFor(value_);
	std::lock_guard turn(NgxTurn());
	if(!finished)
		Say(PSR_NV_LOG_WARNING, "DLSS 5: the graphics card did not finish in time, what the network holds is left to it");
	if(network_ && finished)
		NVSDK_NGX_D3D12_ReleaseFeature(network_);
	network_ = nullptr;
	if(started_ && finished)
	{
		if(parameters_)
			NVSDK_NGX_D3D12_DestroyParameters(parameters_);
		NVSDK_NGX_D3D12_Shutdown1(device12_.Get());
	}
	else if(!finished)
	{
		// (neither may its textures and its device go)
		for(Shared *shared : { &color_, &motion_, &depth_, &output_ })
			shared->d3d12.Detach();
		for(Slot &slot : slots_)
			slot.allocator.Detach();
		list_.Detach();
		device12_.Detach();
	}
	parameters_ = nullptr;
	started_ = false;
	if(event_)
		CloseHandle(event_);
	event_ = nullptr;
}

bool PsrNvNeural::WaitFor(uint64_t value)
{
	if(lost_ || !fence12_ || fence12_->GetCompletedValue() >= value)
		return true;
	if(!event_ || FAILED(fence12_->SetEventOnCompletion(value, event_)))
		return false;
	// (an earlier wait that was given up can still set the event)
	const ULONGLONG until = GetTickCount64() + 2000;
	while(fence12_->GetCompletedValue() < value)
	{
		const ULONGLONG now = GetTickCount64();
		if(now >= until)
			return false;
		WaitForSingleObject(event_, static_cast<DWORD>(until - now));
	}
	return true;
}

bool PsrNvNeural::EnsureShared(Shared &shared, int width, int height, DXGI_FORMAT format, bool writable)
{
	if(shared.d3d11 && shared.width == width && shared.height == height && shared.format == format)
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
		Say(PSR_NV_LOG_WARNING, "DLSS 5: a {}x{} picture could not be shared between Direct3D 11 and Direct3D 12 (format {}, 0x{:08x})", width, height,
				static_cast<int>(format), static_cast<unsigned>(hr));
		shared = Shared{};
		return false;
	}
	shared.width = width;
	shared.height = height;
	shared.format = format;
	return true;
}

bool PsrNvNeural::EnsureDepth(int width, int height)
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

void PsrNvNeural::Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
	D3D12_RESOURCE_BARRIER barrier{};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = resource;
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = from;
	barrier.Transition.StateAfter = to;
	list_->ResourceBarrier(1, &barrier);
}

bool PsrNvNeural::Begin()
{
	Slot &slot = slots_[turn_ % std::size(slots_)];
	if(!WaitFor(slot.value))
	{
		if(reportedFailures_++ < 3)
			Say(PSR_NV_LOG_WARNING, "DLSS 5: the graphics card did not finish an earlier picture in time");
		return false;
	}
	if(FAILED(slot.allocator->Reset()) || FAILED(list_->Reset(slot.allocator.Get(), nullptr)))
		return false;
	turn_++;
	slot_ = &slot;
	return true;
}

uint64_t PsrNvNeural::Submit(uint64_t after, bool recorded)
{
	if(FAILED(list_->Close()))
		recorded = false;
	const uint64_t done = ++value_;
	slot_->value = done;
	HRESULT hr = after != 0 ? queue_->Wait(fence12_.Get(), after) : S_OK;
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
		// A Direct3D 12 device that is gone never signals: Direct3D 11 is not made to wait
		// for it, or every picture after this one would wait with it.
		lost_ = true;
		Say(PSR_NV_LOG_WARNING, "DLSS 5: its Direct3D 12 device is gone (0x{:08x})", static_cast<unsigned>(hr));
		return 0;
	}
	return done;
}

bool PsrNvNeural::EnsureNetwork(int width, int height)
{
	if(network_ && width_ == width && height_ == height)
		return true;
	if(network_)
	{
		if(!WaitFor(value_))
			return false;
		NVSDK_NGX_D3D12_ReleaseFeature(network_);
		network_ = nullptr;
	}
	if(!Begin())
		return false;
	parameters_->Set("CreationNodeMask", 1u);
	parameters_->Set("VisibilityNodeMask", 1u);
	parameters_->Set("DLSSNR.Width", static_cast<unsigned int>(width));
	parameters_->Set("DLSSNR.Height", static_cast<unsigned int>(height));
	parameters_->Set("DLSSNR.Hint.Render.Preset", 0u); // (NVIDIA's own choice: the fastest of its networks)
	// (its video memory is given back as soon as it is released)
	parameters_->Set(NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, 1);
	const NVSDK_NGX_Result result = NVSDK_NGX_D3D12_CreateFeature(list_.Get(), kNeuralRendering, parameters_, &network_);
	const bool made = !NVSDK_NGX_FAILED(result) && network_;
	const bool handed = Submit(0, made) != 0;
	if(!made || !handed)
	{
		if(!made)
			network_ = nullptr;
		Say(PSR_NV_LOG_WARNING, "DLSS 5 could not be created for {}x{} (0x{:08x})", width, height, static_cast<unsigned>(result));
		return false;
	}
	width_ = width;
	height_ = height;
	fresh_ = true;
	Say(PSR_NV_LOG_INFO, "DLSS 5 created for {}x{}", width, height);
	return true;
}

bool PsrNvNeural::Render(const PsrNvNeuralFrame &frame)
{
	if(lost_ || !parameters_ || !frame.color || !frame.motion || !frame.output || frame.width <= 0 || frame.height <= 0)
		return false;
	D3D11_TEXTURE2D_DESC color{}, output{}, motion{};
	frame.color->GetDesc(&color);
	frame.output->GetDesc(&output);
	frame.motion->GetDesc(&motion);
	const UINT width = static_cast<UINT>(frame.width), height = static_cast<UINT>(frame.height);
	if(color.Format != output.Format || motion.Format != DXGI_FORMAT_R16G16_FLOAT || color.Width < width || color.Height < height || output.Width < width
			|| output.Height < height || motion.Width < width || motion.Height < height)
		return false;
	std::lock_guard turn(NgxTurn());
	if(!EnsureShared(color_, frame.width, frame.height, color.Format, false) || !EnsureShared(motion_, frame.width, frame.height, motion.Format, false)
			|| !EnsureShared(output_, frame.width, frame.height, color.Format, true) || !EnsureDepth(frame.width, frame.height)
			|| !EnsureNetwork(frame.width, frame.height) || !Begin())
		return false;

	// ---- Direct3D 11: the picture and its motion in, then the signal
	const D3D11_BOX whole{ 0, 0, 0, width, height, 1 };
	context11_->CopySubresourceRegion(color_.d3d11.Get(), 0, 0, 0, 0, frame.color, 0, &whole);
	context11_->CopySubresourceRegion(motion_.d3d11.Get(), 0, 0, 0, 0, frame.motion, 0, &whole);
	const uint64_t handed = ++value_;
	context11_->Signal(fence11_.Get(), handed);
	context11_->Flush();

	// ---- Direct3D 12: wait for it, run, signal
	constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	for(ID3D12Resource *input : { color_.d3d12.Get(), motion_.d3d12.Get(), depth_.d3d12.Get() })
		Transition(input, D3D12_RESOURCE_STATE_COMMON, kRead);
	Transition(output_.d3d12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	parameters_->Set("DLSSNR.Color", color_.d3d12.Get());
	parameters_->Set("DLSSNR.MVec", motion_.d3d12.Get());
	parameters_->Set("DLSSNR.Depth", depth_.d3d12.Get());
	parameters_->Set("DLSSNR.Output", output_.d3d12.Get());
	for(const char *input : { "Color", "MVec", "Depth", "Output" })
	{
		const std::string name = std::string("DLSSNR.") + input + "Subrect";
		parameters_->Set((name + "BaseX").c_str(), 0u);
		parameters_->Set((name + "BaseY").c_str(), 0u);
		parameters_->Set((name + "Width").c_str(), width);
		parameters_->Set((name + "Height").c_str(), height);
	}
	parameters_->Set("DLSSNR.MVecScaleX", 1.0f);
	parameters_->Set("DLSSNR.MVecScaleY", 1.0f);
	parameters_->Set("DLSSNR.DepthInverted", 0);
	parameters_->Set("DLSSNR.Enabled", 1);
	parameters_->Set("DLSSNR.Intensity", std::clamp(frame.intensity, 0.0f, 1.0f));
	parameters_->Set("DLSSNR.Style", std::clamp(frame.style, 0, 2));
	parameters_->Set("DLSSNR.Reset", frame.reset || fresh_ ? 1 : 0);
	const NVSDK_NGX_Result result = NVSDK_NGX_D3D12_EvaluateFeature(list_.Get(), network_, parameters_, nullptr);
	const bool recorded = !NVSDK_NGX_FAILED(result);
	for(ID3D12Resource *input : { color_.d3d12.Get(), motion_.d3d12.Get(), depth_.d3d12.Get() })
		Transition(input, kRead, D3D12_RESOURCE_STATE_COMMON);
	Transition(output_.d3d12.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
	// (test: the device goes at the worst moment, between Direct3D 11's signal and its own)
	if(RemoveAfter() != 0 && ++pictures_ == RemoveAfter())
	{
		ComPtr<ID3D12Device5> removable;
		if(SUCCEEDED(device12_.As(&removable)))
			removable->RemoveDevice();
	}
	const uint64_t done = Submit(handed, recorded);
	if(done == 0)
		return false;

	// ---- Direct3D 11: wait for it, then the result out
	context11_->Wait(fence11_.Get(), done);
	if(!recorded)
	{
		if(reportedFailures_++ < 3)
			Say(PSR_NV_LOG_WARNING, "DLSS 5 failed on a picture (0x{:08x})", static_cast<unsigned>(result));
		return false;
	}
	context11_->CopySubresourceRegion(frame.output, 0, 0, 0, 0, output_.d3d11.Get(), 0, &whole);
	fresh_ = false;
	return true;
}

namespace psr_neural {

PsrNvNeural *Create(ID3D11Device *device, ID3D11DeviceContext *context, const wchar_t *folder, const wchar_t *dataDir, const char *appVersion, int width,
		int height, PsrNvLogFn log, void *logUser)
{
	if(!device || !context || !folder || !*folder || !dataDir)
		return nullptr;
	auto *neural = new PsrNvNeural;
	neural->log = log;
	neural->logUser = logUser;
	ngxLogUser = logUser;
	ngxLog = log;
	if(!neural->Init(device, context, folder, dataDir, appVersion ? appVersion : "0"))
	{
		delete neural;
		return nullptr;
	}
	if(width > 0 && height > 0)
		neural->Prepare(width, height);
	return neural;
}

void Destroy(PsrNvNeural *neural)
{
	delete neural;
}

int Render(PsrNvNeural *neural, const PsrNvNeuralFrame *frame)
{
	return neural && frame && neural->Render(*frame) ? 1 : 0;
}

} // namespace psr_neural
