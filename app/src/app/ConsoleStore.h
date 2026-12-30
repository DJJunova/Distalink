#pragma once

#include "psr_core.h"
#include "util/Json.h"
#include "xbox/XboxApi.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace psr {

enum class ConsoleStatus { Unknown, Ready, Standby, Offline };

struct SessionSummary
{
	bool valid = false;
	int64_t startedAtMs = 0;
	int durationSec = 0;
	std::string profileName;
	double avgLatencyMs = 0;
	double lossPct = 0;
	double avgBitrateMbps = 0;
};

/// What is asked of a capture card.
struct CaptureOptions
{
	/// Which one (see CaptureDevice::id), and what Windows calls it.
	std::string device;
	std::string deviceName;
	/// Its format (see CaptureFormat::Id), empty: the best one for playing.
	std::string format;
	/// Where its sound comes from: empty, its own; "none"; or the id of a sound input.
	std::string sound;
	/// Its colours, when what it says of them is wrong: "auto", "limited", "full"; "auto",
	/// "601", "709", "2020".
	std::string range = "auto";
	std::string matrix = "auto";
	bool operator==(const CaptureOptions &) const = default;
};

struct ConsoleEntry
{
	/// MAC address as 12 lowercase hex digits; "manual-<host>" until a console
	/// typed in by hand has answered once.
	std::string id;
	std::string name;
	bool customName = false;
	/// The name the console gives itself (discovery, pairing), whatever the user
	/// calls it here: PlayStation Network lists consoles under that one.
	std::string hostName;
	bool ps5 = true;
	int target = PSR_TARGET_PS5_1;
	std::string host;
	bool manual = false;
	bool registered = false;
	std::array<char, 16> registKey{};
	std::array<uint8_t, 16> morning{};
	std::string firmware;
	std::string defaultProfileId;
	bool pinned = false;
	/// Set aside by the user (a neighbour's or a flatmate's console): kept out of
	/// the lists, remembered so it does not come back at the next discovery.
	bool hidden = false;
	int64_t lastSeenMs = 0;
	SessionSummary lastSession;
	/// 64 hex digits when the console is linked through PSN (internet play).
	std::string psnDeviceUid;
	/// The passcode the console asks for when its user signs in, when the user gave
	/// it at pairing: it answers the console's first request by itself.
	std::string loginPin;
	/// An Xbox of the signed-in Microsoft account (id "xbox-<serverId>"): reached
	/// through Microsoft's streaming servers, no pairing, no address.
	bool xbox = false;
	std::string xboxServerId;
	/// "XboxSeriesX", "XboxOne"...
	std::string xboxType;
	/// Remote play is turned off in the console's settings.
	bool xboxStreamingOff = false;
	/// A capture card of this PC (id "capture-..."), for the console plugged into it: no
	/// pairing, no address, nothing but its picture and its sound.
	bool capture = false;
	CaptureOptions card;

	// ---- not saved
	ConsoleStatus status = ConsoleStatus::Unknown;
	std::string runningAppName;
	std::string runningAppTitleId;
	bool seenOnLan = false;
	bool seenByHost = false;
	/// The pretend console of development runs: never written to the file.
	bool transient = false;
	/// The pairing keys (and login passcode) as saved, when Windows could not
	/// decrypt them at start-up: written back as they are, so a passing failure (or
	/// a profile restored later) does not lose the pairing for good.
	std::string unreadableAuth;
	std::string unreadablePin;

	bool Placeholder() const { return id.rfind("manual-", 0) == 0; }
	bool Persistent() const { return registered || manual || hidden || xbox || capture || !unreadableAuth.empty(); }
	/// Its state is what the local network says of it.
	bool OnNetwork() const { return !xbox && !capture; }
	std::string RegistKeyText() const;
};

/// The consoles the application knows: paired ones (saved, with their keys
/// encrypted for the current Windows user) and the ones currently answering on
/// the network. Main thread only.
class ConsoleStore
{
public:
	void Load(const std::filesystem::path &file);
	/// force: also during the wait that follows a failed write (when closing).
	void Flush(bool force = false);
	void MarkDirty() { dirty_ = true; }
	/// The list is there and could not be read: nothing is written over it this run.
	bool ReadFailed() const { return readFailed_; }

	std::vector<ConsoleEntry> &All() { return consoles_; }
	ConsoleEntry *Find(std::string_view id);
	ConsoleEntry *FindByHost(std::string_view host);

	/// hosts is the complete list currently answering broadcast discovery.
	/// Returns true when something the interface shows has changed.
	bool ApplyLanDiscovery(const std::vector<psr_host_info> &hosts);
	/// Result of asking one known address directly (null: it stopped answering).
	bool ApplyHostDiscovery(const std::string &manualHost, const psr_host_info *host);
	/// Saved consoles that nothing has confirmed since start-up become "offline".
	bool MarkUnseenOffline();

	/// Adds (or returns) the entry for an address typed by the user.
	ConsoleEntry &AddManual(const std::string &host);
	bool Remove(const std::string &id);
	/// The Xbox consoles of the signed-in account, as Xbox Live lists them now (the
	/// ones it no longer lists leave). Returns true when something shown changed.
	bool ApplyXboxConsoles(const std::vector<XboxConsoleInfo> &list);
	/// Signed out of the Microsoft account: its consoles leave the list.
	bool RemoveXboxConsoles();
	/// Adds (or returns) the entry of a capture card.
	ConsoleEntry &AddCapture(const std::string &device, const std::string &name);
	/// Stores the result of a successful pairing. Returns the console's id.
	std::string ApplyRegistration(const psr_registered_host &registered, const std::string &host, bool ps5);

	json ToJson() const;

	static std::string NormaliseId(std::string_view id);

private:
	bool UpdateFromHost(ConsoleEntry &console, const psr_host_info &host, bool viaLan);
	void DropStale();

	std::filesystem::path file_;
	std::vector<ConsoleEntry> consoles_;
	bool dirty_ = false;
	bool readFailed_ = false;
	/// After a failed write: when the next one is tried (SteadyMs), and how many
	/// failed in a row (the wait doubles, up to a minute).
	int64_t retryAtMs_ = 0;
	int failedWrites_ = 0;
};

const char *ConsoleStatusName(ConsoleStatus status);

} // namespace psr
