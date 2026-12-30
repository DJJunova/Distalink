#include "capture/CaptureDevices.h"

#include "capture/CaptureFormats.h"
#include "util/Log.h"
#include "util/Strings.h"

#include <windows.h>

#include <initguid.h>

#include <cfgmgr32.h>
#include <devpkey.h>
#include <dshow.h>
#include <mmdeviceapi.h>
#include <propkeydef.h>
#include <propsys.h>
// (after the ones above, which it needs)
#include <functiondiscoverykeys_devpkey.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <algorithm>

namespace psr {

namespace {

std::string Read(IPropertyBag *bag, const wchar_t *name)
{
	wil::unique_variant value;
	if(FAILED(bag->Read(name, value.addressof(), nullptr)) || value.vt != VT_BSTR || !value.bstrVal)
		return {};
	return Narrow(value.bstrVal);
}

/// "usb#vid_0fd9&pid_0082&mi_00#7&2d1ab2&0&0000", whatever the class it was found under.
std::string PlaceOf(const std::string &path)
{
	std::string place = ToLower(path);
	if(place.starts_with("\\\\?\\"))
		place.erase(0, 4);
	if(const size_t end = place.find("#{"); end != std::string::npos)
		place.erase(end);
	return place;
}

/// The box a device is in, as Windows sees it: what is plugged with one cable has one. false:
/// not known, or it is the computer itself.
bool ContainerOf(const std::string &path, GUID &container)
{
	const std::wstring link = Widen(path);
	wchar_t instance[MAX_DEVICE_ID_LEN] = {};
	ULONG size = sizeof(instance);
	DEVPROPTYPE type = 0;
	if(CM_Get_Device_Interface_PropertyW(link.c_str(), &DEVPKEY_Device_InstanceId, &type, reinterpret_cast<PBYTE>(instance), &size, 0) != CR_SUCCESS)
		return false;
	DEVINST node = 0;
	if(CM_Locate_DevNodeW(&node, instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
		return false;
	size = sizeof(container);
	if(CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ContainerId, &type, reinterpret_cast<PBYTE>(&container), &size, 0) != CR_SUCCESS || type != DEVPROP_TYPE_GUID)
		return false;
	static constexpr GUID kComputer = { 0x00000000, 0x0000, 0x0000, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF } };
	return container != kComputer && container != GUID{};
}

} // namespace

std::vector<CaptureDevice> ListCaptureDevices()
{
	std::vector<CaptureDevice> list;
	const auto devices = wil::CoCreateInstanceNoThrow<ICreateDevEnum>(CLSID_SystemDeviceEnum);
	wil::com_ptr<IEnumMoniker> each;
	// (S_FALSE: none at all, and no list)
	if(!devices || devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &each, 0) != S_OK || !each)
		return list;
	wil::com_ptr<IMoniker> moniker;
	while(each->Next(1, moniker.put(), nullptr) == S_OK)
	{
		wil::com_ptr<IPropertyBag> bag;
		if(FAILED(moniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&bag))))
			continue;
		CaptureDevice device;
		device.name = Read(bag.get(), L"FriendlyName");
		device.path = Read(bag.get(), L"DevicePath");
		wil::unique_cotaskmem_string shown;
		if(SUCCEEDED(moniker->GetDisplayName(nullptr, nullptr, &shown)) && shown)
			device.moniker = Narrow(shown.get());
		if(device.name.empty() || device.moniker.empty())
			continue;
		device.id = device.path.empty() ? ToLower(device.moniker) : PlaceOf(device.path);
		if(std::any_of(list.begin(), list.end(), [&](const CaptureDevice &other) { return other.id == device.id; }))
			continue;
		device.card = LooksLikeCaptureCard(device.name, device.path);
		list.push_back(std::move(device));
	}
	std::stable_sort(list.begin(), list.end(), [](const CaptureDevice &a, const CaptureDevice &b) { return a.card && !b.card; });
	return list;
}

const CaptureDevice *FindCaptureDevice(const std::vector<CaptureDevice> &devices, std::string_view id, std::string_view name, const std::vector<std::string> &taken)
{
	for(const CaptureDevice &device : devices)
	{
		if(device.id == id)
			return &device;
	}
	// On another port, Windows takes it for another device: the maker, the model and the name
	// are what is left to know it by.
	const std::string model = CaptureModel(id);
	if(!model.starts_with("vid_"))
		return nullptr;
	for(const CaptureDevice &device : devices)
	{
		if(device.name == name && CaptureModel(device.id) == model && std::find(taken.begin(), taken.end(), device.id) == taken.end())
			return &device;
	}
	return nullptr;
}

std::vector<CaptureSoundInput> ListCaptureSounds(const CaptureDevice &device)
{
	std::vector<CaptureSoundInput> list;
	const auto enumerator = wil::CoCreateInstanceNoThrow<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator));
	wil::com_ptr<IMMDeviceCollection> all;
	if(!enumerator || FAILED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &all)))
		return list;
	GUID box{};
	const bool boxed = !device.path.empty() && ContainerOf(device.path, box);
	UINT count = 0;
	all->GetCount(&count);
	bool found = false;
	for(UINT i = 0; i < count; i++)
	{
		wil::com_ptr<IMMDevice> endpoint;
		wil::unique_cotaskmem_string id;
		wil::com_ptr<IPropertyStore> properties;
		if(FAILED(all->Item(i, &endpoint)) || FAILED(endpoint->GetId(&id)) || FAILED(endpoint->OpenPropertyStore(STGM_READ, &properties)))
			continue;
		CaptureSoundInput input;
		input.id = Narrow(id.get());
		wil::unique_prop_variant value;
		if(SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
			input.name = Narrow(value.pwszVal);
		if(input.name.empty())
			input.name = input.id;
		if(boxed)
		{
			wil::unique_prop_variant container;
			PROPERTYKEY key;
			key.fmtid = DEVPKEY_Device_ContainerId.fmtid;
			key.pid = DEVPKEY_Device_ContainerId.pid;
			input.ofCard = SUCCEEDED(properties->GetValue(key, &container)) && container.vt == VT_CLSID && container.puuid && *container.puuid == box;
			found = found || input.ofCard;
		}
		list.push_back(std::move(input));
	}
	// (a card inside the computer is in the same box as everything else: its name tells)
	if(!found)
	{
		for(CaptureSoundInput &input : list)
			input.ofCard = SameCaptureName(device.name, input.name);
	}
	std::stable_sort(list.begin(), list.end(), [](const CaptureSoundInput &a, const CaptureSoundInput &b) { return a.ofCard && !b.ofCard; });
	return list;
}

} // namespace psr
