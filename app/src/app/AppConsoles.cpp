#include "app/App.h"

#include "app/MainThread.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace psr {

namespace {

constexpr uint32_t kDiscoveryPingMs = 1000;

bool AllDigits(const std::string &text)
{
	return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

/// Keeps what can be part of a host name or an IP address.
bool PlausibleHost(const std::string &host)
{
	if(host.empty() || host.size() > 253)
		return false;
	return std::all_of(host.begin(), host.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '-' || c == ':' || c == '_'; });
}

} // namespace

struct App::HostProbe
{
	App *app = nullptr;
	std::string host;
	psr_discovery *handle = nullptr;
};

struct App::RegistContext
{
	App *app = nullptr;
	uint64_t epoch = 0;
	std::string host;
	bool ps5 = true;
	/// The passcode of the console's user, when the pairing form had it.
	std::string loginPin;
};

// -------------------------------------------------------------------- discovery

void PSR_CALL App::LanDiscoveryCallback(const psr_host_info *hosts, size_t count, void *user)
{
	App *app = static_cast<App *>(user);
	std::vector<psr_host_info> copy(hosts, hosts + count);
	MainThread::Post([app, copy = std::move(copy)] { app->OnLanHosts(copy); });
}

void PSR_CALL App::HostDiscoveryCallback(const psr_host_info *hosts, size_t count, void *user)
{
	auto *probe = static_cast<HostProbe *>(user);
	App *app = probe->app;
	std::optional<psr_host_info> info;
	if(count > 0)
		info = hosts[0];
	MainThread::Post([app, host = probe->host, info] { app->OnHostProbe(host, info); });
}

void App::StartLanDiscovery()
{
	if(lanDiscovery_)
		return;
	lanDiscovery_ = psr_discovery_start_lan(kDiscoveryPingMs, LanDiscoveryCallback, this);
	if(!lanDiscovery_)
		LogWarn("consoles", "Local network discovery could not start");
}

void App::StopLanDiscovery()
{
	if(!lanDiscovery_)
		return;
	psr_discovery *discovery = lanDiscovery_;
	lanDiscovery_ = nullptr;
	ioWorker_.Post([discovery] { psr_discovery_stop(discovery); });
}

/// Every saved console is also asked directly at its last known address: that
/// works where broadcast answers are filtered (a firewall on a "public"
/// network, some Wi-Fi access points) and for addresses typed by hand.
void App::SyncProbes()
{
	std::vector<std::string> wanted;
	for(const auto &console : consoles_.All())
	{
		// (a console the user set aside is left alone)
		if(console.Persistent() && !console.hidden && !console.host.empty()
				&& std::find(wanted.begin(), wanted.end(), console.host) == wanted.end())
			wanted.push_back(console.host);
	}

	for(auto it = probes_.begin(); it != probes_.end();)
	{
		HostProbe *probe = *it;
		if(std::find(wanted.begin(), wanted.end(), probe->host) != wanted.end())
		{
			++it;
			continue;
		}
		it = probes_.erase(it);
		ioWorker_.Post([probe] {
			if(probe->handle)
				psr_discovery_stop(probe->handle);
			delete probe;
		});
	}

	for(const auto &host : wanted)
	{
		const bool running = std::any_of(probes_.begin(), probes_.end(), [&](const HostProbe *probe) { return probe->host == host; });
		if(running)
			continue;
		auto *probe = new HostProbe{ this, host, nullptr };
		probes_.push_back(probe);
		// Resolving a host name may block: not on the window's thread.
		ioWorker_.Post([probe] { probe->handle = psr_discovery_start_host(probe->host.c_str(), kDiscoveryPingMs, HostDiscoveryCallback, probe); });
	}
}

void App::StopAllProbes()
{
	for(HostProbe *probe : probes_)
	{
		ioWorker_.Post([probe] {
			if(probe->handle)
				psr_discovery_stop(probe->handle);
			delete probe;
		});
	}
	probes_.clear();
}

void App::OnLanHosts(const std::vector<psr_host_info> &hosts)
{
	// (an answer that was on its way when the search was switched off)
	if(!lanDiscovery_)
		return;
	if(consoles_.ApplyLanDiscovery(hosts))
		ConsolesChanged();
}

void App::OnHostProbe(const std::string &host, const std::optional<psr_host_info> &info)
{
	if(consoles_.ApplyHostDiscovery(host, info ? &*info : nullptr))
		ConsolesChanged();
}

void App::ConsolesChanged()
{
	PushState({ "consoles" });
	SyncProbes();
	if(stream_)
	{
		for(const auto &console : consoles_.All())
			stream_->OnConsoleStatus(console.id, console.status);
	}
}

