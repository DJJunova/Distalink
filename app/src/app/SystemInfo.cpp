#include <winsock2.h>
#include <ws2tcpip.h>

#include "app/SystemInfo.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <dxgi1_6.h>
#include <iphlpapi.h>
#include <mmsystem.h>
#include <netlistmgr.h>
#include <objbase.h>
#include <wil/com.h>
#include <wlanapi.h>

#include <algorithm>
#include <cstring>
#include <format>

namespace psr {

namespace {

/// The level Windows gives SDR white on an HDR display, in nits; 0 when it cannot be read.
int SdrWhiteNits(HMONITOR monitor)
{
	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	if(!GetMonitorInfoW(monitor, &info))
		return 0;

	UINT32 pathCount = 0, modeCount = 0;
	if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS || pathCount == 0)
		return 0;
	std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
	std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
	if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
		return 0;
	for(UINT32 i = 0; i < pathCount; i++)
	{
		DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
		source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
		source.header.size = sizeof(source);
		source.header.adapterId = paths[i].sourceInfo.adapterId;
		source.header.id = paths[i].sourceInfo.id;
		if(DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, info.szDevice) != 0)
			continue;
		DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
		white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
		white.header.size = sizeof(white);
		white.header.adapterId = paths[i].targetInfo.adapterId;
		white.header.id = paths[i].targetInfo.id;
		if(DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS || white.SDRWhiteLevel == 0)
			return 0;
		// Thousandths of the 80 nits reference white.
		return static_cast<int>(white.SDRWhiteLevel * 80 / 1000);
	}
	return 0;
}

int MonitorRefreshHz(HMONITOR monitor)
{
	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	DEVMODEW mode{};
	mode.dmSize = sizeof(mode);
	if(GetMonitorInfoW(monitor, &info) && EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
		return static_cast<int>(mode.dmDisplayFrequency);
	return 0;
}

DisplayState QueryDisplayState(HMONITOR monitor)
{
	DisplayState state;
	state.refreshHz = MonitorRefreshHz(monitor);
	wil::com_ptr<IDXGIFactory1> factory;
	if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
		return state;
	wil::com_ptr<IDXGIAdapter1> adapter;
	for(UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++)
	{
		wil::com_ptr<IDXGIOutput> output;
		for(UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++)
		{
			if(auto output6 = output.try_query<IDXGIOutput6>())
			{
				DXGI_OUTPUT_DESC1 desc{};
				if(SUCCEEDED(output6->GetDesc1(&desc)) && desc.Monitor == monitor)
				{
					state.hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
					state.bitsPerColor = desc.BitsPerColor > 0 ? static_cast<int>(desc.BitsPerColor) : 8;
					state.peakNits = desc.MaxLuminance > 0.0f ? static_cast<int>(desc.MaxLuminance + 0.5f) : 0;
					if(state.hdr)
						state.sdrWhiteNits = SdrWhiteNits(monitor);
					return state;
				}
			}
			output.reset();
		}
		adapter.reset();
	}
	return state;
}

struct WifiDetails
{
	std::string ssid;
	std::string band;
	int signalPct = 0;
	bool found = false;
};

/// guidText: "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}" as given by the adapter list.
WifiDetails QueryWifi(const std::string &guidText)
{
	WifiDetails details;
	HANDLE client = nullptr;
	DWORD version = 0;
	if(WlanOpenHandle(2, nullptr, &version, &client) != ERROR_SUCCESS)
		return details;

	WLAN_INTERFACE_INFO_LIST *interfaces = nullptr;
	if(WlanEnumInterfaces(client, nullptr, &interfaces) == ERROR_SUCCESS && interfaces)
	{
		for(DWORD i = 0; i < interfaces->dwNumberOfItems; i++)
		{
			const GUID &guid = interfaces->InterfaceInfo[i].InterfaceGuid;
			wchar_t text[64] = {};
			StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
			if(_stricmp(Narrow(text).c_str(), guidText.c_str()) != 0)
				continue;

			DWORD size = 0;
			WLAN_CONNECTION_ATTRIBUTES *connection = nullptr;
			// Windows only answers this when the user allows desktop apps to use
			// location; without it the adapter is still listed, just without details.
			if(WlanQueryInterface(client, &guid, wlan_intf_opcode_current_connection, nullptr, &size, reinterpret_cast<PVOID *>(&connection),
					   nullptr)
					== ERROR_SUCCESS
					&& connection)
			{
				details.found = true;
				const DOT11_SSID &ssid = connection->wlanAssociationAttributes.dot11Ssid;
				details.ssid.assign(reinterpret_cast<const char *>(ssid.ucSSID), std::min<ULONG>(ssid.uSSIDLength, DOT11_SSID_MAX_LENGTH));
				details.signalPct = static_cast<int>(connection->wlanAssociationAttributes.wlanSignalQuality);

				WLAN_BSS_LIST *bssList = nullptr;
				if(WlanGetNetworkBssList(client, &guid, nullptr, dot11_BSS_type_any, FALSE, nullptr, &bssList) == ERROR_SUCCESS && bssList)
				{
					for(DWORD b = 0; b < bssList->dwNumberOfItems; b++)
					{
						const WLAN_BSS_ENTRY &entry = bssList->wlanBssEntries[b];
						if(std::memcmp(entry.dot11Bssid, connection->wlanAssociationAttributes.dot11Bssid, sizeof(DOT11_MAC_ADDRESS)) != 0)
							continue;
						const ULONG frequencyKhz = entry.ulChCenterFrequency;
						details.band = frequencyKhz >= 5925000 ? "6" : frequencyKhz >= 4900000 ? "5" : "2.4";
						break;
					}
					WlanFreeMemory(bssList);
				}
				WlanFreeMemory(connection);
			}
			break;
		}
		WlanFreeMemory(interfaces);
	}
	WlanCloseHandle(client, nullptr);
	return details;
}

} // namespace

