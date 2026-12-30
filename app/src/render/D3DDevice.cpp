#include "render/D3DDevice.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <initguid.h>

#include <d3d11.h>

#include <utility>

namespace psr {

namespace {

// DXVA decoder profiles (from dxva.h; declared here to avoid pulling that header).
DEFINE_GUID(kProfileH264VldNoFgt, 0x1b81be68, 0xa0c7, 0x11d3, 0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5);
DEFINE_GUID(kProfileHevcVldMain, 0x5b11d51b, 0x2f4c, 0x4452, 0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0);
DEFINE_GUID(kProfileHevcVldMain10, 0x107af0e0, 0xef1a, 0x4d19, 0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13);

GpuInfo DescribeAdapter(IDXGIAdapter1 *adapter)
{
	DXGI_ADAPTER_DESC1 desc{};
	adapter->GetDesc1(&desc);
	GpuInfo info;
	info.name = Narrow(desc.Description);
	info.vendorId = desc.VendorId;
	info.dedicatedBytes = desc.DedicatedVideoMemory;
	info.luid = desc.AdapterLuid;
	return info;
}

bool IsSoftwareAdapter(IDXGIAdapter1 *adapter)
{
	DXGI_ADAPTER_DESC1 desc{};
	adapter->GetDesc1(&desc);
	return (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
}

} // namespace

bool D3DDevice::RefreshAdapterNames()
{
	if(adapterListFactory_ && adapterListFactory_->IsCurrent())
		return false;

	// Keep the renderer's swap-chain factory intact when the hardware list changes.
	wil::com_ptr<IDXGIFactory2> factory = factory_;
	if(!factory || !factory->IsCurrent())
	{
		factory.reset();
		if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
			return false;
	}
	std::vector<std::string> names;
	for(UINT i = 0;; i++)
	{
		wil::com_ptr<IDXGIAdapter1> adapter;
		const HRESULT hr = factory->EnumAdapters1(i, &adapter);
		if(hr == DXGI_ERROR_NOT_FOUND)
			break;
		DXGI_ADAPTER_DESC1 description{};
		if(FAILED(hr) || FAILED(adapter->GetDesc1(&description)))
			return false;
		if(!(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
			names.push_back(Narrow(description.Description));
	}
	adapterListFactory_ = std::move(factory);
	if(names == adapterNames_)
		return false;
	adapterNames_ = std::move(names);
	return true;
}

bool D3DDevice::Create(const std::string &preferredAdapter)
{
	wil::com_ptr<IDXGIFactory2> factory;
	HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
	if(FAILED(hr))
	{
		LogError("gpu", "CreateDXGIFactory1 failed: {}", HresultText(hr));
		return false;
	}

	wil::com_ptr<IDXGIAdapter1> chosen;
	if(!preferredAdapter.empty())
	{
		for(UINT i = 0;; i++)
		{
			wil::com_ptr<IDXGIAdapter1> adapter;
			if(factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND)
				break;
			if(!IsSoftwareAdapter(adapter.get()) && DescribeAdapter(adapter.get()).name == preferredAdapter)
			{
				chosen = adapter;
				break;
			}
		}
		if(!chosen)
			LogWarn("gpu", "Graphics card '{}' not found, using the fastest one", preferredAdapter);
	}
	if(!chosen)
	{
		if(auto factory6 = factory.try_query<IDXGIFactory6>())
		{
			for(UINT i = 0;; i++)
			{
				wil::com_ptr<IDXGIAdapter1> adapter;
				if(factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))
						== DXGI_ERROR_NOT_FOUND)
					break;
				if(!IsSoftwareAdapter(adapter.get()))
				{
					chosen = adapter;
					break;
				}
			}
		}
	}
	if(!chosen)
	{
		for(UINT i = 0;; i++)
		{
			wil::com_ptr<IDXGIAdapter1> adapter;
			if(factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND)
				break;
			if(!IsSoftwareAdapter(adapter.get()))
			{
				chosen = adapter;
				break;
			}
		}
	}

	static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
	D3D_FEATURE_LEVEL level{};
	wil::com_ptr<ID3D11Device> device;
	wil::com_ptr<ID3D11DeviceContext> context;
	hr = D3D11CreateDevice(chosen.get(), chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
			static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, &level, &context);
	if(FAILED(hr))
	{
		// Some drivers refuse the video flag: rendering still works, decoding falls back to software.
		flags &= ~static_cast<UINT>(D3D11_CREATE_DEVICE_VIDEO_SUPPORT);
		hr = D3D11CreateDevice(chosen.get(), chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
				static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, &level, &context);
	}
	if(FAILED(hr))
	{
		LogError("gpu", "D3D11CreateDevice failed: {}", HresultText(hr));
		return false;
	}

	// The decoder and the renderer use this device from different threads.
	if(auto multithread = context.try_query<ID3D10Multithread>())
		multithread->SetMultithreadProtected(TRUE);

	if(!chosen)
	{
		auto dxgiDevice = device.query<IDXGIDevice>();
		wil::com_ptr<IDXGIAdapter> baseAdapter;
		dxgiDevice->GetAdapter(&baseAdapter);
		chosen = baseAdapter.query<IDXGIAdapter1>();
	}
	// The factory that enumerated the adapter is the one swap chains must come from.
	wil::com_ptr<IDXGIFactory2> adapterFactory;
	if(SUCCEEDED(chosen->GetParent(IID_PPV_ARGS(&adapterFactory))))
		factory = adapterFactory;

	factory_ = factory;
	adapter_ = chosen;
	device_ = device;
	context_ = context;
	info_ = DescribeAdapter(chosen.get());
	// (created again after a device loss, possibly on another card: what the one
	// before could do says nothing about this one)
	tearing_ = false;
	decodeH264_ = decodeHevc_ = decodeHevc10_ = false;

	if(auto factory5 = factory_.try_query<IDXGIFactory5>())
	{
		BOOL allowTearing = FALSE;
		if(SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))))
			tearing_ = allowTearing != FALSE;
	}

	LARGE_INTEGER driver{};
	if(adapter_ && SUCCEEDED(adapter_->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver)))
		info_.driver = static_cast<uint64_t>(driver.QuadPart);

	ProbeDecoders();
	LogInfo("gpu", "{} ({} MB) feature level {:#x}, tearing {}, hardware decode: H.264 {}, HEVC {}, HEVC 10-bit {}", info_.name,
			info_.dedicatedBytes / (1024 * 1024), static_cast<unsigned>(level), tearing_, decodeH264_, decodeHevc_, decodeHevc10_);
	return true;
}

void D3DDevice::ProbeDecoders()
{
	auto videoDevice = device_.try_query<ID3D11VideoDevice>();
	if(!videoDevice)
		return;
	const UINT count = videoDevice->GetVideoDecoderProfileCount();
	for(UINT i = 0; i < count; i++)
	{
		GUID profile{};
		if(FAILED(videoDevice->GetVideoDecoderProfile(i, &profile)))
			continue;
		BOOL supported = FALSE;
		if(IsEqualGUID(profile, kProfileH264VldNoFgt)
				&& SUCCEEDED(videoDevice->CheckVideoDecoderFormat(&profile, DXGI_FORMAT_NV12, &supported)) && supported)
			decodeH264_ = true;
		else if(IsEqualGUID(profile, kProfileHevcVldMain)
				&& SUCCEEDED(videoDevice->CheckVideoDecoderFormat(&profile, DXGI_FORMAT_NV12, &supported)) && supported)
			decodeHevc_ = true;
		else if(IsEqualGUID(profile, kProfileHevcVldMain10)
				&& SUCCEEDED(videoDevice->CheckVideoDecoderFormat(&profile, DXGI_FORMAT_P010, &supported)) && supported)
			decodeHevc10_ = true;
	}
}

} // namespace psr