// --------------------------------------------------------------------- commands

void App::CmdConsolesScan(int64_t id, const json &)
{
	// Restarting discovery sends a request right away on every network interface.
	if(settings_.GetBool("net.discovery"))
	{
		StopLanDiscovery();
		StartLanDiscovery();
	}
	adapters_ = ListNetworkAdapters();
	lastNetworkRefreshMs_ = SteadyMs();
	// (the Xbox consoles' states come from Xbox Live: asked again too)
	RefreshXboxConsoles();
	InitCards();
	Reply(id);
	PushState({ "system" });
}

void App::CmdConsolesAddManual(int64_t id, const json &args)
{
	const std::string host = Trim(JsonString(args, "host"));
	if(!PlausibleHost(host))
	{
		ReplyError(id, "invalid", Tr("Cette adresse n'est pas valide.", "This address is not valid."));
		return;
	}
	consoles_.AddManual(host);
	consoles_.Flush();
	Reply(id);
	ConsolesChanged();
}

void App::CmdConsolesUpdate(int64_t id, const json &args)
{
	ConsoleEntry *console = consoles_.Find(JsonString(args, "id"));
	if(!console)
	{
		ReplyError(id, "not_found", Tr("Console inconnue.", "Unknown console."));
		return;
	}
	const json patch = args.contains("patch") && args["patch"].is_object() ? args["patch"] : json::object();
	// Everything that can refuse the change is checked first: a refusal leaves the
	// console as it was, not half changed.
	const std::string newHost = patch.contains("host") ? Trim(JsonString(patch, "host")) : std::string();
	if(patch.contains("host") && !PlausibleHost(newHost))
	{
		ReplyError(id, "invalid", Tr("Cette adresse n'est pas valide.", "This address is not valid."));
		return;
	}
	if(patch.contains("hidden") && JsonValue<bool>(patch, "hidden", false) && stream_->Active() && stream_->Request().console.id == console->id)
	{
		ReplyError(id, "busy", Tr("Cette console est en cours d'utilisation.", "This console is in use."));
		return;
	}
	if(patch.contains("card") && !PatchCard(id, *console, patch["card"]))
		return;
	if(patch.contains("hidden"))
	{
		const bool hidden = JsonValue<bool>(patch, "hidden", false);
		console->hidden = hidden;
		if(hidden)
			console->pinned = false;
	}
	if(patch.contains("name"))
	{
		const std::string name = Trim(JsonString(patch, "name"));
		console->customName = !name.empty();
		if(!name.empty())
			console->name = TruncateUtf8(name, 64); // (whole characters: never half an accent)
	}
	if(patch.contains("pinned"))
	{
		// (one at most: the one that comes first)
		const bool pinned = JsonValue<bool>(patch, "pinned", false);
		if(pinned)
		{
			for(auto &other : consoles_.All())
				other.pinned = false;
		}
		console->pinned = pinned;
	}
	if(patch.contains("defaultProfileId"))
	{
		const std::string profileId = JsonString(patch, "defaultProfileId");
		console->defaultProfileId = settings_.FindProfile(profileId) ? profileId : std::string();
	}
	if(patch.contains("host"))
	{
		const std::string &host = newHost;
		if(console->host != host)
		{
			// What the old address said no longer describes this console: the new
			// one is asked within the second.
			console->seenByHost = false;
			if(!console->seenOnLan)
			{
				console->status = ConsoleStatus::Unknown;
				console->runningAppName.clear();
				console->runningAppTitleId.clear();
			}
		}
		console->host = host;
		console->manual = true;
	}
	consoles_.MarkDirty();
	consoles_.Flush();
	Reply(id);
	ConsolesChanged();
}

void App::CmdConsolesRemove(int64_t id, const json &args)
{
	const std::string consoleId = JsonString(args, "id");
	if(stream_->Active() && stream_->Request().console.id == consoleId)
	{
		ReplyError(id, "busy", Tr("Cette console est en cours d'utilisation.", "This console is in use."));
		return;
	}
	if(!consoles_.Remove(consoleId))
	{
		ReplyError(id, "not_found", Tr("Console inconnue.", "Unknown console."));
		return;
	}
	consoles_.Flush();
	scenes_.Remove(consoleId); // (its last picture goes with it)
	cardOffers_.erase(consoleId);
	Reply(id);
	ConsolesChanged();
}