DisplayWatcher::~DisplayWatcher()
{
	if(factory_)
		static_cast<IDXGIFactory1 *>(factory_)->Release();
}

bool DisplayWatcher::Poll(HWND window, bool force)
{
	HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
	const int64_t now = static_cast<int64_t>(GetTickCount64());
	auto *factory = static_cast<IDXGIFactory1 *>(factory_);
	// A factory goes stale the moment a display is plugged, unplugged or changes
	// mode (HDR included): the cheap way to learn that something happened.
	const bool stale = !factory || !factory->IsCurrent();
	if(!force && !stale && monitor == monitor_ && now - lastQueryMs_ < 10000)
		return false;
	if(stale)
	{
		if(factory)
			factory->Release();
		factory_ = nullptr;
		IDXGIFactory1 *fresh = nullptr;
		if(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fresh))))
			factory_ = fresh;
	}
	monitor_ = monitor;
	lastQueryMs_ = now;
	const DisplayState state = QueryDisplayState(monitor);
	if(state == state_)
		return false;
	state_ = state;
	LogInfo("display", "Display: {}, {} bits per colour{}{}{}", state.hdr ? "HDR mode" : "SDR mode", state.bitsPerColor,
			state.peakNits > 0 ? std::format(", peak {} nits", state.peakNits) : std::string(),
			state.sdrWhiteNits > 0 ? std::format(", SDR white at {} nits", state.sdrWhiteNits) : std::string(),
			state.refreshHz > 0 ? std::format(", {} Hz", state.refreshHz) : std::string());
	return true;
}

json DisplayInfoJson(HWND window, const DisplayState &state)
{
	HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	GetMonitorInfoW(monitor, &info);

	int width = info.rcMonitor.right - info.rcMonitor.left;
	int height = info.rcMonitor.bottom - info.rcMonitor.top;
	int refresh = 60;
	DEVMODEW mode{};
	mode.dmSize = sizeof(mode);
	if(EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode))
	{
		width = static_cast<int>(mode.dmPelsWidth);
		height = static_cast<int>(mode.dmPelsHeight);
		if(mode.dmDisplayFrequency > 1)
			refresh = static_cast<int>(mode.dmDisplayFrequency);
	}
	const double scale = window ? static_cast<double>(GetDpiForWindow(window)) / 96.0 : 1.0;
	return { { "width", width }, { "height", height }, { "refreshHz", refresh }, { "hdr", state.hdr }, { "bits", state.bitsPerColor },
		{ "peakNits", state.peakNits }, { "scale", scale } };
}

