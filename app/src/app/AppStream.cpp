#include "app/App.h"

#include "app/MainThread.h"
#include "dev/DevPlayback.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>

namespace psr {

namespace {

enum : unsigned { kModCtrl = 1, kModAlt = 2, kModShift = 4, kModWin = 8 };

unsigned CurrentModifiers()
{
	unsigned modifiers = 0;
	if(GetAsyncKeyState(VK_CONTROL) & 0x8000)
		modifiers |= kModCtrl;
	if(GetAsyncKeyState(VK_MENU) & 0x8000)
		modifiers |= kModAlt;
	if(GetAsyncKeyState(VK_SHIFT) & 0x8000)
		modifiers |= kModShift;
	if((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000))
		modifiers |= kModWin;
	return modifiers;
}

/// "Ctrl+Shift+M", "F11", "Home" (the format written by the interface).
bool ParseCombo(const std::string &combo, unsigned &virtualKey, unsigned &modifiers)
{
	virtualKey = 0;
	modifiers = 0;
	std::string key;
	size_t start = 0;
	while(start <= combo.size())
	{
		size_t end = combo.find('+', start);
		// A trailing "+" is the plus key itself.
		if(end == std::string::npos || end + 1 >= combo.size())
			end = combo.size();
		const std::string part = Trim(combo.substr(start, end - start));
		const std::string lower = ToLower(part);
		if(lower == "ctrl" || lower == "control")
			modifiers |= kModCtrl;
		else if(lower == "alt")
			modifiers |= kModAlt;
		else if(lower == "shift")
			modifiers |= kModShift;
		else if(lower == "win" || lower == "meta")
			modifiers |= kModWin;
		else if(!part.empty())
			key = part;
		if(end >= combo.size())
			break;
		start = end + 1;
	}
	if(key.empty())
		return false;

	static const struct
	{
		const char *name;
		unsigned virtualKey;
	} named[] = {
		{ "space", VK_SPACE },   { "left", VK_LEFT },     { "right", VK_RIGHT },       { "up", VK_UP },
		{ "down", VK_DOWN },     { "esc", VK_ESCAPE },    { "escape", VK_ESCAPE },     { "enter", VK_RETURN },
		{ "backspace", VK_BACK }, { "delete", VK_DELETE }, { "insert", VK_INSERT },     { "home", VK_HOME },
		{ "end", VK_END },       { "pageup", VK_PRIOR },  { "pagedown", VK_NEXT },     { "tab", VK_TAB },
		{ "pause", VK_PAUSE },   { "printscreen", VK_SNAPSHOT }, { "scrolllock", VK_SCROLL },
	};
	const std::string lower = ToLower(key);
	for(const auto &entry : named)
	{
		if(lower == entry.name)
		{
			virtualKey = entry.virtualKey;
			return true;
		}
	}
	// (two digits at most: "F99999999999" in a hand-edited file must not throw out
	// of range at every start)
	if(lower.size() >= 2 && lower.size() <= 3 && lower[0] == 'f'
			&& std::all_of(lower.begin() + 1, lower.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
	{
		const int number = std::stoi(lower.substr(1));
		if(number >= 1 && number <= 24)
		{
			virtualKey = static_cast<unsigned>(VK_F1 + number - 1);
			return true;
		}
	}
	if(lower.size() == 4 && lower.compare(0, 3, "num") == 0 && std::isdigit(static_cast<unsigned char>(lower[3])))
	{
		virtualKey = static_cast<unsigned>(VK_NUMPAD0 + (lower[3] - '0'));
		return true;
	}
	// One character (which can be several bytes here: "ù", "²"): the key that types it
	// on this keyboard.
	if(const std::wstring wide = Widen(key); wide.size() == 1)
	{
		const wchar_t c = wide[0];
		if(c < 0x80 && std::isalnum(static_cast<unsigned char>(c)))
		{
			virtualKey = static_cast<unsigned>(std::toupper(static_cast<unsigned char>(c)));
			return true;
		}
		// (the interface writes letters in capitals: "Ù" is typed with the "ù" key)
		wchar_t lowered[2] = { c, 0 };
		CharLowerW(lowered);
		for(const wchar_t candidate : { c, lowered[0] })
		{
			const SHORT scanned = VkKeyScanW(candidate);
			if(scanned != -1)
			{
				virtualKey = static_cast<unsigned>(scanned & 0xFF);
				return true;
			}
		}
	}
	return false;
}

void ResolutionSize(int resolution, int &width, int &height)
{
	switch(resolution)
	{
		case 360:
			width = 640;
			height = 360;
			break;
		case 540:
			width = 960;
			height = 540;
			break;
		case 720:
			width = 1280;
			height = 720;
			break;
		case 1440:
			width = 2560;
			height = 1440;
			break;
		case 2160:
			width = 3840;
			height = 2160;
			break;
		default:
			width = 1920;
			height = 1080;
			break;
	}
}

/// Bitrate used when the profile says "automatic" (kb/s), the reference client's values.
int DefaultBitrate(int resolution)
{
	switch(resolution)
	{
		case 360:
			return 2000;
		case 540:
			return 6000;
		case 720:
			return 10000;
		case 1440:
			return 25000;
		case 2160:
			return 40000;
		default:
			return 15000;
	}
}

} // namespace

// ------------------------------------------------------------- starting a stream

bool App::StartStream(const std::string &consoleId, const std::string &profileId, const std::string &via, std::string &errorCode,
		std::string &errorMessage)
{
	const ConsoleEntry *console = consoles_.Find(consoleId);
	if(!console)
	{
		errorCode = "not_found";
		errorMessage = Tr("Console inconnue.", "Unknown console.");
		return false;
	}
	if(!console->registered)
	{
		errorCode = "not_registered";
		errorMessage = Tr("Cette console n'est pas encore appairée avec ce PC.", "This console is not paired with this PC yet.");
		return false;
	}
	if(devPlayback_)
	{
		errorCode = "busy";
		errorMessage = "development playback is running";
		return false;
	}

	// A capture card: what is plugged into it, as it comes.
	if(console->capture)
		return StartCard(*console, errorCode, errorMessage);

	// An Xbox: through Microsoft's streaming servers, with the profile chosen as below.
	if(console->xbox)
	{
		const StreamProfile *chosen = profileId.empty() ? nullptr : settings_.FindProfile(profileId);
		if(!chosen && !console->defaultProfileId.empty())
			chosen = settings_.FindProfile(console->defaultProfileId);
		if(!chosen)
			chosen = &settings_.DefaultProfile();
		return StartXboxStream(*console, *chosen, errorCode, errorMessage);
	}
	if(AnotherSession(psSession_.get()))
	{
		errorCode = "busy";
		errorMessage = Tr("Quitte d'abord le flux en cours.", "Leave the current stream first.");
		return false;
	}
	stream_ = psSession_.get();

	// Through PlayStation Network when asked, or when the console is not on this
	// network but is one of the account's.
	const bool onLan = console->status == ConsoleStatus::Ready || console->status == ConsoleStatus::Standby;
	const bool linked = console->psnDeviceUid.size() == 64 && psn_.SignedIn();
	const bool internet = via == "internet" || (via != "lan" && !onLan && linked && !console->manual);

	// The profile: the one asked for; away from home the one set aside for that
	// ("session.internetProfile"); else the console's own; else the default one.
	const StreamProfile *profile = profileId.empty() ? nullptr : settings_.FindProfile(profileId);
	if(!profile && internet)
	{
		const std::string away = settings_.GetString("session.internetProfile");
		if(!away.empty())
			profile = settings_.FindProfile(away);
	}
	if(!profile && !console->defaultProfileId.empty())
		profile = settings_.FindProfile(console->defaultProfileId);
	if(!profile)
		profile = &settings_.DefaultProfile();

	auto value = [&](const char *key) { return settings_.ProfileValue(*profile, key); };

	StreamRequest request;
	request.console = *console;
	request.profileId = profile->id;
	request.profileName = settings_.ProfileName(*profile, Language());

	const int resolution = value("video.resolution").get<int>();
	ResolutionSize(resolution, request.width, request.height);
	request.experimental = resolution > 1080;
	request.fps = value("video.fps").get<int>() == 30 ? 30 : 60;
	request.bitrateKbps = value("video.bitrate").get<int>();
	if(request.bitrateKbps <= 0)
		request.bitrateKbps = DefaultBitrate(resolution);

	const std::string codec = value("video.codec").get<std::string>();
	request.codec = codec == "h264" ? PSR_CODEC_H264 : codec == "hevc_hdr" ? PSR_CODEC_H265_HDR : PSR_CODEC_H265;
	request.hardwareDecode = settings_.GetString("decoder.mode") != "software";
	if(!console->ps5)
		request.codec = PSR_CODEC_H264;
	else if(request.hardwareDecode)
	{
		// Decoding 1080p60 HEVC on the processor would stutter: prefer a codec the
		// graphics card handles.
		if(request.codec == PSR_CODEC_H265_HDR && !device_.CanDecodeHevc10())
		{
			request.codec = device_.CanDecodeHevc() ? PSR_CODEC_H265 : PSR_CODEC_H264;
			Toast("warning", Tr("Cette carte graphique ne décode pas le HEVC 10 bits : le flux sera en SDR.",
									 "This graphics card cannot decode 10-bit HEVC: the stream will be SDR."));
		}
		else if(request.codec == PSR_CODEC_H265 && !device_.CanDecodeHevc())
		{
			request.codec = PSR_CODEC_H264;
			Toast("warning", Tr("Cette carte graphique ne décode pas le HEVC : le flux sera en H.264.",
									 "This graphics card cannot decode HEVC: the stream will be H.264."));
		}
	}

	// Colour precision in 10 bits carries the stream in 10 bits too. A PS5 sends 10
	// bits only inside its HDR10 picture: asked for SDR it sends 8-bit BT.709 whatever
	// the streaming type (tried on 2026-12-09), asked for HDR a 10-bit PQ BT.2020 one.
	// That picture is asked for and shown as SDR: the renderer brings its levels back
	// to those of the SDR stream (see Renderer, kPs5SdrWhiteNits).
	if(console->ps5 && request.codec == PSR_CODEC_H265 && request.hardwareDecode && device_.CanDecodeHevc10())
	{
		const std::string depth = settings_.GetString("image.outputDepth");
		const DisplayState &display = display_.State();
		if(depth == "10" || (depth == "auto" && (display.bitsPerColor >= 10 || display.hdr)))
		{
			request.codec = PSR_CODEC_H265_HDR;
			request.tenBitSdr = true;
		}
	}

	// (test runs against a real PS5: what the console sends for each request)
	if(console->ps5 && request.codec != PSR_CODEC_H264)
	{
		if(options_.devRange == "sdr" || options_.devRange == "hdr")
			request.dynamicRange = options_.devRange == "hdr" ? PSR_RANGE_HDR : PSR_RANGE_SDR;
		if(options_.devStreamingType >= 1 && options_.devStreamingType <= 3)
			request.streamingType = options_.devStreamingType;
	}

	request.dualsense = value("stream.dualsense").get<bool>() && console->ps5;
	request.idrOnFecFailure = value("stream.idrOnFecFailure").get<bool>();
	request.packetLossMax = value("stream.packetLossMax").get<double>();
	request.wakeOnConnect = settings_.GetBool("session.wakeOnConnect") || startWake_;
	request.wakeTimeoutSec = settings_.GetInt("net.wakeTimeoutSec");
	request.autoReconnect = settings_.GetBool("net.autoReconnect");
	request.reconnectAttempts = settings_.GetInt("net.reconnectAttempts");
	request.knownReady = console->status == ConsoleStatus::Ready && EpochMs() - console->lastSeenMs < 3000;
	// "session.media": the console can be asked to keep the picture, the sound or both for itself.
	const std::string media = settings_.GetString("session.media");
	request.disableAudio = media == "noAudio" || media == "none";
	request.disableVideo = media == "noVideo" || media == "none";
	request.consoleKeyboard = settings_.GetBool("input.consoleKeyboard") && console->ps5;

	// Measured on a recent processor with 1080p60 HEVC: 11 ms per picture at
	// 55 Mb/s, 22 ms at 110 Mb/s, when a picture only lasts 16.7 ms. The graphics
	// card decodes the same pictures in a fraction of a millisecond.
	if(!request.hardwareDecode && request.bitrateKbps > 50000 && !request.disableVideo)
	{
		Toast("warning", Tr("Décodeur logiciel et débit élevé : au-delà d'environ 50 Mb/s, le processeur peut ne plus suivre et l'image saccader. "
								 "Le décodeur matériel (Réglages > Image > HDR, 10 bits, décodage) n'a pas cette limite.",
								 "Software decoder and high bitrate: above about 50 Mb/s the processor may fall behind and the picture stutter. "
								 "The hardware decoder (Settings > Picture > HDR, 10-bit, decoding) has no such limit."));
	}

	if(!internet && console->host.empty())
	{
		errorCode = "no_address";
		errorMessage = Tr("L'adresse de cette console est inconnue.", "This console's address is unknown.");
		return false;
	}

	// What the user asks now replaces what was waiting (a launch waiting for its PSN
	// token, the resume after sleep), even when it is refused below.
	resumeConsoleId_.clear();
	resumeAtMs_ = 0;
	const uint64_t launch = ++launchEpoch_;

	if(!internet)
	{
		LaunchStream(std::move(request));
		return true;
	}

	// Through PlayStation Network, from outside the home network.
	std::vector<uint8_t> uid;
	if(!psn_.SignedIn() || !psn_.HasAccountId())
	{
		errorCode = "no_account";
		errorMessage = Tr("Connecte-toi à PlayStation Network pour jouer hors de chez toi.", "Sign in to PlayStation Network to play away from home.");
		return false;
	}
	if(!HexDecode(console->psnDeviceUid, uid) || uid.size() != request.deviceUid.size())
	{
		errorCode = "not_linked";
		errorMessage = Tr("Cette console n'est pas reconnue parmi celles de ton compte PlayStation Network.",
				"This console is not among the ones of your PlayStation Network account.");
		return false;
	}
	std::memcpy(request.deviceUid.data(), uid.data(), uid.size());
	request.internet = true;
	request.accountId = psn_.AccountId();
	request.portGuessing = settings_.GetBool("net.portGuessing");
	request.portGuessCount = settings_.GetInt("net.portGuessCount");
	request.portGuessSockets = settings_.GetInt("net.portGuessSockets");
	request.psnToken = psn_.ValidAccessToken();
	if(!request.psnToken.empty())
	{
		LaunchStream(std::move(request));
		return true;
	}

	// The session token expired: renew it first.
	LogInfo("psn", "Renewing the PSN session before connecting");
	const std::string refreshToken = psn_.RefreshToken();
	const std::array<uint8_t, 8> accountId = psn_.AccountId();
	ioWorker_.Post([this, launch, refreshToken, accountId, request = std::move(request)]() mutable {
		PsnTokens tokens;
		std::string error;
		bool refused = false;
		const bool ok = PsnAccount::Refresh(refreshToken, tokens, error, &refused);
		MainThread::Post([this, launch, refreshToken, accountId, ok, refused, tokens, error, request = std::move(request)]() mutable {
			ApplyPsnRefresh(refreshToken, ok, refused, tokens, error);
			// Another launch, a stop or a sign-out came in between, or another account
			// is signed in now: this launch is void. (The account is told apart by its
			// id: a second click may have renewed the session meanwhile, which changes
			// the refresh token but not the account.)
			if(launch != launchEpoch_ || !psn_.SignedIn() || !psn_.HasAccountId() || psn_.AccountId() != accountId)
				return;
			if(!ok)
			{
				WatchHandOverFailed();
				// (a session refused for good has its own message, from ApplyPsnRefresh)
				if(!refused)
					Toast("error", std::string(Tr("Impossible de renouveler la connexion à PlayStation Network. Vérifie la connexion Internet du PC, puis réessaie. ",
												  "The PlayStation Network session could not be renewed. Check the PC's Internet connection, then try again. "))
										   + error);
				return;
			}
			request.psnToken = tokens.accessToken;
			LaunchStream(std::move(request));
		});
	});
	return true;
}

void App::ApplyPsnRefresh(const std::string &sentRefreshToken, bool ok, bool refused, const PsnTokens &tokens, const std::string &error)
{
	// Signed out, another account, or another renewal already replaced the session
	// this one renewed: what came back is not kept (it could only be older).
	if(!psn_.SignedIn() || psn_.RefreshToken() != sentRefreshToken)
		return;
	if(ok)
	{
		psn_.ApplyTokens(tokens);
		PushState({ "psn" });
		return;
	}
	if(!refused)
	{
		LogWarn("psn", "The PSN session could not be renewed: {}", error);
		return;
	}
	// Expired, revoked, or the password changed: retrying cannot help. The account
	// id stays (pairing), the session goes, and the interface shows it signed out.
	LogWarn("psn", "PlayStation Network refused the saved session ({}); signing in again is needed", error);
	psn_.DropSession();
	PushState({ "psn" });
	Toast("error",
			Tr("Ta connexion à PlayStation Network a expiré : reconnecte-toi (menu PSN en haut de la fenêtre).",
					"Your PlayStation Network sign-in expired: sign in again (PSN menu at the top of the window)."));
}

std::string App::PsnTokenForStream()
{
	const std::string token = psn_.ValidAccessToken();
	if(!token.empty() || !psn_.SignedIn() || psnRefreshRunning_)
		return token;
	// Expired during the session: renew it in the background. The attempt that asked
	// goes with the old one and fails; the next, a moment later, finds the new one.
	psnRefreshRunning_ = true;
	const std::string refreshToken = psn_.RefreshToken();
	ioWorker_.Post([this, refreshToken] {
		PsnTokens tokens;
		std::string error;
		bool refused = false;
		const bool ok = PsnAccount::Refresh(refreshToken, tokens, error, &refused);
		MainThread::Post([this, refreshToken, ok, refused, tokens, error] {
			psnRefreshRunning_ = false;
			ApplyPsnRefresh(refreshToken, ok, refused, tokens, error);
		});
	});
	return {};
}

bool App::AnotherSession(const RemoteSession *wanted) const
{
	const RemoteSession *const all[] = { psSession_.get(), xboxSession_.get(), cardSession_.get() };
	return std::any_of(std::begin(all), std::end(all), [&](const RemoteSession *session) { return session && session != wanted && session->Active(); });
}

void App::LaunchStream(StreamRequest request)
{
	compare_ = false;
	StopPreview();
	renderer_.SetStreamName(request.console.id);
	// A stream started over the one under way (a lower profile on an unstable
	// network, another console): the old one is ended from here, which is no news
	// for the lookout; on the same console it keeps watching the new stream.
	if(stream_->Active())
	{
		streamEndAsked_ = true;
		rearmWatch_ = watch_.Armed() && stream_->Request().console.id == request.console.id;
	}
	stream_->Start(std::move(request));
	// (after the start: the rate of the stream asked for is part of it)
	ApplyRenderConfig();
	ReadPictureTable(); // (its file may have been worked on since)
}

void App::OnStreamChanged()
{
	UpdateTickRate();
	const bool active = stream_->Active();
	const bool streaming = stream_->Streaming();
	renderer_.HoldGraphics(active);

	if(active && !wasStreamActive_)
	{
		// (what the lookout saw belongs to the session before)
		watchFired_.clear();
		streamEndAsked_ = false;
		if(!stream_->Request().disableVideo)
			renderer_.RequestStreamGraphics();
		boost_.Begin(settings_.GetBool("display.keepAwake"), settings_.GetBool("net.highPriority"), settings_.GetBool("net.wifiStreamingMode") && !stream_->Request().isCapture);
	}
	// (not for a session without picture: there is nothing to fill the screen with)
	// (decided once per session: after a reconnection the window stays as the user left it)
	if(streaming && !wasStreaming_ && rearmWatch_)
	{
		rearmWatch_ = false;
		SetWatch(true);
	}
	if(streaming && !wasStreaming_ && !fullscreenDecided_)
	{
		fullscreenDecided_ = true;
		if(!options_.noUi)
			EnterStreamWindow();
		if(settings_.GetBool("display.startFullscreen") && !window_.Fullscreen() && !options_.noUi && !stream_->Request().disableVideo)
		{
			if(window_.Minimized())
				fullscreenWhenRestored_ = true;
			else
			{
				window_.SetFullscreen(true);
			}
		}
	}
	if(!active)
	{
		fullscreenDecided_ = false;
		fullscreenWhenRestored_ = false;
	}
	if(!active && wasStreamActive_)
	{
		boost_.End();
		// (a lookout still set says why the session ended, unless it was ended from here)
		const bool watched = watch_.Armed();
		WatchStreamGone();
		// (the session that was to take the lookout over ended before its picture came:
		// the stream that was watched is gone for good, which is news)
		if(!watched)
			WatchHandOverFailed();
		rumbleNow_ = 0;
		PushRumble();
		SetMouseCaptured(false);
		mouseCaptureWanted_ = false;
		overlayInteractive_ = false;
		// Cutting the sound is for the session it was done in: the next one must not
		// start silent with nothing on screen to say why.
		userMuted_ = false;
		if(compare_)
		{
			compare_ = false;
			ApplyRenderConfig();
		}
		LeaveStreamWindow();
		GamesAfterStream();
	}
	if(active != wasStreamActive_)
		UpdateWindowCorners();
	// (a capture card says how many pictures per second it sends once it is open)
	if(active && stream_->Request().fps != streamFpsGiven_)
		ApplyRenderConfig();
	wasStreamActive_ = active;
	wasStreaming_ = streaming;
	if(!streaming || (stream_ && stream_->Snapshot().keyboardOpen))
		pageWanted_ = true; // (what comes next is the page's to say, and so is a text the console asks for)
	UpdatePage();

	UpdateInputRouting();
	PushState({ "stream" });
}

void App::OnStreamUnstable()
{
	const std::string mode = settings_.GetString("net.qualityFallback");
	if(mode == "off")
		return;
	// Copied: restarting the stream replaces the request.
	const std::string consoleId = stream_->Request().console.id;
	const std::string currentProfile = stream_->Request().profileId;
	const int height = stream_->Request().height;
	const bool internet = stream_->Request().internet;

	const std::string fallback = height > 720 ? "stability" : height > 540 ? "away" : "";
	const StreamProfile *profile = fallback.empty() ? nullptr : settings_.FindProfile(fallback);
	// These profiles can be adjusted: one that no longer asks for less than the
	// current stream would not help.
	if(profile)
	{
		const json lower = settings_.ProfileValue(*profile, "video.resolution");
		if(!lower.is_number() || lower.get<double>() >= height)
			profile = nullptr;
	}
	if(!profile || fallback == currentProfile)
	{
		Toast("warning", Tr("Le réseau est instable depuis un moment. Rapproche le PC du routeur ou utilise un câble Ethernet.",
								 "The network has been unstable for a while. Move the PC closer to the router or use an Ethernet cable."));
		return;
	}
	const std::string name = settings_.ProfileName(*profile, Language());
	if(mode == "auto")
	{
		Toast("warning", std::string(Tr("Réseau instable : passage au profil « ", "Unstable network: switching to the \"")) + name
								 + Tr(" ».", "\" profile."));
		std::string code, message;
		if(!StartStream(consoleId, fallback, internet ? "internet" : "lan", code, message))
		{
			LogWarn("session", "The lighter profile could not be started: {}", message);
			Toast("error", message);
		}
		return;
	}
	Toast("warning", Tr("Le réseau est instable depuis un moment.", "The network has been unstable for a while."),
			{ { "label", std::string(Tr("Passer au profil « ", "Switch to the \"")) + name + Tr(" »", "\" profile") },
					{ "cmd", "stream.start" },
					{ "args", { { "consoleId", consoleId }, { "profileId", fallback } } } });
}

// ------------------------------------------------------------------ input routes

void App::UpdateInputRouting()
{
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	const bool playing = streaming && windowActive_ && !overlayInteractive_;

	// A menu open over the game has the controllers, as it has the keyboard; so has the rest of
	// the interface when no game is on screen. (Behind another window, they stay with the game
	// when the settings say so.)
	input_.SetGameInputEnabled(streaming && (windowActive_ ? !overlayInteractive_ : settings_.GetBool("input.background")), playing);
	input_.SetNavEnabled(uiReady_ && windowActive_ && (!streaming || overlayInteractive_) && !shuttingDown_);
	audio_.SetMuted(userMuted_ || (!windowActive_ && settings_.GetBool("audio.muteInBackground")));
	if(!playing && mouseCaptured_)
		SetMouseCaptured(false);

	// While playing, the keyboard belongs to the game: keep the focus on the
	// window itself so the page does not react to the keys. Otherwise the page
	// has it.
	if(!windowActive_ || !window_.Handle() || shuttingDown_)
		return;
	if(playing)
	{
		if(GetFocus() != window_.Handle())
			SetFocus(window_.Handle());
		pageHasFocus_ = false;
	}
	else if(!pageHasFocus_ && web_.Ready())
	{
		web_.Focus();
		pageHasFocus_ = true;
	}
}

void App::UpdatePage()
{
	const bool playing = (stream_ && stream_->Streaming()) || DevStreamShown();
	const bool hide = window_.Minimized() || (playing && !pageWanted_ && !overlayInteractive_);
	if(hide == pageHidden_ || !web_.Ready())
		return;
	pageHidden_ = hide;
	if(hide)
		window_.NotePointer(); // (it does not move because the page goes: see OnPointer)
	else
		web_.SetMemoryLow(false);
	web_.SetVisible(!hide);
	if(hide)
		web_.SetMemoryLow(true);
	else
		window_.RaiseResizeHandle();
}

/// The pointer moves over the picture while the page is out of the way: the window's buttons
/// are the page's, it comes back for them.
void App::OnPointer(bool pressed)
{
	window_.HidePointer(false);
	if(!pageHidden_ || window_.Minimized())
		return;
	pageWanted_ = true;
	UpdatePage();
	Emit("pointer", { { "pressed", pressed } });
}

void App::SetMouseCaptured(bool captured)
{
	const std::string mode = settings_.GetString("mouse.mode");
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	const bool possible = streaming && windowActive_ && !overlayInteractive_ && mode != "off" && !(stream_ && stream_->Request().isCapture);
	if(captured && !possible)
		captured = false;
	if(captured == mouseCaptured_)
		return;
	mouseCaptured_ = captured;
	if(captured)
	{
		// (aiming, by the stick or by the gyroscope: the pointer is hidden and kept in)
		const bool aim = mode == "rightStick" || mode == "gyro";
		shield_.Show(aim);
		window_.RaiseResizeHandle();
		if(aim)
		{
			// Keep the hidden pointer inside the window; the movement itself comes
			// from the raw mouse, so being stuck at an edge changes nothing.
			RECT client{};
			GetClientRect(window_.Handle(), &client);
			POINT topLeft{ client.left, client.top };
			POINT bottomRight{ client.right, client.bottom };
			ClientToScreen(window_.Handle(), &topLeft);
			ClientToScreen(window_.Handle(), &bottomRight);
			const RECT clip{ topLeft.x, topLeft.y, bottomRight.x, bottomRight.y };
			ClipCursor(&clip);
		}
	}
	else
	{
		ClipCursor(nullptr);
		shield_.Hide();
		input_.ReleaseKeyboardAndMouse();
	}
	PushState({ "stream" });
}

void App::ToggleFullscreen()
{
	window_.SetFullscreen(!window_.Fullscreen());
}

void App::TakeScreenshot(int64_t replyId)
{
	const bool available = (stream_ && stream_->Streaming()) || devPlayback_;
	if(!available)
	{
		ReplyError(replyId, "not_streaming", Tr("Aucune image à capturer.", "There is no picture to capture."));
		return;
	}
	const auto folder = CapturesDir();
	std::error_code ec;
	std::filesystem::create_directories(folder, ec);
	MapCaptures();

	SYSTEMTIME time{};
	GetLocalTime(&time);
	const wchar_t *extension = settings_.GetString("capture.screenshotFormat") == "jpg" ? L".jpg" : L".png";
	const std::wstring base = std::format(L"Distalink {:04}-{:02}-{:02} {:02}-{:02}-{:02}", time.wYear, time.wMonth, time.wDay, time.wHour,
			time.wMinute, time.wSecond);
	std::filesystem::path file = folder / (base + extension);
	for(int index = 2; std::filesystem::exists(file, ec) && index < 100; index++)
		file = folder / (base + L" (" + std::to_wstring(index) + L")" + extension);

	const bool source = settings_.GetString("capture.screenshotSource") == "source";
	renderer_.RequestScreenshot(file, source, [this, replyId](bool ok, std::filesystem::path saved) {
		if(shuttingDown_)
			return;
		const std::string path = Narrow(saved.wstring());
		if(ok)
		{
			Toast("success", Tr("Capture d'écran enregistrée.", "Screenshot saved."),
					{ { "label", Tr("Afficher", "Show") }, { "cmd", "captures.reveal" }, { "args", { { "file", path } } } });
			Reply(replyId, { { "file", path } });
		}
		else
		{
			Toast("error", Tr("La capture d'écran a échoué.", "The screenshot failed."));
			ReplyError(replyId, "failed", Tr("La capture d'écran a échoué.", "The screenshot failed."));
		}
	});
}

// ---------------------------------------------------------- keyboard and mouse

void App::LoadHotkeys()
{
	hotkeys_.clear();
	static const char *const actions[] = { "quickMenu", "fullscreen", "hud", "screenshot", "mute",
		"captureMouse", "compare", "disconnect", "psButton", "watch", "frameGen", "look" };
	for(const char *action : actions)
	{
		Hotkey hotkey;
		hotkey.action = action;
		if(ParseCombo(settings_.GetString(std::string("hotkey.") + action), hotkey.virtualKey, hotkey.modifiers))
			hotkeys_.push_back(std::move(hotkey));
	}
}

bool App::HandleHotkey(unsigned virtualKey)
{
	const unsigned modifiers = CurrentModifiers();
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	// While the page has the keyboard (the application itself, a menu or a text field
	// over the stream), a key that can be typing is not a shortcut: Home moves the
	// caret, a letter is a letter. Function keys, and combinations with Ctrl, Alt or
	// the Windows key, are shortcuts everywhere.
	if((!streaming || overlayInteractive_) && (modifiers & (kModCtrl | kModAlt | kModWin)) == 0 && !(virtualKey >= VK_F1 && virtualKey <= VK_F24))
		return false;
	for(const auto &hotkey : hotkeys_)
	{
		if(hotkey.virtualKey != virtualKey || hotkey.modifiers != modifiers)
			continue;
		// Outside a session only the fullscreen shortcut means something; before its
		// picture is there (connection, reconnection), only those that do not act on it.
		if(hotkey.action != "fullscreen")
		{
			if(!(stream_ && stream_->Active()) && !devPlayback_)
				return false;
			if(!streaming && hotkey.action != "disconnect" && hotkey.action != "mute")
				return false;
		}
		RunHotkey(hotkey.action);
		return true;
	}
	return false;
}

void App::RunHotkey(const std::string &action)
{
	if(action == "fullscreen")
		ToggleFullscreen();
	else if(action == "quickMenu" || action == "hud")
	{
		// (the page may be out of the way: it is brought back while it hears of it)
		pageWanted_ = true;
		UpdatePage();
		Emit("hotkey", { { "action", action } });
	}
	else if(action == "screenshot")
		TakeScreenshot(0);
	else if(action == "mute")
	{
		userMuted_ = !userMuted_;
		ApplyAudio();
		PushState({ "stream" });
	}
	else if(action == "captureMouse")
		SetMouseCaptured(!mouseCaptured_);
	else if(action == "compare")
	{
		compare_ = !compare_;
		ApplyRenderConfig();
		PushState({ "stream" });
	}
	else if(action == "frameGen")
	{
		// (on again as it was: see ApplyRenderConfig)
		const std::string now = settings_.GetString("image.frameGen");
		ChangeSetting("image.frameGen", now == "off" ? frameGenBefore_ : "off");
		Toast("info", now == "off" ? Tr("Génération d'images activée.", "Frame generation on.") : Tr("Génération d'images coupée.", "Frame generation off."));
	}
	else if(action == "look")
		NextLook();
	else if(action == "disconnect")
	{
		LogInfo("session", "Stop asked for by the keyboard shortcut");
		streamEndAsked_ = true;
		rearmWatch_ = false;
		resumeConsoleId_.clear();
		resumeAtMs_ = 0;
		++launchEpoch_; // (a launch still waiting for its PSN token is called off too)
		stream_->Stop(settings_.GetString("session.onDisconnect") == "sleep");
	}
	else if(action == "psButton")
		input_.TapButton(PSR_BUTTON_PS);
	else if(action == "watch")
		SetWatch(!watch_.Armed());
}

void App::OnRawInput(HRAWINPUT input)
{
	// Raw input also arrives while other programs are in front: none of it is
	// looked at unless this window is the one the user is working in.
	if(shuttingDown_ || GetForegroundWindow() != window_.Handle())
		return;
	for(const RawEvent &event : InputHub::ParseRawInput(input))
		OnRawEvent(event);
}

bool App::ShortcutModifierHeld()
{
	const auto held = [this](uint16_t scan) { return keysDown_.count(scan) != 0; };
	const auto idle = [this, &held](uint16_t scan) { return held(scan) && !input_.KeyBound(scan); };
	if(held(0xE05B) || held(0xE05C)) // the Windows keys
		return true;
	if(idle(0x38) || idle(0xE038)) // Alt, AltGr
		return true;
	// (AltGr comes with a left Ctrl of its own, which nobody pressed)
	return (idle(0x1D) && !held(0xE038)) || idle(0xE01D);
}

void App::ReleaseGameInput()
{
	keysDown_.clear();
	keysSwallowed_.clear();
	keysSuspect_.clear();
	mouseCaptureWanted_ = false;
	SetMouseCaptured(false);
	input_.ReleaseKeyboardAndMouse();
}

/// The lock screen, a permission prompt and Ctrl+Alt+Del take the keyboard without a
/// word to the window in front: the releases of the keys held at that moment never
/// arrive, and the game would keep them pressed. Looked at on every tick.
void App::ReconcileHeldKeys()
{
	if(keysDown_.empty() && !mouseCaptured_)
		return;
	// The desktop that receives the keyboard is no longer this one.
	if(const HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS))
		CloseDesktop(desktop);
	else
	{
		ReleaseGameInput();
		return;
	}
	std::set<uint16_t> suspects;
	for(auto it = keysDown_.begin(); it != keysDown_.end();)
	{
		const uint16_t scan = *it;
		// (not the number pad: what its keys are called depends on Num Lock)
		const bool numberPad = scan >= 0x47 && scan <= 0x53;
		const UINT virtualKey = numberPad ? 0 : MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
		const bool up = virtualKey != 0 && (GetAsyncKeyState(static_cast<int>(virtualKey)) & 0x8000) == 0;
		// Released for Windows at two checks in a row: the release was lost.
		if(up && keysSuspect_.count(scan) != 0)
		{
			input_.KeyboardKey(scan, false);
			keysSwallowed_.erase(scan);
			it = keysDown_.erase(it);
			continue;
		}
		if(up)
			suspects.insert(scan);
		++it;
	}
	keysSuspect_.swap(suspects);
}

void App::OnRawEvent(const RawEvent &event)
{
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	const bool playing = streaming && !overlayInteractive_;

	switch(event.kind)
	{
		case RawEvent::Kind::Key:
		{
			const bool repeat = event.down && keysDown_.count(event.scanCode) != 0;
			if(event.down)
				keysDown_.insert(event.scanCode);
			else
				keysDown_.erase(event.scanCode);
			// Check promptly for a lost release, including a shortcut pressed at home.
			if(event.down && !repeat && keysDown_.size() == 1)
				UpdateTickRate();

			if(event.down && !repeat && HandleHotkey(event.virtualKey))
			{
				keysSwallowed_.insert(event.scanCode);
				// The Ctrl, Shift and Alt of the shortcut are not keys of the game any
				// more (left Shift is L2 in the built-in layout).
				const unsigned modifiers = CurrentModifiers();
				static const struct
				{
					unsigned modifier;
					uint16_t scan;
				} kModifierKeys[] = { { kModCtrl, 0x1D }, { kModCtrl, 0xE01D }, { kModShift, 0x2A },
					{ kModShift, 0x36 }, { kModAlt, 0x38 }, { kModAlt, 0xE038 } };
				for(const auto &key : kModifierKeys)
				{
					if((modifiers & key.modifier) != 0 && keysDown_.count(key.scan) != 0)
						input_.KeyboardKey(key.scan, false);
				}
				return;
			}
			if(keysSwallowed_.count(event.scanCode) != 0)
			{
				if(!event.down)
					keysSwallowed_.erase(event.scanCode);
				return;
			}
			if(!playing)
				return;

			// A click on the interface gives the page the keyboard: take it back.
			if(GetFocus() != window_.Handle())
			{
				SetFocus(window_.Handle());
				pageHasFocus_ = false;
			}
			if(event.virtualKey == VK_ESCAPE)
			{
				if(event.down && !repeat)
				{
					if(mouseCaptured_)
						SetMouseCaptured(false);
					else
						Emit("hotkey", { { "action", "escape" } });
				}
				return;
			}
			if(repeat)
				break;
			// A combination meant for Windows or for a shortcut (Alt+Tab, Ctrl+Shift+M) is
			// not played: while Ctrl, Alt or the Windows key is held, and is not itself a
			// key of the game, what is pressed with it does not reach the game.
			if(event.down && ShortcutModifierHeld())
				break;
			input_.KeyboardKey(event.scanCode, event.down);
			break;
		}
		case RawEvent::Kind::MouseMove:
			if(mouseCaptured_)
				input_.MouseMove(event.dx, event.dy);
			break;
		case RawEvent::Kind::MouseButton:
			if(mouseCaptured_)
				input_.MouseButton(event.button, event.down);
			break;
		default:
			break;
	}
}

// --------------------------------------------------------------------- commands

void App::CmdStreamStart(int64_t id, const json &args)
{
	std::string code, message;
	const std::string via = JsonString(args, "via", "auto");
	startWake_ = JsonValue<bool>(args, "wake", false);
	// (a stream the user starts is not one the lookout follows by itself; a restart of
	// the stream being watched sets it again below, in LaunchStream)
	rearmWatch_ = false;
	LogInfo("session", "Stream asked for from the interface (via {}{})", via, startWake_ ? ", waking the console first" : "");
	autoConnectAtMs_ = 0; // the user chose: no automatic connection after this
	const bool started = StartStream(JsonString(args, "consoleId"), JsonString(args, "profileId"), via, code, message);
	startWake_ = false;
	if(!started)
	{
		LogInfo("session", "The stream was not started: {}", message);
		ReplyError(id, code, message);
		return;
	}
	Reply(id);
}

void App::CmdStreamStop(int64_t id, const json &args)
{
	const bool sleep = args.contains("sleep") ? JsonValue<bool>(args, "sleep", false) : settings_.GetString("session.onDisconnect") == "sleep";
	LogInfo("session", "Stop asked for from the interface{}", sleep ? " (and the console put to sleep)" : "");
	rearmWatch_ = false;
	resumeConsoleId_.clear();
	resumeAtMs_ = 0;
	autoConnectAtMs_ = 0;
	++launchEpoch_; // a launch still waiting for its PSN token is called off too
	streamEndAsked_ = true;
	if(devPlayback_)
	{
		// Test playback shown as a stream: "disconnecting" ends it.
		devPlayback_->Stop();
		devPlayback_.reset();
		UpdateWindowCorners();
		LeaveStreamWindow();
		SetMouseCaptured(false);
		pageWanted_ = true;
		UpdatePage();
		UpdateInputRouting();
		Reply(id);
		PushState({ "stream" });
		return;
	}
	// (an error that is on screen is left the same way: there is nothing to stop any more)
	if(stream_->Phase() == StreamPhase::Error)
		stream_->ClearError();
	else
		stream_->Stop(sleep);
	Reply(id);
}

void App::CmdStreamSendPin(int64_t id, const json &args)
{
	const std::string pin = Trim(JsonString(args, "pin"));
	if(pin.empty() || pin.size() > 8 || !std::all_of(pin.begin(), pin.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
	{
		ReplyError(id, "invalid", Tr("Le code ne contient que des chiffres.", "The code only has digits."));
		return;
	}
	stream_->SendPin(pin);
	Reply(id);
}

void App::CmdStreamButton(int64_t id, const json &args)
{
	const std::string button = JsonString(args, "button");
	uint32_t bit = 0;
	if(button == "ps")
		bit = PSR_BUTTON_PS;
	else if(button == "share")
		bit = PSR_BUTTON_SHARE;
	else if(button == "options")
		bit = PSR_BUTTON_OPTIONS;
	else if(button == "touchpad")
		bit = PSR_BUTTON_TOUCHPAD;
	if(bit == 0)
	{
		ReplyError(id, "invalid", "unknown button");
		return;
	}
	const std::string action = JsonString(args, "action", "tap");
	if(action == "down")
		input_.HoldButton(bit, true);
	else if(action == "up")
		input_.HoldButton(bit, false);
	else
		input_.TapButton(bit);
	Reply(id);
}

void App::CmdStreamGoHome(int64_t id, const json &)
{
	renderer_.HoldPicture(); // (the game leaves the screen now)
	if(!stream_->GoHome())
		input_.TapButton(PSR_BUTTON_PS);
	Reply(id);
}

void App::CmdStreamKeyboard(int64_t id, const json &args)
{
	const std::string action = JsonString(args, "action");
	bool ok = false;
	if(action == "set")
		ok = stream_->KeyboardSetText(JsonString(args, "text"));
	else if(action == "accept")
		ok = stream_->KeyboardAccept();
	else if(action == "reject")
		ok = stream_->KeyboardReject();
	if(!ok)
	{
		ReplyError(id, "failed", Tr("La console n'attend pas de texte pour le moment.", "The console is not expecting text right now."));
		return;
	}
	Reply(id);
}

void App::CmdStreamScreenshot(int64_t id, const json &)
{
	TakeScreenshot(id);
}

void App::CmdStreamCompare(int64_t id, const json &args)
{
	compare_ = JsonValue<bool>(args, "enabled", false);
	if(args.contains("split"))
		compareSplit_ = std::clamp(JsonValue<float>(args, "split", 0.5f), 0.0f, 1.0f);
	ApplyRenderConfig();
	Reply(id);
	PushState({ "stream" });
}

void App::CmdStreamCaptureMouse(int64_t id, const json &args)
{
	const bool enabled = JsonValue<bool>(args, "enabled", false);
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	mouseCaptureWanted_ = false;
	if(enabled && (!streaming || settings_.GetString("mouse.mode") == "off"))
	{
		ReplyError(id, "unavailable", Tr("La souris n'a pas de rôle dans le jeu (Réglages > Commandes).", "The mouse has no role in the game (Settings > Controls)."));
		return;
	}
	// Asked from a menu of the interface, which has the mouse for as long as it is
	// open: the capture starts when it closes.
	if(enabled && overlayInteractive_)
		mouseCaptureWanted_ = true;
	else
		SetMouseCaptured(enabled);
	Reply(id);
}

void App::CmdStreamMute(int64_t id, const json &args)
{
	userMuted_ = args.contains("muted") ? JsonValue<bool>(args, "muted", false) : !userMuted_;
	ApplyAudio();
	Reply(id);
	PushState({ "stream" });
}

} // namespace psr