void App::CmdConsolesWake(int64_t id, const json &args)
{
	const ConsoleEntry *console = consoles_.Find(JsonString(args, "id"));
	if(!console)
	{
		ReplyError(id, "not_found", Tr("Console inconnue.", "Unknown console."));
		return;
	}
	if(console->xbox)
	{
		WakeXbox(*console);
		Reply(id);
		return;
	}
	if(!console->registered || console->host.empty() || console->capture)
	{
		ReplyError(id, "not_registered", Tr("Seule une console appairée peut être réveillée.", "Only a paired console can be woken up."));
		return;
	}
	const std::string host = console->host;
	const std::string key = console->RegistKeyText();
	const bool ps5 = console->ps5;
	ioWorker_.Post([host, key, ps5] {
		for(int i = 0; i < 3; i++)
		{
			const int result = psr_wakeup(host.c_str(), key.c_str(), ps5 ? 1 : 0);
			if(result != 0)
			{
				LogWarn("consoles", "Wake-up packet not sent to {}: {}", host, psr_error_string(result));
				break;
			}
			Sleep(400);
		}
	});
	Reply(id);
	Toast("info", Tr("Signal de réveil envoyé. La console met quelques secondes à démarrer.",
						  "Wake-up signal sent. The console takes a few seconds to start."));
}

// ---------------------------------------------------------------------- pairing

void PSR_CALL App::RegistCallback(int result, const psr_registered_host *host, void *user)
{
	auto *context = static_cast<RegistContext *>(user);
	App *app = context->app;
	const uint64_t epoch = context->epoch;
	std::optional<psr_registered_host> copy;
	if(host)
		copy = *host;
	MainThread::Post([app, epoch, result, copy] { app->OnRegistResult(epoch, result, copy); });
}

void App::CmdConsolesRegister(int64_t id, const json &args)
{
	if(regist_)
	{
		ReplyError(id, "busy", Tr("Un appairage est déjà en cours.", "A pairing is already in progress."));
		return;
	}
	if(!psn_.HasAccountId())
	{
		ReplyError(id, "no_account",
				Tr("Connecte-toi d'abord à ton compte PlayStation Network : la console n'accepte que le compte qui y est connecté.",
						"Sign in to your PlayStation Network account first: the console only accepts the account signed in on it."));
		return;
	}

	std::string host = Trim(JsonString(args, "host"));
	bool ps5 = true;
	int target = PSR_TARGET_PS5_1;
	if(const ConsoleEntry *console = consoles_.Find(JsonString(args, "id")))
	{
		host = console->host;
		ps5 = console->ps5;
		target = console->target;
	}
	if(target == PSR_TARGET_PS5_UNKNOWN)
		target = PSR_TARGET_PS5_1;
	else if(target == PSR_TARGET_PS4_UNKNOWN)
		target = PSR_TARGET_PS4_10;
	if(!PlausibleHost(host))
	{
		ReplyError(id, "invalid", Tr("L'adresse de la console est inconnue.", "The console's address is unknown."));
		return;
	}

	std::string pin = JsonString(args, "pin");
	pin.erase(std::remove_if(pin.begin(), pin.end(), [](unsigned char c) { return std::isspace(c) || c == '-'; }), pin.end());
	if(pin.size() != 8 || !AllDigits(pin))
	{
		ReplyError(id, "invalid", Tr("Le code d'appairage comporte 8 chiffres.", "The pairing code has 8 digits."));
		return;
	}
	const std::string consolePin = Trim(JsonString(args, "consolePin"));
	if(!consolePin.empty() && (consolePin.size() > 8 || !AllDigits(consolePin)))
	{
		ReplyError(id, "invalid", Tr("Le code de connexion de la console ne contient que des chiffres.", "The console's login PIN only has digits."));
		return;
	}

	psr_regist_request request{};
	request.target = target;
	request.host = host.c_str();
	request.broadcast = 0;
	request.psn_online_id = nullptr;
	std::memcpy(request.psn_account_id, psn_.AccountId().data(), sizeof(request.psn_account_id));
	request.pin = static_cast<uint32_t>(std::stoul(pin));
	request.console_pin = consolePin.empty() ? 0 : static_cast<uint32_t>(std::stoul(consolePin));

	auto *context = new RegistContext{ this, ++registEpoch_, host, ps5, consolePin };
	regist_ = psr_regist_start(&request, RegistCallback, context);
	if(!regist_)
	{
		delete context;
		ReplyError(id, "failed", Tr("L'appairage n'a pas pu démarrer.", "The pairing could not start."));
		return;
	}
	registContext_ = context;
	LogInfo("consoles", "Pairing with {} started", host);
	Reply(id);
	Emit("regist.state", { { "state", "running" } });
}