std::vector<NetworkAdapterInfo> ListNetworkAdapters()
{
	std::vector<NetworkAdapterInfo> result;
	ULONG size = 32 * 1024;
	std::vector<uint8_t> buffer(size);
	const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
	ULONG status = GetAdaptersAddresses(AF_INET, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &size);
	if(status == ERROR_BUFFER_OVERFLOW)
	{
		buffer.resize(size);
		status = GetAdaptersAddresses(AF_INET, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &size);
	}
	if(status != ERROR_SUCCESS)
		return result;

	for(auto *adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()); adapter; adapter = adapter->Next)
	{
		if(adapter->OperStatus != IfOperStatusUp)
			continue;
		const bool wifi = adapter->IfType == IF_TYPE_IEEE80211;
		if(!wifi && adapter->IfType != IF_TYPE_ETHERNET_CSMACD)
			continue;
		if(!adapter->FirstGatewayAddress)
			continue;

		NetworkAdapterInfo info;
		for(auto *address = adapter->FirstUnicastAddress; address; address = address->Next)
		{
			if(!address->Address.lpSockaddr || address->Address.lpSockaddr->sa_family != AF_INET)
				continue;
			char text[INET_ADDRSTRLEN] = {};
			const auto *ipv4 = reinterpret_cast<const sockaddr_in *>(address->Address.lpSockaddr);
			if(inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text)))
				info.ipv4 = text;
			break;
		}
		if(info.ipv4.empty())
			continue;

		info.name = Narrow(adapter->FriendlyName ? adapter->FriendlyName : L"");
		info.kind = wifi ? "wifi" : "ethernet";
		const ULONG64 speed = std::min(adapter->TransmitLinkSpeed, adapter->ReceiveLinkSpeed);
		if(speed != 0 && speed != ~0ULL)
			info.linkMbps = static_cast<int>(speed / 1000000ULL);
		info.mtu = static_cast<int>(adapter->Mtu);
		if(wifi && adapter->AdapterName)
		{
			const WifiDetails details = QueryWifi(adapter->AdapterName);
			if(details.found)
			{
				info.ssid = details.ssid;
				info.band = details.band;
				info.signalPct = details.signalPct;
			}
		}
		result.push_back(std::move(info));
	}

	// Wired first: it is the one that matters for a stream.
	std::stable_sort(result.begin(), result.end(),
			[](const NetworkAdapterInfo &a, const NetworkAdapterInfo &b) { return a.kind == "ethernet" && b.kind != "ethernet"; });
	return result;
}

json NetworkAdaptersJson(const std::vector<NetworkAdapterInfo> &adapters)
{
	json list = json::array();
	for(const auto &adapter : adapters)
	{
		json item = { { "name", adapter.name }, { "kind", adapter.kind }, { "linkMbps", adapter.linkMbps }, { "ipv4", adapter.ipv4 } };
		if(adapter.kind == "wifi")
		{
			if(!adapter.ssid.empty())
				item["ssid"] = adapter.ssid;
			if(!adapter.band.empty())
				item["band"] = adapter.band;
			if(adapter.signalPct > 0)
				item["signalPct"] = adapter.signalPct;
		}
		list.push_back(std::move(item));
	}
	return list;
}

std::string DescribeLink(const NetworkAdapterInfo &adapter)
{
	std::string speed;
	if(adapter.linkMbps >= 1000)
		speed = std::format(" {:g} Gb/s", adapter.linkMbps / 1000.0);
	else if(adapter.linkMbps > 0)
		speed = std::format(" {} Mb/s", adapter.linkMbps);
	if(adapter.kind == "wifi")
		return "Wi-Fi" + (adapter.band.empty() ? std::string() : " " + adapter.band + " GHz") + speed;
	return "Ethernet" + speed;
}

bool OnPublicNetwork()
{
	wil::com_ptr<INetworkListManager> manager;
	if(FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&manager))))
		return false;
	wil::com_ptr<IEnumNetworks> networks;
	if(FAILED(manager->GetNetworks(NLM_ENUM_NETWORK_CONNECTED, &networks)) || !networks)
		return false;
	for(;;)
	{
		wil::com_ptr<INetwork> network;
		ULONG fetched = 0;
		if(networks->Next(1, &network, &fetched) != S_OK || fetched == 0 || !network)
			break;
		NLM_NETWORK_CATEGORY category = NLM_NETWORK_CATEGORY_PRIVATE;
		if(SUCCEEDED(network->GetCategory(&category)) && category == NLM_NETWORK_CATEGORY_PUBLIC)
			return true;
	}
	return false;
}

StreamBoost::~StreamBoost()
{
	End();
}

