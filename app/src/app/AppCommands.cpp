#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include "app/App.h"

#include "app/MainThread.h"
#include "dev/BridgeTest.h"
#include "util/StartTrace.h"
#include "util/Paths.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <numeric>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace psr {

namespace {

constexpr wchar_t kCapturesHost[] = L"captures.distalink.app";

bool IsInside(const std::filesystem::path &file, const std::filesystem::path &folder)
{
	std::error_code ec;
	const auto canonicalFile = std::filesystem::weakly_canonical(file, ec);
	if(ec)
		return false;
	const auto canonicalFolder = std::filesystem::weakly_canonical(folder, ec);
	if(ec)
		return false;
	return canonicalFile.has_filename() && canonicalFile.parent_path() == canonicalFolder;
}

bool IsCaptureExtension(const std::filesystem::path &file, bool &video)
{
	const std::string extension = ToLower(Narrow(file.extension().wstring()));
	video = extension == ".mp4" || extension == ".mkv";
	return video || extension == ".png" || extension == ".jpg" || extension == ".jpeg";
}

int64_t FileTimeMs(const std::filesystem::path &file)
{
	WIN32_FILE_ATTRIBUTE_DATA data{};
	if(!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data))
		return 0;
	ULARGE_INTEGER value;
	value.LowPart = data.ftLastWriteTime.dwLowDateTime;
	value.HighPart = data.ftLastWriteTime.dwHighDateTime;
	// 100 ns ticks since 1601 -> ms since 1970
	return static_cast<int64_t>(value.QuadPart / 10000ULL) - 11644473600000LL;
}