bool App::CancelRegistration()
{
	if(!regist_)
		return false;
	++registEpoch_;
	psr_regist *regist = regist_;
	RegistContext *context = registContext_;
	regist_ = nullptr;
	registContext_ = nullptr;
	// Freeing cancels and waits for the pairing thread.
	ioWorker_.Post([regist, context] {
		psr_regist_free(regist);
		delete context;
	});
	return true;
}

void App::CmdConsolesRegisterCancel(int64_t id, const json &)
{
	if(CancelRegistration())
		Emit("regist.state", { { "state", "canceled" } });
	Reply(id);
}

void App::OnRegistResult(uint64_t epoch, int result, const std::optional<psr_registered_host> &host)
{
	if(epoch != registEpoch_ || !regist_)
		return;
	psr_regist *regist = regist_;
	RegistContext *context = registContext_;
	regist_ = nullptr;
	registContext_ = nullptr;
	const std::string address = context->host;
	const bool ps5 = context->ps5;
	const std::string loginPin = context->loginPin;
	ioWorker_.Post([regist, context] {
		psr_regist_free(regist);
		delete context;
	});

	if(result == PSR_REGIST_SUCCESS && host)
	{
		const std::string consoleId = consoles_.ApplyRegistration(*host, address, ps5);
		// The passcode asked when the console's user signs in, if one was given: it
		// answers that question by itself at each connection.
		if(ConsoleEntry *paired = consoles_.Find(consoleId))
			paired->loginPin = loginPin;
		consoles_.Flush();
		LogInfo("consoles", "Paired with console {}", consoleId);
		ConsolesChanged();
		Emit("regist.state", { { "state", "success" }, { "consoleId", consoleId } });
		LinkPsnDevices();
	}
	else if(result == PSR_REGIST_CANCELED)
		Emit("regist.state", { { "state", "canceled" } });
	else
	{
		Emit("regist.state",
				{ { "state", "failed" },
						{ "message",
								Tr("L'appairage a échoué. Vérifie le code à 8 chiffres affiché par la console (il expire au bout de quelques "
								   "minutes) et que le compte PlayStation Network est bien celui connecté sur la console.",
										"Pairing failed. Check the 8-digit code shown by the console (it expires after a few minutes) and "
										"that the PlayStation Network account is the one signed in on the console.") } });
	}
}

// -------------------------------------------------------------------------- PSN

void App::CmdPsnLogin(int64_t id, const json &)
{
	if(psnLogin_.IsOpen())
	{
		psnLogin_.BringToFront();
		ReplyError(id, "busy", Tr("La fenêtre de connexion est déjà ouverte.", "The sign-in window is already open."));
		return;
	}
	if(!web_.Environment())
	{
		ReplyError(id, "failed", Tr("L'interface n'est pas prête.", "The interface is not ready."));
		return;
	}
	psnLoginCallId_ = id;
	const bool opened = psnLogin_.Open(instance_, window_.Handle(), web_.Environment(), { PsnAccount::LoginUrl(), PsnAccount::ParseRedirect },
			[this](bool completed, const std::string &code) {
				const int64_t callId = psnLoginCallId_;
				psnLoginCallId_ = 0;
				if(!completed || code.empty())
				{
					const bool failed = !completed && psnLogin_.Failed();
					if(completed)
						Toast("error", Tr("Sony n'a pas validé la connexion.", "Sony did not validate the sign-in."));
					else if(failed)
						Toast("error", Tr("La page de connexion de Sony n'a pas pu s'afficher. Réessaie dans un moment.",
											   "Sony's sign-in page could not be shown. Try again in a moment."));
					// cancelled: the user closed the window (a failure has its own message).
					Reply(callId, { { "signedIn", psn_.SignedIn() }, { "cancelled", !completed && !failed } });
					return;
				}
				// The one-time code becomes tokens on a worker thread (network call).
				ioWorker_.Post([this, callId, code] {
					PsnTokens tokens;
					std::string error;
					const bool ok = PsnAccount::ExchangeCode(code, tokens, error);
					MainThread::Post([this, callId, ok, tokens, error] {
						if(ok)
						{
							// (the games of another account are not this one's)
							if(psn_.HasAccountId() && tokens.haveAccountId && psn_.AccountId() != tokens.accountId)
								UnlinkGames();
							psn_.ApplyTokens(tokens);
							LogInfo("psn", "Signed in to PlayStation Network");
							Toast("success", Tr("Connecté à PlayStation Network.", "Signed in to PlayStation Network."));
							PushState({ "psn", "games" });
							LinkPsnDevices();
							if(GamesWanted() && !games_.Linked())
								LinkGames(true, nullptr);
						}
						else
						{
							LogError("psn", "Sign-in failed: {}", error);
							Toast("error", std::string(Tr("La connexion à PlayStation Network a échoué : ", "Signing in to PlayStation Network failed: ")) + error);
						}
						Reply(callId, { { "signedIn", psn_.SignedIn() }, { "cancelled", false } });
					});
				});
			});
	if(!opened)
	{
		psnLoginCallId_ = 0;
		ReplyError(id, "failed", Tr("La fenêtre de connexion n'a pas pu s'ouvrir.", "The sign-in window could not open."));
	}
}