void StreamBoost::Begin(bool keepAwake, bool highPriority, bool wifiStreamingMode)
{
	End();
	active_ = true;

	// Millisecond timers: frame pacing depends on waits being accurate.
	timerPeriod_ = timeBeginPeriod(1) == TIMERR_NOERROR;

	if(keepAwake)
	{
		SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
		keepAwake_ = true;
	}
	if(highPriority)
		highPriority_ = SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS) != FALSE;

	if(wifiStreamingMode)
	{
		DWORD version = 0;
		HANDLE client = nullptr;
		if(WlanOpenHandle(2, nullptr, &version, &client) == ERROR_SUCCESS)
		{
			WLAN_INTERFACE_INFO_LIST *interfaces = nullptr;
			int configured = 0;
			if(WlanEnumInterfaces(client, nullptr, &interfaces) == ERROR_SUCCESS && interfaces)
			{
				for(DWORD i = 0; i < interfaces->dwNumberOfItems; i++)
				{
					const GUID &guid = interfaces->InterfaceInfo[i].InterfaceGuid;
					// Both settings last only as long as this handle stays open.
					BOOL streaming = TRUE;
					const DWORD first = WlanSetInterface(client, &guid, wlan_intf_opcode_media_streaming_mode, sizeof(streaming), &streaming, nullptr);
					BOOL backgroundScan = FALSE;
					const DWORD second = WlanSetInterface(client, &guid, wlan_intf_opcode_background_scan_enabled, sizeof(backgroundScan),
							&backgroundScan, nullptr);
					if(first == ERROR_SUCCESS || second == ERROR_SUCCESS)
						configured++;
				}
				WlanFreeMemory(interfaces);
			}
			if(configured > 0)
			{
				wlan_ = client;
				LogInfo("system", "Wi-Fi game mode enabled on {} adapter(s)", configured);
			}
			else
				WlanCloseHandle(client, nullptr);
		}
	}
}

void StreamBoost::End()
{
	if(!active_)
		return;
	active_ = false;
	if(wlan_)
	{
		WlanCloseHandle(wlan_, nullptr);
		wlan_ = nullptr;
	}
	if(highPriority_)
	{
		SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
		highPriority_ = false;
	}
	if(keepAwake_)
	{
		SetThreadExecutionState(ES_CONTINUOUS);
		keepAwake_ = false;
	}
	if(timerPeriod_)
	{
		timeEndPeriod(1);
		timerPeriod_ = false;
	}
}

void SyncLaunchAtLogin(bool enabled)
{
	HKEY key = nullptr;
	if(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key)
			!= ERROR_SUCCESS)
	{
		if(enabled)
			SetLaunchAtLogin(true);
		return;
	}
	auto read = [&](const wchar_t *name, std::wstring &out) {
		DWORD type = 0;
		DWORD bytes = 0;
		if(RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS || type != REG_SZ || bytes == 0)
			return false;
		std::wstring value(bytes / sizeof(wchar_t) + 1, L'\0');
		if(RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE *>(value.data()), &bytes) != ERROR_SUCCESS)
			return false;
		value.resize(wcsnlen(value.c_str(), value.size()));
		out = value;
		return true;
	};
	// PSRemote (up to version 0.2) wrote its own entry: its program was removed when
	// Distalink replaced it, and Windows would try to start it at every sign-in.
	std::wstring legacy;
	if(read(L"PSRemote", legacy))
	{
		std::wstring program = legacy;
		if(!program.empty() && program.front() == L'"')
		{
			const size_t close = program.find(L'"', 1);
			program = program.substr(1, close == std::wstring::npos ? std::wstring::npos : close - 1);
		}
		std::error_code ec;
		if(!std::filesystem::exists(std::filesystem::path(program), ec))
			RegDeleteValueW(key, L"PSRemote");
	}
	std::wstring current;
	const bool present = read(L"Distalink", current);
	RegCloseKey(key);

	if(!enabled)
	{
		if(present)
			SetLaunchAtLogin(false);
		return;
	}
	wchar_t module[32768];
	const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
	const std::wstring wanted = L"\"" + std::wstring(module, length) + L"\"";
	if(!present || _wcsicmp(current.c_str(), wanted.c_str()) != 0)
		SetLaunchAtLogin(true);
}

bool SetLaunchAtLogin(bool enabled)
{
	HKEY key = nullptr;
	if(RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
			   nullptr)
			!= ERROR_SUCCESS)
		return false;
	LSTATUS status;
	if(enabled)
	{
		wchar_t module[32768];
		const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
		const std::wstring command = L"\"" + std::wstring(module, length) + L"\"";
		status = RegSetValueExW(key, L"Distalink", 0, REG_SZ, reinterpret_cast<const BYTE *>(command.c_str()),
				static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
	}
	else
	{
		status = RegDeleteValueW(key, L"Distalink");
		if(status == ERROR_FILE_NOT_FOUND)
			status = ERROR_SUCCESS;
	}
	RegCloseKey(key);
	return status == ERROR_SUCCESS;
}

} // namespace psr
