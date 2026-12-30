#include "app/ConsoleStore.h"

#include "util/Files.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <format>

namespace psr {

namespace {

int64_t NowMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

/// "12000000" -> "12.00"
std::string FormatFirmware(const char *raw)
{
	std::string text = raw ? raw : "";
	if(text.size() >= 4 && std::all_of(text.begin(), text.begin() + 4, [](unsigned char c) { return std::isdigit(c); }))
		return std::format("{}.{}", std::stoi(text.substr(0, 2)), text.substr(2, 2));
	return text;
}

ConsoleStatus StatusFromHost(const psr_host_info &host)
{
	switch(host.state)
	{
		case PSR_HOST_STATE_READY:
			return ConsoleStatus::Ready;
		case PSR_HOST_STATE_STANDBY:
			return ConsoleStatus::Standby;
		default:
			return ConsoleStatus::Unknown;
	}
}

} // namespace

const char *ConsoleStatusName(ConsoleStatus status)
{
	switch(status)
	{
		case ConsoleStatus::Ready:
			return "ready";
		case ConsoleStatus::Standby:
			return "standby";
		case ConsoleStatus::Offline:
			return "offline";
		default:
			return "unknown";
	}
}

std::string ConsoleEntry::RegistKeyText() const
{
	size_t length = 0;
	while(length < registKey.size() && registKey[length] != '\0')
		length++;
	return std::string(registKey.data(), length);
}

std::string ConsoleStore::NormaliseId(std::string_view id)
{
	std::string out;
	out.reserve(id.size());
	for(unsigned char c : id)
	{
		if(std::isxdigit(c))
			out.push_back(static_cast<char>(std::tolower(c)));
	}
	return out;
}

void ConsoleStore::Load(const std::filesystem::path &file)
{
	file_ = file;
	consoles_.clear();
	readFailed_ = false;
	std::string text;
	switch(ReadFileTextChecked(file_, text))
	{
		case FileRead::Missing:
			return;
		case FileRead::Failed:
			// The pairing keys are in there: an empty list written over it would lose
			// them all. Nothing is saved this run.
			LogError("consoles", "consoles.json exists but cannot be read; the list is empty and nothing is saved this time");
			readFailed_ = true;
			return;
		case FileRead::Ok:
			break;
	}
	json document = json::parse(text, nullptr, false);
	if(document.is_discarded() || !document.is_object() || !document.contains("consoles") || !document["consoles"].is_array())
	{
		// Set aside rather than written over: it may still be repaired by hand.
		std::error_code ec;
		std::filesystem::path broken = file_;
		broken += L".broken";
		std::filesystem::rename(file_, broken, ec);
		if(ec)
		{
			// Not set aside: not written over either (the pairing keys may be in it).
			LogError("consoles", "consoles.json is unreadable and could not be set aside ({}); the list is empty and nothing is saved this time",
					ec.message());
			readFailed_ = true;
			return;
		}
		LogWarn("consoles", "consoles.json was unreadable and has been set aside; starting with an empty list");
		return;
	}
	for(const auto &item : document["consoles"])
	{
		ConsoleEntry console;
		console.id = JsonString(item, "id");
		if(console.id.empty())
			continue;
		console.name = JsonString(item, "name");
		console.customName = JsonValue<bool>(item, "customName", false);
		console.hostName = JsonString(item, "hostName");
		if(console.hostName.empty() && !console.customName)
			console.hostName = console.name;
		console.ps5 = JsonValue<bool>(item, "ps5", true);
		console.target = JsonValue<int>(item, "target", console.ps5 ? PSR_TARGET_PS5_1 : PSR_TARGET_PS4_10);
		console.host = JsonString(item, "host");
		console.manual = JsonValue<bool>(item, "manual", false);
		console.firmware = JsonString(item, "firmware");
		console.defaultProfileId = JsonString(item, "defaultProfileId");
		console.pinned = JsonValue<bool>(item, "pinned", false);
		console.hidden = JsonValue<bool>(item, "hidden", false);
		console.lastSeenMs = JsonValue<int64_t>(item, "lastSeen", 0);
		console.psnDeviceUid = JsonString(item, "psnDeviceUid");
		console.xbox = JsonValue<bool>(item, "xbox", false);
		if(console.xbox)
		{
			console.xboxServerId = JsonString(item, "xboxServerId");
			console.xboxType = JsonString(item, "xboxType");
			// (no keys: the account is the pairing)
			console.registered = true;
			console.ps5 = false;
		}
		if(item.contains("capture") && item["capture"].is_object())
		{
			const json &card = item["capture"];
			console.capture = true;
			console.registered = true; // (nothing to pair)
			console.ps5 = false;
			console.card.device = JsonString(card, "device");
			console.card.deviceName = JsonString(card, "deviceName");
			console.card.format = JsonString(card, "format");
			console.card.sound = JsonString(card, "sound");
			console.card.range = JsonString(card, "range", "auto");
			console.card.matrix = JsonString(card, "matrix", "auto");
		}

		const std::string auth = JsonString(item, "auth");
		if(!auth.empty())
		{
			std::vector<uint8_t> secret;
			if(UnprotectFromBase64(auth, secret) && secret.size() == 32)
			{
				std::memcpy(console.registKey.data(), secret.data(), 16);
				std::memcpy(console.morning.data(), secret.data() + 16, 16);
				console.registered = true;
			}
			else
			{
				LogWarn("consoles", "The pairing keys of '{}' cannot be read on this Windows account; pair it again", console.name);
				console.unreadableAuth = auth;
			}
		}
		const std::string pin = JsonString(item, "pin");
		if(!pin.empty())
		{
			std::vector<uint8_t> secret;
			if(UnprotectFromBase64(pin, secret) && !secret.empty() && secret.size() <= 8)
				console.loginPin.assign(secret.begin(), secret.end());
			else
				console.unreadablePin = pin;
		}

		if(item.contains("lastSession") && item["lastSession"].is_object())
		{
			const auto &session = item["lastSession"];
			console.lastSession.valid = true;
			console.lastSession.startedAtMs = JsonValue<int64_t>(session, "startedAt", 0);
			console.lastSession.durationSec = JsonValue<int>(session, "durationSec", 0);
			console.lastSession.profileName = JsonString(session, "profileName");
			console.lastSession.avgLatencyMs = JsonValue<double>(session, "avgLatencyMs", 0.0);
			console.lastSession.lossPct = JsonValue<double>(session, "lossPct", 0.0);
			console.lastSession.avgBitrateMbps = JsonValue<double>(session, "avgBitrateMbps", 0.0);
		}
		// Not known yet: discovery says within a few seconds (see MarkUnseenOffline).
		console.status = ConsoleStatus::Unknown;
		consoles_.push_back(std::move(console));
	}
}

bool ConsoleStore::MarkUnseenOffline()
{
	bool changed = false;
	for(auto &console : consoles_)
	{
		// (an Xbox's state comes from Xbox Live, a capture card's from Windows)
		if(console.status == ConsoleStatus::Unknown && !console.seenOnLan && !console.seenByHost && !console.Placeholder() && console.OnNetwork())
		{
			console.status = ConsoleStatus::Offline;
			changed = true;
		}
	}
	return changed;
}

void ConsoleStore::Flush(bool force)
{
	if(!dirty_ || readFailed_)
		return;
	// (as for the settings: a held file is tried again later, not every second)
	if(!force && retryAtMs_ != 0 && SteadyMs() < retryAtMs_)
		return;
	json list = json::array();
	for(const auto &console : consoles_)
	{
		if(!console.Persistent() || console.transient)
			continue;
		json item = { { "id", console.id }, { "name", console.name }, { "customName", console.customName }, { "hostName", console.hostName },
			{ "ps5", console.ps5 },
			{ "target", console.target }, { "host", console.host }, { "manual", console.manual }, { "firmware", console.firmware },
			{ "defaultProfileId", console.defaultProfileId }, { "pinned", console.pinned }, { "hidden", console.hidden },
			{ "lastSeen", console.lastSeenMs }, { "psnDeviceUid", console.psnDeviceUid } };
		if(console.xbox)
		{
			item["xbox"] = true;
			item["xboxServerId"] = console.xboxServerId;
			item["xboxType"] = console.xboxType;
		}
		else if(console.capture)
		{
			item["capture"] = { { "device", console.card.device }, { "deviceName", console.card.deviceName }, { "format", console.card.format },
				{ "sound", console.card.sound }, { "range", console.card.range }, { "matrix", console.card.matrix } };
		}
		else if(console.registered)
		{
			uint8_t secret[32];
			std::memcpy(secret, console.registKey.data(), 16);
			std::memcpy(secret + 16, console.morning.data(), 16);
			item["auth"] = ProtectToBase64(secret, sizeof(secret));
			// Windows could not protect the keys just now: writing the file without them
			// would turn this console into an unpaired one at the next launch. The file
			// on disk still has them; try again at the next flush.
			if(item["auth"].get<std::string>().empty())
			{
				LogWarn("consoles", "The pairing keys could not be protected; the list is not saved this time");
				return;
			}
		}
		else if(!console.unreadableAuth.empty())
			item["auth"] = console.unreadableAuth;
		if(!console.loginPin.empty())
		{
			const std::string pin = ProtectToBase64(reinterpret_cast<const uint8_t *>(console.loginPin.data()), console.loginPin.size());
			if(!pin.empty())
				item["pin"] = pin;
		}
		else if(!console.unreadablePin.empty() && !console.registered)
			item["pin"] = console.unreadablePin;
		if(console.lastSession.valid)
		{
			item["lastSession"] = { { "startedAt", console.lastSession.startedAtMs }, { "durationSec", console.lastSession.durationSec },
				{ "profileName", console.lastSession.profileName }, { "avgLatencyMs", console.lastSession.avgLatencyMs },
				{ "lossPct", console.lastSession.lossPct }, { "avgBitrateMbps", console.lastSession.avgBitrateMbps } };
		}
		list.push_back(std::move(item));
	}
	json document = { { "version", 1 }, { "consoles", std::move(list) } };
	if(WriteFileAtomic(file_, document.dump(2, ' ', false, json::error_handler_t::replace)))
	{
		dirty_ = false;
		retryAtMs_ = 0;
		failedWrites_ = 0;
	}
	else
	{
		failedWrites_ = std::min(failedWrites_ + 1, 6);
		retryAtMs_ = SteadyMs() + (1000LL << failedWrites_);
	}
}

ConsoleEntry *ConsoleStore::Find(std::string_view id)
{
	for(auto &console : consoles_)
	{
		if(console.id == id)
			return &console;
	}
	return nullptr;
}

ConsoleEntry *ConsoleStore::FindByHost(std::string_view host)
{
	for(auto &console : consoles_)
	{
		if(!console.host.empty() && console.host == host)
			return &console;
	}
	return nullptr;
}

bool ConsoleStore::UpdateFromHost(ConsoleEntry &console, const psr_host_info &host, bool viaLan)
{
	bool changed = false;
	auto assign = [&changed](auto &field, const auto &value) {
		if(field != value)
		{
			field = value;
			changed = true;
		}
	};

	const ConsoleStatus status = StatusFromHost(host);
	assign(console.status, status);
	assign(console.ps5, host.is_ps5 != 0);
	if(host.target != PSR_TARGET_PS4_UNKNOWN && host.target != PSR_TARGET_PS5_UNKNOWN)
		assign(console.target, static_cast<int>(host.target));
	assign(console.firmware, FormatFirmware(host.system_version));
	assign(console.runningAppName, std::string(host.running_app_name));
	assign(console.runningAppTitleId, std::string(host.running_app_titleid));
	if(host.name[0] != '\0')
	{
		if(console.hostName != host.name)
		{
			console.hostName = host.name;
			if(console.Persistent())
				dirty_ = true;
		}
		if(!console.customName)
			assign(console.name, std::string(host.name));
	}
	// A console found by broadcast keeps its real address up to date; one the
	// user typed (a host name, maybe a public address) keeps what was typed.
	if(viaLan && !console.manual && host.addr[0] != '\0')
	{
		if(console.host != host.addr)
		{
			console.host = host.addr;
			changed = true;
			if(console.Persistent())
				dirty_ = true;
		}
	}
	console.lastSeenMs = NowMs();
	return changed;
}

bool ConsoleStore::ApplyLanDiscovery(const std::vector<psr_host_info> &hosts)
{
	bool changed = false;
	for(auto &console : consoles_)
		console.seenOnLan = false;

	for(const auto &host : hosts)
	{
		const std::string id = NormaliseId(host.id);
		if(id.size() != 12)
			continue;
		ConsoleEntry *console = Find(id);
		if(!console)
		{
			ConsoleEntry created;
			created.id = id;
			created.name = host.name[0] ? host.name : (host.is_ps5 ? "PS5" : "PS4");
			created.host = host.addr;
			consoles_.push_back(std::move(created));
			console = &consoles_.back();
			changed = true;
		}
		console->seenOnLan = true;
		if(UpdateFromHost(*console, host, true))
			changed = true;
	}

	for(auto &console : consoles_)
	{
		if(!console.seenOnLan && !console.seenByHost && console.status != ConsoleStatus::Offline && !console.Placeholder() && console.OnNetwork())
		{
			console.status = ConsoleStatus::Offline;
			console.runningAppName.clear();
			console.runningAppTitleId.clear();
			changed = true;
		}
	}

	const size_t before = consoles_.size();
	DropStale();
	return changed || consoles_.size() != before;
}

bool ConsoleStore::ApplyHostDiscovery(const std::string &manualHost, const psr_host_info *host)
{
	bool changed = false;
	ConsoleEntry *console = FindByHost(manualHost);

	if(!host)
	{
		if(console && console->seenByHost)
		{
			console->seenByHost = false;
			if(!console->seenOnLan && console->status != ConsoleStatus::Offline && !console->Placeholder())
			{
				console->status = ConsoleStatus::Offline;
				console->runningAppName.clear();
				console->runningAppTitleId.clear();
				changed = true;
			}
		}
		return changed;
	}

	const std::string id = NormaliseId(host->id);
	if(id.size() != 12)
		return false;

	ConsoleEntry *known = Find(id);
	if(known && console && known != console && console->Placeholder())
	{
		// The typed address belongs to a console we already know: merge.
		known->host = manualHost;
		known->manual = true;
		const std::string placeholderId = console->id;
		consoles_.erase(std::remove_if(consoles_.begin(), consoles_.end(),
								[&](const ConsoleEntry &entry) { return entry.id == placeholderId; }),
				consoles_.end());
		console = Find(id);
		changed = true;
		dirty_ = true;
	}
	else if(console && console->Placeholder())
	{
		console->id = id;
		changed = true;
		dirty_ = true;
	}
	else if(known)
		console = known;
	else if(console && console->id != id)
	{
		// Another console answers at the address saved for this one (the router gave
		// it that address): it is not the saved console, whose state, name and model
		// must not become the stranger's. Local discovery lists the stranger itself.
		if(console->seenByHost)
		{
			console->seenByHost = false;
			if(!console->seenOnLan && console->status != ConsoleStatus::Offline)
			{
				console->status = ConsoleStatus::Offline;
				console->runningAppName.clear();
				console->runningAppTitleId.clear();
				changed = true;
			}
		}
		return changed;
	}

	if(!console)
		return changed;
	console->seenByHost = true;
	if(UpdateFromHost(*console, *host, false))
		changed = true;
	return changed;
}

ConsoleEntry &ConsoleStore::AddManual(const std::string &host)
{
	if(ConsoleEntry *existing = FindByHost(host))
	{
		if(!existing->manual)
		{
			existing->manual = true;
			dirty_ = true;
		}
		return *existing;
	}
	ConsoleEntry created;
	created.id = "manual-" + host;
	created.name = host;
	created.host = host;
	created.manual = true;
	created.status = ConsoleStatus::Unknown;
	consoles_.push_back(std::move(created));
	dirty_ = true;
	return consoles_.back();
}

bool ConsoleStore::Remove(const std::string &id)
{
	const size_t before = consoles_.size();
	consoles_.erase(std::remove_if(consoles_.begin(), consoles_.end(), [&](const ConsoleEntry &entry) { return entry.id == id; }),
			consoles_.end());
	if(consoles_.size() == before)
		return false;
	dirty_ = true;
	return true;
}

std::string ConsoleStore::ApplyRegistration(const psr_registered_host &registered, const std::string &host, bool ps5)
{
	const std::string id = HexEncode(registered.server_mac, sizeof(registered.server_mac));
	ConsoleEntry *console = Find(id);
	if(!console)
	{
		// Paired by address before discovery reported it: reuse the placeholder if any.
		console = FindByHost(host);
		if(console && console->Placeholder())
			console->id = id;
		else if(console && console->id != id)
			console = nullptr;
	}
	if(!console)
	{
		ConsoleEntry created;
		created.id = id;
		created.host = host;
		consoles_.push_back(std::move(created));
		console = &consoles_.back();
	}
	console->registered = true;
	console->ps5 = ps5;
	if(registered.target != PSR_TARGET_PS4_UNKNOWN && registered.target != PSR_TARGET_PS5_UNKNOWN)
		console->target = registered.target;
	std::memcpy(console->registKey.data(), registered.rp_regist_key, 16);
	std::memcpy(console->morning.data(), registered.rp_key, 16);
	if(!console->customName)
	{
		char nickname[sizeof(registered.server_nickname) + 1] = {};
		std::memcpy(nickname, registered.server_nickname, sizeof(registered.server_nickname));
		if(nickname[0])
			console->name = nickname;
		else if(console->name.empty())
			console->name = ps5 ? "PS5" : "PS4";
	}
	{
		char nickname[sizeof(registered.server_nickname) + 1] = {};
		std::memcpy(nickname, registered.server_nickname, sizeof(registered.server_nickname));
		if(nickname[0])
			console->hostName = nickname;
	}
	if(console->host.empty())
		console->host = host;
	dirty_ = true;
	return console->id;
}

bool ConsoleStore::ApplyXboxConsoles(const std::vector<XboxConsoleInfo> &list)
{
	bool changed = false;
	for(const XboxConsoleInfo &info : list)
	{
		const std::string id = "xbox-" + info.serverId;
		ConsoleEntry *console = Find(id);
		if(!console)
		{
			ConsoleEntry entry;
			entry.id = id;
			entry.xbox = true;
			entry.registered = true;
			entry.ps5 = false;
			entry.xboxServerId = info.serverId;
			consoles_.push_back(std::move(entry));
			console = &consoles_.back();
			dirty_ = true;
			changed = true;
		}
		const ConsoleStatus status = info.powerState == "On" ? ConsoleStatus::Ready
				: info.powerState == "ConnectedStandby"     ? ConsoleStatus::Standby
				: info.powerState == "Off"                  ? ConsoleStatus::Offline
															: ConsoleStatus::Unknown;
		const std::string name = info.name.empty() ? XboxApi::ModelName(info.consoleType) : info.name;
		if(console->status != status || console->xboxType != info.consoleType || console->xboxStreamingOff != !info.streamingEnabled
				|| (!console->customName && console->name != name))
		{
			changed = true;
			if(console->xboxType != info.consoleType || (!console->customName && console->name != name))
				dirty_ = true;
		}
		console->status = status;
		console->xboxType = info.consoleType;
		console->xboxStreamingOff = !info.streamingEnabled;
		console->hostName = name;
		if(!console->customName)
			console->name = name;
		if(status == ConsoleStatus::Ready || status == ConsoleStatus::Standby)
			console->lastSeenMs = EpochMs();
	}
	// The account no longer has these.
	const size_t before = consoles_.size();
	consoles_.erase(std::remove_if(consoles_.begin(), consoles_.end(),
							[&](const ConsoleEntry &entry) {
								return entry.xbox
									&& std::none_of(list.begin(), list.end(), [&](const XboxConsoleInfo &info) { return "xbox-" + info.serverId == entry.id; });
							}),
			consoles_.end());
	if(consoles_.size() != before)
	{
		dirty_ = true;
		changed = true;
	}
	return changed;
}

bool ConsoleStore::RemoveXboxConsoles()
{
	const size_t before = consoles_.size();
	consoles_.erase(std::remove_if(consoles_.begin(), consoles_.end(), [](const ConsoleEntry &entry) { return entry.xbox; }), consoles_.end());
	if(consoles_.size() == before)
		return false;
	dirty_ = true;
	return true;
}

ConsoleEntry &ConsoleStore::AddCapture(const std::string &device, const std::string &name)
{
	for(auto &console : consoles_)
	{
		if(console.capture && console.card.device == device)
			return console;
	}
	ConsoleEntry entry;
	// (the device's own name for itself is long, and says which USB port it was on: not an id to show)
	uint64_t hash = 14695981039346656037ull;
	for(unsigned char c : device)
		hash = (hash ^ c) * 1099511628211ull;
	entry.id = std::format("capture-{:012x}", hash & 0xFFFFFFFFFFFFull);
	entry.name = name;
	entry.hostName = name;
	entry.capture = true;
	entry.registered = true;
	entry.ps5 = false;
	entry.card.device = device;
	entry.card.deviceName = name;
	entry.status = ConsoleStatus::Ready;
	entry.lastSeenMs = EpochMs();
	// (one that was moved to another port can have left its number to another of the same model)
	while(Find(entry.id))
		entry.id += "b";
	consoles_.push_back(std::move(entry));
	dirty_ = true;
	return consoles_.back();
}

void ConsoleStore::DropStale()
{
	// Consoles that were only seen on the network and are gone leave the list.
	consoles_.erase(std::remove_if(consoles_.begin(), consoles_.end(),
							[](const ConsoleEntry &entry) { return !entry.Persistent() && !entry.seenOnLan && !entry.seenByHost; }),
			consoles_.end());
}

json ConsoleStore::ToJson() const
{
	json list = json::array();
	for(const auto &console : consoles_)
	{
		json item = { { "id", console.id },
			{ "name", console.name },
			{ "platform", console.capture ? "capture" : console.xbox ? "xbox" : "playstation" },
			{ "kind", console.capture ? "HDMI" : console.xbox ? "Xbox" : console.ps5 ? "PS5" : "PS4" },
			{ "model", console.capture ? console.card.deviceName : console.xbox ? XboxApi::ModelName(console.xboxType) : console.ps5 ? "PlayStation 5" : "PlayStation 4" },
			{ "registered", console.registered },
			{ "status", ConsoleStatusName(console.status) },
			{ "host", console.host },
			{ "manual", console.manual },
			{ "firmware", console.firmware },
			{ "lastSeen", console.lastSeenMs },
			{ "pinned", console.pinned },
			{ "hidden", console.hidden },
			{ "internetPlay", !console.psnDeviceUid.empty() } };
		if(console.xbox)
			item["streamingOff"] = console.xboxStreamingOff;
		if(console.capture)
			item["card"] = { { "format", console.card.format }, { "sound", console.card.sound }, { "range", console.card.range }, { "matrix", console.card.matrix } };
		if(console.runningAppName.empty() && console.runningAppTitleId.empty())
			item["runningApp"] = nullptr;
		else
			item["runningApp"] = { { "name", console.runningAppName }, { "titleId", console.runningAppTitleId } };
		if(console.defaultProfileId.empty())
			item["defaultProfileId"] = nullptr;
		else
			item["defaultProfileId"] = console.defaultProfileId;
		if(console.lastSession.valid)
		{
			item["lastSession"] = { { "startedAt", console.lastSession.startedAtMs }, { "durationSec", console.lastSession.durationSec },
				{ "profileName", console.lastSession.profileName }, { "avgLatencyMs", console.lastSession.avgLatencyMs },
				{ "lossPct", console.lastSession.lossPct }, { "avgBitrateMbps", console.lastSession.avgBitrateMbps } };
		}
		else
			item["lastSession"] = nullptr;
		list.push_back(std::move(item));
	}
	return list;
}

} // namespace psr