void App::CmdPsnLogout(int64_t id, const json &)
{
	psn_.SignOut();
	UnlinkGames();
	++launchEpoch_; // no stream through PSN starts for an account that just left
	// Forget Sony's cookies too, so the next sign-in asks for the account again.
	web_.ClearCookies();
	for(auto &console : consoles_.All())
		console.psnDeviceUid.clear();
	consoles_.MarkDirty();
	Reply(id);
	PushState({ "psn", "consoles", "games" });
}

void App::CmdPsnSetAccountId(int64_t id, const json &args)
{
	if(!psn_.SetAccountIdBase64(JsonString(args, "accountId")))
	{
		ReplyError(id, "invalid",
				Tr("Cet identifiant n'est pas valide : il s'agit de 8 octets encodés en base64 (12 caractères).",
						"This id is not valid: it is 8 bytes encoded in base64 (12 characters)."));
		return;
	}
	Reply(id);
	PushState({ "psn" });
}

/// Finds which of the account's consoles are the paired ones, so they can be
/// reached through PSN from outside the home network.
void App::LinkPsnDevices()
{
	if(!psn_.SignedIn())
		return;
	const std::string accessToken = psn_.ValidAccessToken();
	const std::string refreshToken = psn_.RefreshToken();
	const std::array<uint8_t, 8> accountId = psn_.AccountId();
	ioWorker_.Post([this, accessToken, refreshToken, accountId] {
		std::string token = accessToken;
		if(token.empty())
		{
			PsnTokens refreshed;
			std::string error;
			bool refused = false;
			const bool ok = PsnAccount::Refresh(refreshToken, refreshed, error, &refused);
			if(!ok)
			{
				MainThread::Post([this, refreshToken, refused, refreshed, error] { ApplyPsnRefresh(refreshToken, false, refused, refreshed, error); });
				return;
			}
			MainThread::Post([this, refreshToken, refreshed] { ApplyPsnRefresh(refreshToken, true, false, refreshed, {}); });
			token = refreshed.accessToken;
		}

		struct Linked
		{
			std::string name;
			std::string uid;
			bool ps5;
		};
		std::vector<Linked> linked;
		for(int ps5 = 1; ps5 >= 0; ps5--)
		{
			psr_psn_device devices[16]{};
			size_t count = 0;
			if(const int error = psr_psn_list_devices(token.c_str(), ps5, devices, std::size(devices), &count); error != 0)
			{
				// (the consoles stay as they were; tried again at the next start)
				LogWarn("psn", "The {} consoles of the PSN account could not be listed: {}", ps5 ? "PS5" : "PS4", psr_error_string(error));
				continue;
			}
			for(size_t i = 0; i < count && i < std::size(devices); i++)
			{
				if(!devices[i].remoteplay_enabled)
					continue;
				devices[i].name[sizeof(devices[i].name) - 1] = '\0';
				linked.push_back({ devices[i].name, HexEncode(devices[i].uid, sizeof(devices[i].uid)), ps5 != 0 });
			}
		}

		MainThread::Post([this, linked, accountId] {
			// Signed out, or another account, since this was asked: nothing here applies.
			// (told apart by the account's id: a renewal of the session meanwhile
			// changes the tokens, not the account)
			if(!psn_.SignedIn() || !psn_.HasAccountId() || psn_.AccountId() != accountId)
				return;
			bool changed = false;
			for(auto &console : consoles_.All())
			{
				if(!console.registered || !console.OnNetwork())
					continue;
				// PlayStation Network knows the console by the name it gives itself, not
				// by the one it may have been given here.
				const std::string &ownName = console.hostName.empty() ? console.name : console.hostName;
				for(const auto &device : linked)
				{
					if(device.ps5 == console.ps5 && device.name == ownName && console.psnDeviceUid != device.uid)
					{
						console.psnDeviceUid = device.uid;
						changed = true;
					}
				}
			}
			if(changed)
			{
				consoles_.MarkDirty();
				PushState({ "consoles" });
			}
		});
	});
}

} // namespace psr
