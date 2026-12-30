#pragma once

#include <windows.h>

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wil/com.h>

#include <mutex>
#include <string>
#include <vector>

namespace psr {

struct GpuInfo
{
	std::string name;
	uint32_t vendorId = 0;
	uint64_t dedicatedBytes = 0;
	uint64_t driver = 0; // the version of its driver, four numbers of 16 bits
	LUID luid{};

	bool Nvidia() const { return vendorId == 0x10DE; }
	bool Amd() const { return vendorId == 0x1002 || vendorId == 0x1022; }
	bool Intel() const { return vendorId == 0x8086; }
	const char *VendorName() const { return Nvidia() ? "nvidia" : Amd() ? "amd" : Intel() ? "intel" : "other"; }
};

/// The Direct3D 11 device shared by the hardware decoder and the renderer.
/// The decoder (FFmpeg, on the network thread) and the renderer (render thread)
/// both use the immediate context, so every use of it happens under Lock().
class D3DDevice
{
public:
	/// preferredAdapter: adapter description to use, empty for the fastest GPU.
	bool Create(const std::string &preferredAdapter);

	ID3D11Device *Device() const { return device_.get(); }
	ID3D11DeviceContext *Context() const { return context_.get(); }
	IDXGIFactory2 *Factory() const { return factory_.get(); }
	IDXGIAdapter1 *Adapter() const { return adapter_.get(); }
	const GpuInfo &Info() const { return info_; }
	std::recursive_mutex &Lock() { return lock_; }
	bool TearingSupported() const { return tearing_; }

	/// Can this GPU decode the given codec in hardware?
	bool CanDecodeH264() const { return decodeH264_; }
	bool CanDecodeHevc() const { return decodeHevc_; }
	bool CanDecodeHevc10() const { return decodeHevc10_; }

	// Main thread only. DXGI invalidates the factory when adapters are added or removed.
	bool RefreshAdapterNames();
	const std::vector<std::string> &AdapterNames() const { return adapterNames_; }

private:
	void ProbeDecoders();

	wil::com_ptr<IDXGIFactory2> factory_;
	wil::com_ptr<IDXGIFactory2> adapterListFactory_;
	std::vector<std::string> adapterNames_;
	wil::com_ptr<IDXGIAdapter1> adapter_;
	wil::com_ptr<ID3D11Device> device_;
	wil::com_ptr<ID3D11DeviceContext> context_;
	GpuInfo info_;
	std::recursive_mutex lock_;
	bool tearing_ = false;
	bool decodeH264_ = false;
	bool decodeHevc_ = false;
	bool decodeHevc10_ = false;
};

} // namespace psr
