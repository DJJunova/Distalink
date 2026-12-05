#pragma once

#include "util/Json.h"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace psr {

class D3DDevice;

/// What the monitor showing the window does with colours.
struct DisplayState
{
	/// Windows drives it in HDR mode ("Use HDR" is on for that display).
	bool hdr = false;
	/// Bits per colour it receives: 8, 10 or 12.
	int bitsPerColor = 8;
	/// Brightest level it says it can show, in nits; 0 when it does not say.
	int peakNits = 0;
	/// In HDR mode, the level Windows gives SDR white ("SDR content brightness"); 0 when unknown.
	int sdrWhiteNits = 0;
	/// Pictures it shows per second; 0 when unknown.
	int refreshHz = 0;
	bool operator==(const DisplayState &) const = default;
};

/// Follows the display the window is on. Asking Windows costs a few
/// milliseconds, so Poll only asks again when something may have changed: the
/// window went to another monitor, a display mode or HDR was switched, or ten
/// seconds went by (the SDR brightness slider says nothing when moved).
class DisplayWatcher
{
public:
	DisplayWatcher() = default;
	~DisplayWatcher();
	DisplayWatcher(const DisplayWatcher &) = delete;
	DisplayWatcher &operator=(const DisplayWatcher &) = delete;

	/// Returns true when State() changed. force: ask again whatever happened.
	bool Poll(HWND window, bool force = false);
	const DisplayState &State() const { return state_; }

private:
	DisplayState state_;
	HMONITOR monitor_ = nullptr;
	void *factory_ = nullptr; // IDXGIFactory1, only used to learn that displays changed
	int64_t lastQueryMs_ = 0;
};

/// { width, height, refreshHz, hdr, bits, peakNits, scale } of the monitor showing the window.
json DisplayInfoJson(HWND window, const DisplayState &state);

struct NetworkAdapterInfo
{
	std::string name;
	std::string kind; // ethernet, wifi, other
	int linkMbps = 0;
	std::string ipv4;
	int mtu = 0;
	// Wi-Fi only (empty / 0 when Windows does not give access to them)
	std::string ssid;
	std::string band; // "2.4", "5", "6"
	int signalPct = 0;
	bool operator==(const NetworkAdapterInfo &) const = default;
};

/// Connected Ethernet and Wi-Fi adapters that have a gateway (virtual switches
/// and unplugged ports are left out).
std::vector<NetworkAdapterInfo> ListNetworkAdapters();
json NetworkAdaptersJson(const std::vector<NetworkAdapterInfo> &adapters);
/// "Ethernet 1 Gb/s", "Wi-Fi 5 GHz 866 Mb/s"
std::string DescribeLink(const NetworkAdapterInfo &adapter);

/// True when Windows files a connected network under "public": its firewall
/// then drops the answers consoles send to a broadcast search, unless the user
/// allowed the application on public networks.
bool OnPublicNetwork();

/// What the PC does differently while a stream runs, undone when it ends:
/// the display stays awake, the process gets priority and accurate timers,
/// and Wi-Fi adapters stop scanning for other networks in the background
/// (those scans cause a hitch every minute or so).
class StreamBoost
{
public:
	~StreamBoost();
	void Begin(bool keepAwake, bool highPriority, bool wifiStreamingMode);
	void End();
	bool Active() const { return active_; }

private:
	bool active_ = false;
	bool keepAwake_ = false;
	bool highPriority_ = false;
	bool timerPeriod_ = false;
	HANDLE wlan_ = nullptr;
};

/// Adds or removes the "launch when signing in to Windows" entry of the current user.
bool SetLaunchAtLogin(bool enabled);
/// At start-up, for an installed copy: the entry follows the setting and points at
/// this copy (it may have been written by a copy since moved, or not at all by an
/// upgrade), and the entry of the former name (PSRemote), whose program is gone,
/// is removed.
void SyncLaunchAtLogin(bool enabled);

} // namespace psr