double NowMsPrecise()
{
	using namespace std::chrono;
	return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

struct LatencyProbe
{
	int sent = 0;
	/// Round trips in ms: to the console and back by ping, or (byPing false) the
	/// time the console took to answer discovery requests.
	std::vector<double> samples;
	bool resolved = false;
	/// The console's Remote Play service answered a discovery request.
	bool answersDiscovery = false;
	bool byPing = false;
};

/// Measures the link to a console.
///
/// The round trip is measured by ping (ICMP echo, through the system's helper,
/// which needs no special right). Timing the answers to discovery requests, as
/// was done at first, measures the console rather than the network: a real PS5
/// takes about 100 ms to answer one, when a ping to it comes back in 2 ms.
/// Discovery requests still say whether the Remote Play service answers, which a
/// ping cannot tell, and stand in for the measurement when pings get no answer.
LatencyProbe ProbeLatency(const std::string &host, bool ps5, int count, const std::function<bool(int)> &keepGoing)
{
	LatencyProbe probe;
	WSADATA wsa{};
	if(WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return probe;

	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	addrinfo *address = nullptr;
	if(getaddrinfo(host.c_str(), ps5 ? "9302" : "987", &hints, &address) == 0 && address)
	{
		probe.resolved = true;
		const IPAddr target = reinterpret_cast<const sockaddr_in *>(address->ai_addr)->sin_addr.s_addr;

		SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		const std::string request = std::string("SRCH * HTTP/1.1\ndevice-discovery-protocol-version:") + (ps5 ? "00030010" : "00020020") + "\n";
		char buffer[1024];
		auto readable = [&](long timeoutMs) {
			fd_set set;
			FD_ZERO(&set);
			FD_SET(sock, &set);
			timeval timeout{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
			return select(0, &set, nullptr, nullptr, &timeout) > 0;
		};
		// One discovery request and its answer; the time it took, or a negative value.
		auto discoveryRoundTrip = [&]() -> double {
			// A late answer to the previous request would look like an instant one.
			while(readable(0))
				recvfrom(sock, buffer, sizeof(buffer), 0, nullptr, nullptr);
			const double start = NowMsPrecise();
			if(sendto(sock, request.data(), static_cast<int>(request.size()), 0, address->ai_addr, static_cast<int>(address->ai_addrlen)) <= 0)
				return -1.0;
			if(readable(700) && recvfrom(sock, buffer, sizeof(buffer), 0, nullptr, nullptr) > 0)
				return NowMsPrecise() - start;
			return -1.0;
		};
		if(sock != INVALID_SOCKET)
		{
			// An "unreachable" answer to one request must not break the next ones.
			BOOL reportReset = FALSE;
			DWORD returned = 0;
			WSAIoctl(sock, SIO_UDP_CONNRESET, &reportReset, sizeof(reportReset), nullptr, 0, &returned, nullptr, nullptr);
			for(int attempt = 0; attempt < 3 && !probe.answersDiscovery && keepGoing(0); attempt++)
				probe.answersDiscovery = discoveryRoundTrip() >= 0.0;
		}

		// ---- the round trip, by ping
		const HANDLE icmp = IcmpCreateFile();
		if(icmp != INVALID_HANDLE_VALUE)
		{
			char payload[32];
			std::memset(payload, 0x50, sizeof(payload));
			std::vector<uint8_t> reply(sizeof(ICMP_ECHO_REPLY) + sizeof(payload) + 16);
			int silent = 0;
			for(int i = 0; i < count && keepGoing(i); i++)
			{
				const double start = NowMsPrecise();
				const DWORD answers = IcmpSendEcho(icmp, target, payload, sizeof(payload), nullptr, reply.data(), static_cast<DWORD>(reply.size()), 500);
				const double elapsed = NowMsPrecise() - start;
				probe.sent++;
				if(answers > 0 && reinterpret_cast<const ICMP_ECHO_REPLY *>(reply.data())->Status == IP_SUCCESS)
				{
					probe.samples.push_back(elapsed);
					silent = 0;
				}
				else if(probe.samples.empty() && ++silent >= 4)
					break; // this console (or a firewall on the way) does not answer pings
				// Five a second at most: asked twenty times a second, a PS5 holds some of
				// its answers back by 30 ms and drops a few, which says nothing of the link
				// (its router, asked as often, answers every time in under a millisecond).
				if(elapsed < 200.0)
					Sleep(static_cast<DWORD>(200.0 - elapsed));
			}
			IcmpCloseHandle(icmp);
			probe.byPing = !probe.samples.empty();
		}

		// ---- no answer to pings: the answers to discovery requests, for want of better
		if(!probe.byPing && probe.answersDiscovery && sock != INVALID_SOCKET)
		{
			probe.sent = 0;
			for(int i = 0; i < count && keepGoing(i); i++)
			{
				const double start = NowMsPrecise();
				const double trip = discoveryRoundTrip();
				probe.sent++;
				if(trip >= 0.0)
					probe.samples.push_back(trip);
				const double elapsed = NowMsPrecise() - start;
				if(elapsed < 70.0)
					Sleep(static_cast<DWORD>(70.0 - elapsed));
			}
		}
		if(sock != INVALID_SOCKET)
			closesocket(sock);
		freeaddrinfo(address);
	}
	WSACleanup();
	return probe;
}

} // namespace

void App::RegisterCommands()
{
	commands_ = {
		{ "app.ready", &App::CmdAppReady },
		{ "system.probeGraphics", &App::CmdProbeGraphics },
		{ "app.window", &App::CmdAppWindow },
		{ "app.openPath", &App::CmdAppOpenPath },
		{ "app.openExternal", &App::CmdAppOpenExternal },
		{ "app.quit", &App::CmdAppQuit },
		{ "app.pickFolder", &App::CmdAppPickFolder },
		{ "settings.set", &App::CmdSettingsSet },
		{ "settings.reset", &App::CmdSettingsReset },
		{ "ui.set", &App::CmdUiSet },
		{ "ui.overlay", &App::CmdUiOverlay },
		{ "profiles.save", &App::CmdProfilesSave },
		{ "profiles.duplicate", &App::CmdProfilesDuplicate },
		{ "profiles.delete", &App::CmdProfilesDelete },
		{ "profiles.reset", &App::CmdProfilesReset },
		{ "consoles.scan", &App::CmdConsolesScan },
		{ "consoles.addManual", &App::CmdConsolesAddManual },
		{ "consoles.update", &App::CmdConsolesUpdate },
		{ "consoles.remove", &App::CmdConsolesRemove },
		{ "consoles.wake", &App::CmdConsolesWake },
		{ "consoles.register", &App::CmdConsolesRegister },
		{ "consoles.registerCancel", &App::CmdConsolesRegisterCancel },
		{ "psn.login", &App::CmdPsnLogin },
		{ "psn.logout", &App::CmdPsnLogout },
		{ "psn.setAccountId", &App::CmdPsnSetAccountId },
		{ "stream.start", &App::CmdStreamStart },
		{ "stream.stop", &App::CmdStreamStop },
		{ "stream.sendPin", &App::CmdStreamSendPin },
		{ "stream.button", &App::CmdStreamButton },
		{ "stream.goHome", &App::CmdStreamGoHome },
		{ "stream.keyboard", &App::CmdStreamKeyboard },
		{ "stream.screenshot", &App::CmdStreamScreenshot },
		{ "stream.record", &App::ReplyNotImplemented },
		{ "stream.replaySave", &App::ReplyNotImplemented },
		{ "stream.mic", &App::ReplyNotImplemented },
		{ "stream.compare", &App::CmdStreamCompare },
		{ "stream.captureMouse", &App::CmdStreamCaptureMouse },
		{ "stream.mute", &App::CmdStreamMute },
		{ "stream.watch", &App::CmdStreamWatch },
		{ "controllers.rumbleTest", &App::CmdControllersRumbleTest },
		{ "controllers.testMode", &App::CmdControllersTestMode },
		{ "net.diagnose", &App::CmdNetDiagnose },
		{ "captures.list", &App::CmdCapturesList },
		{ "captures.small", &App::CmdCapturesSmall },
		{ "captures.reveal", &App::CmdCapturesReveal },
		{ "captures.delete", &App::CmdCapturesDelete },
		{ "logs.tail", &App::CmdLogsTail },
		{ "app.update.check", &App::CmdUpdateCheck },
		{ "app.update.install", &App::CmdUpdateInstall },
		{ "app.releaseNotes", &App::CmdReleaseNotes },
		{ "vfg.install", &App::CmdVfgInstall },
		{ "vfg.cancel", &App::CmdVfgCancel },
		{ "vfg.remove", &App::CmdVfgRemove },
		{ "dlss5.fetch", &App::CmdDlss5Fetch },
		{ "dlss5.add", &App::CmdDlss5Add },
		{ "dlss5.remove", &App::CmdDlss5Remove },
		{ "scene.show", &App::CmdSceneShow },
		{ "scene.choose", &App::CmdSceneChoose },
		{ "preview.start", &App::CmdPreviewStart },
		{ "preview.split", &App::CmdPreviewSplit },
		{ "preview.stop", &App::CmdPreviewStop },
		{ "xbox.login", &App::CmdXboxLogin },
		{ "xbox.loginCancel", &App::CmdXboxLoginCancel },
		{ "xbox.logout", &App::CmdXboxLogout },
		{ "xbox.refresh", &App::CmdXboxRefresh },
		{ "cards.list", &App::CmdCardsList },
		{ "cards.add", &App::CmdCardsAdd },
		{ "cards.offer", &App::CmdCardsOffer },
		{ "games.link", &App::CmdGamesLink },
	};
	if(StartTraceOn())
		commands_["dev.start"] = &App::CmdDevStart;
	if(options_.bridgeTest)
	{
		commands_["dev.report"] = &App::CmdDevReport;
		commands_["dev.sanitize"] = &App::CmdDevSanitize;
	}
}

// -------------------------------------------------------------------------- app

void App::CmdAppReady(int64_t id, const json &)
{
	uiReady_ = true;
	overlayInteractive_ = false;
	pageWanted_ = true;
	StopPreview(); // (the settings of the picture were open on the page before, not on this one)
	UpdatePage();
	// A page loaded again (its process restarted) left nothing switched on: the
	// controllers' test mode belonged to the page before.
	input_.SetTestSink(nullptr);
	LogInfo("bridge", "Interface ready");
	StartTrace("page ready, its state asked for");
	json state = json::object();
	for(const char *slice : { "app", "system", "settings", "ui", "profiles", "consoles", "psn", "xbox", "games", "controllers", "stream" })
		state[slice] = SliceJson(slice);
	Reply(id, state);
	UpdateInputRouting();

	if(!options_.uiRoute.empty() && uiRouteAtMs_ == 0)
		uiRouteAtMs_ = SteadyMs() + 600;
	if(options_.bridgeTest && !bridgeTestStarted_ && bridgeTestAtMs_ == 0)
		bridgeTestAtMs_ = SteadyMs() + (options_.playFile.empty() ? 1500 : 4000);

	if(!autoConnectDone_)
	{
		autoConnectDone_ = true;
		if(settings_.GetBool("session.autoConnect") && !devPlayback_)
			autoConnectAtMs_ = SteadyMs() + 2500; // after discovery had time to answer

		// A paired console not found among the PSN account's yet (the listing failed
		// once, or the console was paired before signing in): looked for again, once
		// per start.
		if(psn_.SignedIn() && psn_.HasAccountId() && !AutomatedRun()
				&& std::any_of(consoles_.All().begin(), consoles_.All().end(),
						[](const ConsoleEntry &console) { return console.registered && console.OnNetwork() && console.psnDeviceUid.empty(); }))
			LinkPsnDevices();
	}
}

void App::CmdProbeGraphics(int64_t id, const json &)
{
	// (it takes the graphics card two seconds the first time: the picture the settings are seen
	// on, when it is on its way, is shown before)
	if(previewWanted_ && !preview_.Running())
		probeAfterPreview_ = true;
	else
		renderer_.RequestRtxCapabilities();
	Reply(id);
}

void App::CmdAppWindow(int64_t id, const json &args)
{
	const std::string action = JsonString(args, "action");
	if(action == "minimize")
		window_.Minimize();
	else if(action == "maximize")
	{
		if(!window_.Maximized())
			window_.ToggleMaximize();
	}
	else if(action == "restore")
	{
		if(window_.Fullscreen())
			window_.SetFullscreen(false);
		else if(window_.Maximized())
			window_.ToggleMaximize();
	}
	else if(action == "close")
	{
		Reply(id);
		window_.RequestClose();
		return;
	}
	else if(action == "toggleFullscreen")
		ToggleFullscreen();
	else
	{
		ReplyError(id, "invalid", "unknown window action");
		return;
	}
	Reply(id);
}

void App::CmdAppOpenPath(int64_t id, const json &args)
{
	const std::string kind = JsonString(args, "kind");
	std::filesystem::path path;
	if(kind == "logs")
		path = Log::Directory();
	else if(kind == "captures")
		path = CapturesDir();
	else if(kind == "data")
		path = Paths::ConfigDir();
	else
	{
		ReplyError(id, "invalid", "unknown folder");
		return;
	}
	std::error_code ec;
	std::filesystem::create_directories(path, ec);
	MapCaptures();
	ShellExecuteW(window_.Handle(), L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	Reply(id);
}

void App::CmdAppOpenExternal(int64_t id, const json &args)
{
	const std::string url = JsonString(args, "url");
	// Web pages only: never a file, a program or another kind of link.
	if(!StartsWith(url, "https://") && !StartsWith(url, "http://"))
	{
		ReplyError(id, "invalid", "only web links can be opened");
		return;
	}
	ShellExecuteW(window_.Handle(), L"open", Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	Reply(id);
}

void App::CmdAppQuit(int64_t id, const json &)
{
	Reply(id);
	window_.RequestClose();
}

void App::CmdAppPickFolder(int64_t id, const json &args)
{
	wil::com_ptr<IFileOpenDialog> dialog;
	if(FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
	{
		ReplyError(id, "failed", Tr("Le sélecteur de dossier n'a pas pu s'ouvrir.", "The folder picker could not open."));
		return;
	}
	FILEOPENDIALOGOPTIONS options = 0;
	dialog->GetOptions(&options);
	// (a file rather than a folder, when its kind is given: "*.cube")
	const std::wstring kind = Widen(JsonString(args, "file"));
	dialog->SetOptions(options | (kind.empty() ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST) | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
	if(!kind.empty())
	{
		const COMDLG_FILTERSPEC types[] = { { kind.c_str(), kind.c_str() } };
		dialog->SetFileTypes(1, types);
	}
	const std::string title = JsonString(args, "title");
	if(!title.empty())
		dialog->SetTitle(Widen(title).c_str());
	std::string initial = Trim(JsonString(args, "initial"));
	if(!kind.empty() && !initial.empty())
		initial = Narrow(std::filesystem::path(Widen(initial)).parent_path().wstring());
	if(!initial.empty())
	{
		wil::com_ptr<IShellItem> folder;
		if(SUCCEEDED(SHCreateItemFromParsingName(Widen(initial).c_str(), nullptr, IID_PPV_ARGS(&folder))))
			dialog->SetFolder(folder.get());
	}

	// Modal: the window is disabled while the picker is open, messages keep flowing.
	json result = { { "path", nullptr } };
	if(SUCCEEDED(dialog->Show(window_.Handle())))
	{
		wil::com_ptr<IShellItem> chosen;
		wil::unique_cotaskmem_string path;
		if(SUCCEEDED(dialog->GetResult(&chosen)) && chosen && SUCCEEDED(chosen->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path)
			result["path"] = Narrow(path.get());
	}
	if(shuttingDown_)
		return;
	Reply(id, result);
}

// --------------------------------------------------------------------- settings

void App::CmdSettingsSet(int64_t id, const json &args)
{
	const std::string key = JsonString(args, "key");
	std::string error;
	// A setting that names a profile names one that exists; "" (no particular
	// profile) only where there is a choice not to have one.
	if(const SettingDef *def = settings_.Find(key); def && def->type == "profile" && args.contains("value") && args["value"].is_string())
	{
		const std::string wanted = args["value"].get<std::string>();
		if((!wanted.empty() || key == "session.defaultProfile") && !settings_.FindProfile(wanted))
		{
			ReplyError(id, "invalid", "unknown profile");
			return;
		}
	}
	if(key.empty() || !args.contains("value") || !settings_.Set(key, args["value"], error))
	{
		ReplyError(id, "invalid", error.empty() ? "invalid setting" : error);
		return;
	}
	OnSettingChanged(key);
	Reply(id);
	// (the list of profiles says which one is the default)
	if(key == "session.defaultProfile")
		PushState({ "settings", "profiles" });
	else
		PushState({ "settings" });
}

void App::CmdSettingsReset(int64_t id, const json &args)
{
	const std::string key = JsonString(args, "key");
	if(!key.empty() && !settings_.Find(key))
	{
		ReplyError(id, "invalid", "unknown setting");
		return;
	}
	// Options that act when they change, not when they are read: their values before.
	static const char *const kActOnChange[] = { "system.launchAtLogin", "net.discovery", "capture.folder", "display.keepAwake", "mouse.mode",
		"scene.background", "scene.keep", "system.streamerMode" };
	std::vector<json> before;
	if(key.empty())
	{
		for(const char *name : kActOnChange)
			before.push_back(settings_.Get(name));
	}
	settings_.Reset(key);
	if(key.empty())
	{
		SetLanguage(settings_.GetString("system.language"));
		ApplyAllSettings();
		for(size_t i = 0; i < std::size(kActOnChange); i++)
		{
			if(settings_.Get(kActOnChange[i]) != before[i])
				OnSettingChanged(kActOnChange[i]);
		}
		Reply(id);
		PushState({ "settings", "app", "profiles", "stream" });
		return;
	}
	OnSettingChanged(key);
	Reply(id);
	if(key == "session.defaultProfile")
		PushState({ "settings", "profiles" });
	else
		PushState({ "settings" });
}

void App::CmdUiSet(int64_t id, const json &args)
{
	const std::string key = JsonString(args, "key");
	if(key.empty() || key.size() > 128)
	{
		ReplyError(id, "invalid", "invalid key");
		return;
	}
	const json value = args.contains("value") ? args["value"] : json(nullptr);
	// These values live in the settings file: one of them must not make it huge.
	if(JsonDump(value).size() > 4 * 1024 * 1024)
	{
		ReplyError(id, "too_large", Tr("Cette valeur est trop volumineuse pour être enregistrée.", "This value is too large to be saved."));
		return;
	}
	settings_.SetUi(key, value);
	if(key == "host.frame")
		ApplyFrame(value);
	Reply(id);
}

void App::CmdUiOverlay(int64_t id, const json &args)
{
	overlayInteractive_ = JsonValue<bool>(args, "interactive", false);
	// (what the page shows without asking for the keyboard: statistics, a message...)
	pageWanted_ = overlayInteractive_ || JsonValue<bool>(args, "visible", true);
	window_.HidePointer(!pageWanted_ && !JsonValue<bool>(args, "pointer", true));
	UpdatePage();
	const bool capture = !overlayInteractive_ && mouseCaptureWanted_;
	mouseCaptureWanted_ = false;
	if(overlayInteractive_)
		SetMouseCaptured(false);
	UpdateInputRouting();
	if(capture)
		SetMouseCaptured(true);
	Reply(id);
}

// --------------------------------------------------------------------- profiles

void App::CmdProfilesSave(int64_t id, const json &args)
{
	std::string error;
	const json profile = args.contains("profile") ? args["profile"] : json::object();
	const std::string profileId = settings_.SaveProfile(profile, error);
	if(profileId.empty())
	{
		ReplyError(id, "invalid", error.empty() ? "invalid profile" : error);
		return;
	}
	// (the list first: the page opens the profile named by the answer)
	PushState({ "profiles" });
	Reply(id, { { "id", profileId } });
}

void App::CmdProfilesDuplicate(int64_t id, const json &args)
{
	const std::string profileId = settings_.DuplicateProfile(JsonString(args, "id"), Language());
	if(profileId.empty())
	{
		ReplyError(id, "not_found", "unknown profile");
		return;
	}
	PushState({ "profiles" });
	Reply(id, { { "id", profileId } });
}

void App::CmdProfilesDelete(int64_t id, const json &args)
{
	const std::string profileId = JsonString(args, "id");
	if(!settings_.DeleteProfile(profileId))
	{
		ReplyError(id, "invalid", Tr("Ce profil ne peut pas être supprimé.", "This profile cannot be deleted."));
		return;
	}
	bool consolesChanged = false;
	for(auto &console : consoles_.All())
	{
		if(console.defaultProfileId == profileId)
		{
			console.defaultProfileId.clear();
			consolesChanged = true;
		}
	}
	Reply(id);
	// (deleting the default profile also puts "session.defaultProfile" back)
	if(consolesChanged)
	{
		consoles_.MarkDirty();
		PushState({ "profiles", "consoles", "settings" });
	}
	else
		PushState({ "profiles", "settings" });
}

void App::CmdProfilesReset(int64_t id, const json &args)
{
	if(!settings_.ResetProfile(JsonString(args, "id")))
	{
		ReplyError(id, "invalid", Tr("Seul un profil fourni peut retrouver ses valeurs d'origine.", "Only a built-in profile can be put back to its original values."));
		return;
	}
	Reply(id);
	PushState({ "profiles" });
}

// ------------------------------------------------------------------ controllers

void App::CmdControllersRumbleTest(int64_t id, const json &args)
{
	input_.RumbleTest(JsonValue<int>(args, "id", 0));
	Reply(id);
}

void App::CmdControllersTestMode(int64_t id, const json &args)
{
	if(JsonValue<bool>(args, "enabled", false))
	{
		input_.SetTestSink([this](const json &snapshot) { MainThread::Post([this, snapshot] { Emit("controllers.state", snapshot); }); });
	}
	else
		input_.SetTestSink(nullptr);
	Reply(id);
}

// --------------------------------------------------------------------- captures

void App::CmdCapturesList(int64_t id, const json &)
{
	struct Item
	{
		std::filesystem::path file;
		bool video;
		int64_t timeMs;
		uintmax_t size;
	};
	std::vector<Item> items;
	std::error_code ec;
	const auto folder = CapturesDir();
	MapCaptures();
	for(std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
	{
		if(!it->is_regular_file(ec))
			continue;
		bool video = false;
		if(!IsCaptureExtension(it->path(), video))
			continue;
		items.push_back({ it->path(), video, FileTimeMs(it->path()), it->file_size(ec) });
	}
	std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.timeMs > b.timeMs; });
	if(items.size() > 500)
		items.resize(500);

	json list = json::array();
	std::vector<std::string> names;
	for(const auto &item : items)
	{
		const std::string name = Narrow(item.file.filename().wstring());
		names.push_back(Scenes::CaptureName(name, item.size, item.timeMs));
		json entry = { { "file", Narrow(item.file.wstring()) },
			{ "name", name },
			{ "kind", item.video ? "video" : "screenshot" },
			{ "sizeBytes", item.size },
			{ "createdAt", item.timeMs } };
		if(item.video)
			entry["thumbnail"] = nullptr;
		else
			entry["thumbnail"] = "https://" + Narrow(kCapturesHost) + "/" + UrlEncode(name);
		list.push_back(std::move(entry));
	}
	Reply(id, list);
	// (their small pictures: those of captures that went away go too)
	CaptureWorker().Post([folder = scenes_.Captures(), names = std::move(names)] { Scenes::SweepCaptures(folder, names); });
}

/// Reading captures again can take a while: apart from the pictures behind the interface, which
/// must not wait for it, and given up when the application closes.
Worker &App::CaptureWorker()
{
	if(!captureWorker_)
		captureWorker_ = std::make_unique<Worker>(L"Distalink captures", true);
	return *captureWorker_;
}

/// The small picture of a capture, made the first time it is asked for: a capture is a file of
/// several megabytes, and a page of them used to have the browser read every one, each time.
void App::CmdCapturesSmall(int64_t id, const json &args)
{
	const std::filesystem::path file(Widen(JsonString(args, "file")));
	std::error_code ec;
	bool video = false;
	if(!IsInside(file, CapturesDir()) || !IsCaptureExtension(file, video) || video || !std::filesystem::is_regular_file(file, ec))
	{
		ReplyError(id, "invalid", "not a capture");
		return;
	}
	const std::string name = Scenes::CaptureName(Narrow(file.filename().wstring()), std::filesystem::file_size(file, ec), FileTimeMs(file));
	const std::filesystem::path kept = scenes_.Captures() / name;
	const json answer = { { "url", SceneUrl("captures/" + name) } };
	if(std::filesystem::exists(kept, ec))
	{
		Reply(id, answer);
		return;
	}
	CaptureWorker().Post([this, id, file, kept, answer] {
		const bool made = Scenes::WriteCapture(file, kept);
		MainThread::Post([this, id, made, answer] {
			if(shuttingDown_)
				return;
			if(made)
				Reply(id, answer);
			else
				ReplyError(id, "decode", "this capture cannot be read");
		});
	});
}

void App::CmdCapturesReveal(int64_t id, const json &args)
{
	const std::filesystem::path file(Widen(JsonString(args, "file")));
	if(!IsInside(file, CapturesDir()))
	{
		ReplyError(id, "invalid", "not a capture");
		return;
	}
	PIDLIST_ABSOLUTE item = nullptr;
	if(SUCCEEDED(SHParseDisplayName(file.c_str(), nullptr, &item, 0, nullptr)) && item)
	{
		SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
		CoTaskMemFree(item);
	}
	Reply(id);
}

void App::CmdCapturesDelete(int64_t id, const json &args)
{
	const std::filesystem::path file(Widen(JsonString(args, "file")));
	bool video = false;
	std::error_code ec;
	if(!IsInside(file, CapturesDir()) || !IsCaptureExtension(file, video) || !std::filesystem::is_regular_file(file, ec))
	{
		ReplyError(id, "invalid", "not a capture");
		return;
	}
	// To the recycle bin, so a slip of the hand can be undone.
	std::wstring from = std::filesystem::weakly_canonical(file, ec).wstring();
	from.push_back(L'\0'); // the list is double-null terminated
	SHFILEOPSTRUCTW operation{};
	operation.hwnd = window_.Handle();
	operation.wFunc = FO_DELETE;
	operation.pFrom = from.c_str();
	operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
	if(SHFileOperationW(&operation) != 0)
	{
		ReplyError(id, "failed", Tr("Le fichier n'a pas pu être supprimé.", "The file could not be deleted."));
		return;
	}
	Reply(id);
}

// ------------------------------------------------------------------------- logs

void App::CmdLogsTail(int64_t id, const json &args)
{
	const int count = std::clamp(JsonValue<int>(args, "lines", 200), 1, 2000);
	json lines = json::array();
	for(const auto &line : Log::Tail(static_cast<size_t>(count)))
	{
		lines.push_back(
				{ { "time", line.timeMs }, { "level", LogLevelName(line.level) }, { "source", line.source }, { "message", line.message } });
	}
	Reply(id, lines);
}

/// Result of the --bridge-test run (see dev/BridgeTest.cpp).
/// Self-test only: what the log would write for a text.
void App::CmdDevSanitize(int64_t id, const json &args)
{
	Reply(id, { { "text", Log::Sanitized(JsonString(args, "text")) } });
}

/// Start-up trace only: the page's own steps (see WebHost::Configure).
void App::CmdDevStart(int64_t, const json &args)
{
	const double origin = JsonValue<double>(args, "origin", 0.0);
	if(args.contains("steps") && args["steps"].is_array())
	{
		for(const auto &step : args["steps"])
			StartTraceAt(origin + JsonValue<double>(step, "at", 0.0), ("page: " + JsonString(step, "what")).c_str());
	}
}

void App::CmdDevReport(int64_t id, const json &args)
{
	Reply(id);
	if(args.contains("fatal"))
		LogError("bridge-test", "The test script failed: {}", JsonString(args, "fatal"));
	int passed = 0, failed = 0;
	if(args.contains("results") && args["results"].is_array())
	{
		for(const auto &result : args["results"])
		{
			const bool pass = JsonValue<bool>(result, "pass", false);
			pass ? passed++ : failed++;
			const std::string line = std::format("{} | {} ({}): expected {}, got {} {}", pass ? "PASS" : "FAIL", JsonString(result, "name"),
					JsonString(result, "cmd"), JsonString(result, "expect"), JsonString(result, "got"), JsonString(result, "detail"));
			if(pass)
				LogInfo("bridge-test", "{}", line);
			else
				LogError("bridge-test", "{}", line);
		}
	}
	LogInfo("bridge-test", "Events seen: {}", args.contains("events") ? JsonDump(args["events"]) : std::string("{}"));
	LogInfo("bridge-test", "Summary: {} passed, {} failed", passed, failed);
	MainThread::Post([this] {
		if(!shuttingDown_ && !devExitRequested_)
		{
			devExitRequested_ = true;
			FinishAutomatedRun();
		}
	});
}

// ------------------------------------------------------------------ diagnostics

void App::CmdNetDiagnose(int64_t id, const json &args)
{
	std::string host = Trim(JsonString(args, "host"));
	bool ps5 = true;
	if(const ConsoleEntry *console = consoles_.Find(JsonString(args, "consoleId")))
	{
		host = console->host;
		ps5 = console->ps5;
	}
	if(host.empty())
	{
		ReplyError(id, "invalid", Tr("Aucune console à tester.", "No console to test."));
		return;
	}
	if(stream_->Active())
	{
		ReplyError(id, "busy", Tr("Le diagnostic n'est pas disponible pendant un flux.", "The diagnosis is not available during a stream."));
		return;
	}
	Reply(id);

	const uint64_t epoch = ++diagEpoch_;
	auto emit = [this, epoch](json data) {
		MainThread::Post([this, epoch, data = std::move(data)] {
			if(epoch == diagEpoch_)
				Emit("net.diag", data);
		});
	};
	emit({ { "phase", "running" }, { "progress", 0.02 }, { "step", Tr("Lecture de la liaison réseau", "Reading the network link") } });

	diagWorker_.Post([this, epoch, host, ps5, emit] {
		const std::vector<NetworkAdapterInfo> adapters = ListNetworkAdapters();

		constexpr int kSamples = 24;
		const LatencyProbe probe = ProbeLatency(host, ps5, kSamples, [&](int index) {
			if(epoch != diagEpoch_)
				return false;
			if(index % 4 == 0)
			{
				emit({ { "phase", "running" },
						{ "progress", 0.1 + 0.85 * static_cast<double>(index) / kSamples },
						{ "step", Tr("Mesure du temps de réponse de la console", "Measuring the console's response time") } });
			}
			return true;
		});
		if(epoch != diagEpoch_)
			return;

		json result;
		// Reachable: something answered, the Remote Play service or at least a ping.
		const bool reachable = probe.answersDiscovery || !probe.samples.empty();
		double latency = 0, jitter = 0, loss = 100;
		if(!probe.samples.empty())
		{
			latency = std::accumulate(probe.samples.begin(), probe.samples.end(), 0.0) / static_cast<double>(probe.samples.size());
			for(size_t i = 1; i < probe.samples.size(); i++)
				jitter += std::fabs(probe.samples[i] - probe.samples[i - 1]);
			if(probe.samples.size() > 1)
				jitter /= static_cast<double>(probe.samples.size() - 1);
			loss = 100.0 * static_cast<double>(probe.sent - static_cast<int>(probe.samples.size())) / std::max(1, probe.sent);
		}

		const char *verdict = "excellent";
		if(!probe.byPing && reachable)
		{
			// Only the console's own answering time is known: it says how many answers
			// were lost, not how fast the network is. No more than "good" can be said.
			verdict = probe.samples.empty() || loss >= 5.0 ? "poor" : loss >= 1.0 ? "unstable" : "good";
		}
		else if(!reachable || loss >= 5.0 || latency > 60.0 || jitter > 15.0)
			verdict = "poor";
		else if(loss >= 1.0 || latency > 30.0 || jitter > 8.0)
			verdict = "unstable";
		else if(latency > 12.0 || jitter > 3.0)
			verdict = "good";

		json advice = json::array();
		const NetworkAdapterInfo *adapter = adapters.empty() ? nullptr : &adapters.front();
		if(!probe.resolved)
			advice.push_back(Tr("Cette adresse est introuvable. Vérifie l'adresse saisie.", "This address cannot be found. Check what was typed."));
		else if(!reachable)
		{
			advice.push_back(Tr("La console ne répond pas : vérifie qu'elle est allumée ou en mode repos, et sur le même réseau que ce PC.",
					"The console does not answer: check that it is on or in rest mode, and on the same network as this PC."));
			advice.push_back(Tr("Si elle est en mode repos, active « Rester connecté à Internet » dans ses réglages d'économie d'énergie.",
					"If it is in rest mode, enable \"Stay Connected to the Internet\" in its power saving settings."));
		}
		if(adapter && adapter->kind == "wifi")
		{
			if(adapter->band == "2.4")
				advice.push_back(Tr("Ce PC est en Wi-Fi 2,4 GHz : passe sur le réseau 5 GHz ou, mieux, sur un câble Ethernet.",
						"This PC is on 2.4 GHz Wi-Fi: switch to the 5 GHz network or, better, to an Ethernet cable."));
			if(adapter->signalPct > 0 && adapter->signalPct < 60)
				advice.push_back(std::string(Tr("Le signal Wi-Fi est faible (", "The Wi-Fi signal is weak (")) + std::to_string(adapter->signalPct)
								 + Tr(" %) : rapproche le PC du routeur.", "%): move the PC closer to the router."));
			if(std::string_view(verdict) != "excellent")
				advice.push_back(Tr("Un câble Ethernet sur le PC et sur la console donne le flux le plus stable.",
						"An Ethernet cable on both the PC and the console gives the most stable stream."));
		}
		else if(adapter && adapter->linkMbps > 0 && adapter->linkMbps <= 100)
		{
			advice.push_back(Tr("La liaison Ethernet est limitée à 100 Mb/s : vérifie le câble (Cat 5e ou mieux) et le port du routeur.",
					"The Ethernet link is limited to 100 Mb/s: check the cable (Cat 5e or better) and the router port."));
		}
		if(reachable && !probe.answersDiscovery)
			advice.push_back(Tr("L'appareil répond au ping mais pas comme une console : vérifie l'adresse, et que la Lecture à distance est activée sur la console.",
					"The device answers pings but not as a console: check the address, and that Remote Play is enabled on the console."));
		if(reachable && !probe.byPing)
			advice.push_back(Tr("La console ne répond pas au ping : la latence et la gigue du réseau n'ont pas pu être mesurées, seules les pertes le sont.",
					"The console does not answer pings: the network's latency and jitter could not be measured, only the loss could."));
		if(reachable && loss >= 1.0)
			advice.push_back(Tr("Des réponses se perdent en route : un autre appareil sature peut-être le réseau (téléchargement, sauvegarde).",
					"Some answers are lost on the way: another device may be saturating the network (download, backup)."));
		if(probe.byPing && jitter > 8.0)
			advice.push_back(Tr("Le temps de réponse est irrégulier : choisis « Fluidité maximale » pour la régularité du mouvement et le profil « Stabilité ».",
					"The response time is irregular: choose \"Maximum smoothness\" for the evenness of motion and the \"Stability\" profile."));
		if(reachable && advice.empty())
			advice.push_back(Tr("Le réseau est en bon état pour un flux 1080p à débit élevé.", "The network is in good shape for a high-bitrate 1080p stream."));

		auto round1 = [](double value) { return std::round(value * 10.0) / 10.0; };
		json samples = json::array();
		if(probe.byPing)
		{
			for(double sample : probe.samples)
				samples.push_back(round1(sample));
		}
		// (without pings, the times are the console's own: no latency nor jitter is claimed)
		result = { { "reachable", reachable },
			{ "method", probe.byPing ? "ping" : "discovery" },
			{ "latencyMs", probe.byPing ? json(round1(latency)) : json(nullptr) },
			{ "jitterMs", probe.byPing ? json(round1(jitter)) : json(nullptr) },
			{ "lossPct", round1(loss) },
			{ "link", adapter ? DescribeLink(*adapter) : std::string(Tr("Aucune liaison", "No link")) },
			{ "mtu", adapter ? adapter->mtu : 0 },
			{ "verdict", verdict },
			{ "advice", std::move(advice) },
			{ "samples", std::move(samples) } };
		emit({ { "phase", reachable ? "done" : "failed" },
				{ "progress", 1.0 },
				{ "step", Tr("Terminé", "Done") },
				{ "result", std::move(result) } });
	});
}

} // namespace psr
