#include "app/App.h"

#include "app/MainThread.h"
#include "dev/BridgeTest.h"
#include "dev/DevPlayback.h"
#include "util/Files.h"
#include "util/Paths.h"
#include "util/Strings.h"
#include "util/StartTrace.h"
#include "util/Text.h"

#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace psr {

namespace {

App *g_app = nullptr;
constexpr UINT_PTR kTickTimer = 1;
/// The level of frame generation last used, among the values the interface keeps.
constexpr char kFrameGenBefore[] = "host.frameGen";
constexpr UINT kTickMs = 100;
constexpr UINT kIdleTickMs = 1000;
constexpr wchar_t kCapturesHost[] = L"captures.distalink.app";
constexpr char kHomePlacement[] = "host.windowPlacement";
constexpr char kStreamPlacement[] = "host.streamWindowPlacement";

bool ReadPlacement(const Settings &settings, const char *key, WINDOWPLACEMENT &placement)
{
	const auto stored = JsonValue<json>(settings.UiJson(), key, nullptr);
	const auto left = JsonValue<int64_t>(stored, "left", 0);
	const auto top = JsonValue<int64_t>(stored, "top", 0);
	const auto width = JsonValue<int64_t>(stored, "width", 0);
	const auto height = JsonValue<int64_t>(stored, "height", 0);
	if(left < -1000000 || left > 1000000 || top < -1000000 || top > 1000000
			|| width <= 0 || width > 65535 || height <= 0 || height > 65535)
		return false;
	placement = { sizeof(WINDOWPLACEMENT) };
	placement.showCmd = JsonValue<bool>(stored, "maximized", false) ? SW_SHOWMAXIMIZED : SW_SHOWNOACTIVATE;
	placement.rcNormalPosition = { static_cast<LONG>(left), static_cast<LONG>(top),
			static_cast<LONG>(left + width), static_cast<LONG>(top + height) };
	return true;
}

bool RestoresMaximized(const WINDOWPLACEMENT &placement)
{
	return placement.showCmd == SW_SHOWMAXIMIZED || (placement.flags & WPF_RESTORETOMAXIMIZED) != 0;
}

void StorePlacement(Settings &settings, const char *key, const WINDOWPLACEMENT &placement)
{
	const RECT &rect = placement.rcNormalPosition;
	settings.SetUi(key, { { "left", rect.left }, { "top", rect.top }, { "width", rect.right - rect.left },
			{ "height", rect.bottom - rect.top }, { "maximized", RestoresMaximized(placement) } });
}

void ShowPlacement(HWND hwnd, WINDOWPLACEMENT placement, bool minimized)
{
	const bool maximized = RestoresMaximized(placement);
	placement.flags = minimized && maximized ? WPF_RESTORETOMAXIMIZED : 0;
	placement.showCmd = minimized ? SW_SHOWMINNOACTIVE : maximized ? SW_SHOWMAXIMIZED : SW_SHOWNOACTIVATE;
	SetWindowPlacement(hwnd, &placement);
}

/// Lines the protocol library writes at its "info" level that only say the link
/// is alive (four every five seconds of a session: the console's heartbeat and the
/// dump of its bytes) or repeat many times a second while a console changes state:
/// kept for the verbose log, out of the everyday one, where they buried the lines
/// that tell what happened.
bool RoutineCoreLine(std::string_view message)
{
	if(message == "CTRL RECEIVED" || message == "Ctrl received Heartbeat, sending reply" || message == "Discovery Response invalid"
			|| message.starts_with("Discovery failed to bind port ") || message.starts_with("offset 0  1  2  3"))
		return true;
	// A row of a byte dump: "     0 00 00 00 00 00 fe 00 00   ..." (spaces, the
	// offset in hexadecimal, a space, a byte in hexadecimal)
	auto hex = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
	size_t i = 0;
	while(i < message.size() && message[i] == ' ')
		i++;
	if(i < 3)
		return false;
	size_t j = i;
	while(j < message.size() && hex(message[j]))
		j++;
	return j > i && j + 3 <= message.size() && message[j] == ' ' && hex(message[j + 1]) && hex(message[j + 2]);
}

void PSR_CALL CoreLog(int level, const char *message, void *)
{
	if(!message)
		return;
	if(level & PSR_LOG_ERROR)
		LogError("core", "{}", message);
	else if(level & PSR_LOG_WARNING)
		LogWarn("core", "{}", message);
	else if((level & PSR_LOG_INFO) && !RoutineCoreLine(message))
		LogInfo("core", "{}", message);
	else
		LogDebug("core", "{}", message);
}

const char *UpscalerLabel(const std::string &id, bool intel)
{
	if(id == "vsr_sdk")
		return "RTX Video Super Resolution";
	if(id == "dlss")
		return "DLSS";
	if(id == "dlss5")
		return "DLSS 5";
	if(id == "fsr")
		return "FSR";
	if(id == "xess")
		return "XeSS";
	if(id == "vsr_driver")
		return intel ? Tr("Intel Video Super Resolution (pilote)", "Intel Video Super Resolution (driver)")
					 : Tr("RTX Video Super Resolution (pilote)", "RTX Video Super Resolution (driver)");
	if(id == "sharp")
		return Tr("Lanczos + netteté adaptative", "Lanczos + adaptive sharpening");
	if(id == "lanczos")
		return "Lanczos";
	if(id == "bicubic")
		return Tr("Bicubique", "Bicubic");
	if(id == "bilinear")
		return Tr("Bilinéaire", "Bilinear");
	if(id == "nearest")
		return Tr("Pixels nets", "Sharp pixels");
	if(id == "none")
		return Tr("Taille d'origine", "Native size");
	return Tr("Automatique", "Automatic");
}

} // namespace

App::App(HINSTANCE instance, LaunchOptions options) : instance_(instance), options_(std::move(options))
{
	g_app = this;
}

App::~App()
{
	Shutdown();
	g_app = nullptr;
}

void App::Fatal(const std::wstring &message)
{
	LogError("app", "{}", Narrow(message));
	MessageBoxW(nullptr, message.c_str(), L"Distalink", MB_ICONERROR | MB_OK);
}

bool App::Init(int showCommand)
{
	std::string error;
	const auto schema = Paths::UiDir() / L"data" / L"settings.schema.json";
	if(!settings_.Load(schema, Paths::ConfigDir() / L"settings.json", error))
	{
		Fatal(L"Distalink ne trouve pas ses fichiers d'interface.\n\n" + schema.wstring() + L"\n\n" + Widen(error));
		return false;
	}
	SetLanguage(settings_.GetString("system.language"));
	Log::SetSanitize(settings_.GetBool("system.logSanitize"));
	if(!options_.upscaler.empty())
		options_.overrides.push_back("image.upscaler=" + options_.upscaler);
	for(const auto &entry : options_.overrides)
	{
		const size_t equals = entry.find('=');
		if(equals == std::string::npos)
			continue;
		const std::string key = entry.substr(0, equals);
		const std::string text = entry.substr(equals + 1);
		json value = json::parse(text, nullptr, false);
		if(value.is_discarded())
			value = text;
		std::string refusal;
		if(!settings_.Set(key, value, refusal))
			LogWarn("app", "Setting override refused: {} ({})", entry, refusal);
	}
	if(const std::string before = JsonString(settings_.UiJson(), kFrameGenBefore); before.size() == 2 && before[0] == 'x' && before[1] >= '2' && before[1] <= '8')
		frameGenBefore_ = before;
	StartTrace("settings read");

	// The graphics device first: loading and starting the driver takes longer than
	// everything else here together (over a hundred milliseconds), and nothing before
	// the first picture needs it. The picture behind the interface is read meanwhile.
	StartDevice();
	InitScene();

	MainWindow::Events events;
	events.onResize = [this](int width, int height, bool minimized) { OnResize(width, height, minimized); };
	events.onCloseRequest = [this] { OnCloseRequest(); };
	events.onActivate = [this](bool active) { OnActivate(active); };
	events.onRawInput = [this](HRAWINPUT input) { OnRawInput(input); };
	events.onPointer = [this](bool pressed) { OnPointer(pressed); };
	events.onPower = [this](bool suspending) { OnPower(suspending); };
	events.onDisplayChange = [this] { OnDisplayChange(); };
	events.onFullscreenChange = [this](bool fullscreen) { OnFullscreenChange(fullscreen); };
	// The lookout's notification was clicked: back to the game.
	events.onNotificationClick = [this] {
		window_.ClearNotification();
		window_.BringToFront();
	};
	if(!window_.Create(instance_, std::move(events)))
	{
		Fatal(L"La fenêtre n'a pas pu être créée.");
		return false;
	}
	bool restoreMaximized = false;
	if(options_.width > 0 && options_.height > 0)
		SetWindowPos(window_.Handle(), nullptr, 0, 0, options_.width, options_.height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	else
	{
		WINDOWPLACEMENT placement{};
		if(ReadPlacement(settings_, kHomePlacement, placement))
		{
			// Keep workspace coordinates paired with GetWindowPlacement. Windows
			// relocates the window if its previous monitor has gone away.
			const bool maximized = RestoresMaximized(placement);
			placement.showCmd = SW_HIDE;
			if(SetWindowPlacement(window_.Handle(), &placement))
				restoreMaximized = maximized;
		}
	}
	StartTrace("window created");

	// Then the interface: its browser takes the longest after the graphics driver, all
	// of it in other processes. Asked for as soon as it has a window to live in, it
	// starts while everything below is set up. The page may even be there first: what
	// it asks for waits until the end of this (OnWebMessage).
	RegisterCommands();
	if(!options_.noUi && !CreateWeb())
		return false;
	StartTrace("browser asked for");

	// The window is shown now, in the colour of the interface's ground: opening it (the
	// animation of Windows) takes about as long as what is left to do.
	ApplyFrame(JsonValue<json>(settings_.UiJson(), "host.frame", json::object()));
	if(options_.exitAfterSec > 0)
	{
		// An automated check stays behind whatever the user is doing, and Windows never gives it
		// the keyboard (as it does the next window when the one in front closes).
		SetWindowLongPtrW(window_.Handle(), GWL_EXSTYLE, (GetWindowLongPtrW(window_.Handle(), GWL_EXSTYLE) & ~static_cast<LONG_PTR>(WS_EX_APPWINDOW)) | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
		if(restoreMaximized)
			window_.Show(SW_SHOWMAXIMIZED);
		SetWindowPos(window_.Handle(), HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	}
	else
		window_.Show(restoreMaximized && showCommand != SW_SHOWMINIMIZED && showCommand != SW_SHOWMINNOACTIVE
				? SW_SHOWMAXIMIZED : showCommand);
	window_.Cover();
	StartTrace("window shown");

	consoles_.Load(Paths::ConfigDir() / L"consoles.json");
	const bool pretendConsole = !options_.devConsoleHost.empty() || (!options_.playFile.empty() && !options_.noUi);
	if(pretendConsole && !consoles_.Find("aabbccddeeff"))
	{
		// Matches the identity tools/mock_console.py announces. The keys are
		// made up: a session with it can never be established, which is exactly
		// what the connection logic is checked against.
		ConsoleEntry console;
		console.id = "aabbccddeeff";
		console.name = "PS5-Simulee";
		console.host = options_.devConsoleHost.empty() ? "127.0.0.1" : options_.devConsoleHost;
		console.registered = true;
		console.transient = true; // (never saved: it must not reach the real list)
		std::memcpy(console.registKey.data(), "1a2b3c4d", 8);
		console.morning.fill(0x42);
		consoles_.All().push_back(console);
	}
	psn_.Load(Paths::ConfigDir() / L"psn.json");
	InitXbox();
	InitCards();
	InitGames();
	StartTrace("accounts read");

	// The protocol library is built by another compiler: check that both sides
	// agree on every structure before exchanging any.
	const uint32_t sizes[] = PSR_LAYOUT_SIZES;
	if(psr_core_abi_version() != PSR_CORE_ABI_VERSION || psr_core_check_layout(sizes, std::size(sizes)) != 0)
	{
		Fatal(Widen(Tr("distalink_core.dll ne correspond pas à cette version de Distalink. Réinstalle l'application.",
				"distalink_core.dll does not match this version of Distalink. Reinstall the application.")));
		return false;
	}
	if(psr_core_init(CoreLog, nullptr, PSR_LOG_ERROR | PSR_LOG_WARNING | PSR_LOG_INFO) != 0)
	{
		Fatal(Widen(Tr("Le moteur de Lecture à distance n'a pas pu démarrer.", "The Remote Play engine could not start.")));
		return false;
	}
	ApplyLogLevel();
	LogInfo("app", "Protocol library: {}", psr_core_protocol_version());
	VideoDecoder::InstallFfmpegLogging();
	StartTrace("protocol library ready");

	InitUpdates();
	// The entry that starts Distalink with Windows follows the setting and the place
	// of this copy (an upgrade from PSRemote never wrote it; a copy may have moved).
	// Only for an installed copy, never for a test run.
	if(updater_.CanInstall() && !AutomatedRun() && !Paths::DataOverridden() && !settings_.ReadFailed())
		SyncLaunchAtLogin(settings_.GetBool("system.launchAtLogin"));
	display_.Poll(window_.Handle(), true);
	StartTrace("display looked at");

	// Controllers and sound start on their own thread (SDL takes a moment to look
	// at every device): nothing here waits for them. What is asked of them until it runs
	// is kept, and the interface is told when the devices are known.
	// (what that thread reports is wired first: it must find someone to tell)
	input_.SetControllersChanged([this] {
		MainThread::Post([this] {
			// The first time is SDL saying it is up: the sound outputs can be listed too.
			if(!inputAnnounced_)
			{
				inputAnnounced_ = true;
				PushState({ "controllers", "system" });
			}
			else
				PushState({ "controllers" });
		});
	});
	// (SDL announces every device one by one at start-up: taken together, once a second)
	input_.SetAudioOutputsChanged([this] { audioOutputsChanged_ = true; });
	InitWatch();

	psSession_ = std::make_unique<StreamSession>(&device_, &renderer_, &audio_, &input_);
	if(options_.recordStream)
		psSession_->SetRecording(CapturesDir(), 1ull << 30);
	xboxSession_ = std::make_unique<XboxSession>(&device_, &renderer_, &audio_, &input_);
	cardSession_ = std::make_unique<CaptureSession>(&renderer_, &audio_, &input_);
	cardSession_->SetOpened([this](const std::string &consoleId, const std::vector<CaptureFormat> &offered, bool soundWithPictures, const CaptureFormat &chosen) {
		OnCardOpened(consoleId, offered, soundWithPictures, chosen);
	});
	stream_ = psSession_.get();
	RemoteSession::Callbacks callbacks;
	callbacks.changed = [this] { OnStreamChanged(); };
	callbacks.stats = [this](const json &stats) { Emit("stream.stats", stats); };
	callbacks.toast = [this](const char *level, const std::string &message) { Toast(level, message); };
	callbacks.summary = [this](const std::string &consoleId, const SessionSummary &summary) {
		if(ConsoleEntry *console = consoles_.Find(consoleId))
		{
			console->lastSession = summary;
			consoles_.MarkDirty();
			PushState({ "consoles" });
		}
	};
	callbacks.streaming = [this](bool) { UpdateInputRouting(); };
	callbacks.unstable = [this] { OnStreamUnstable(); };
	callbacks.nickname = [this](const std::string &consoleId, const std::string &nickname) {
		ConsoleEntry *console = consoles_.Find(consoleId);
		if(!console)
			return;
		if(console->hostName != nickname)
		{
			console->hostName = nickname;
			consoles_.MarkDirty();
		}
		if(!console->customName && console->name != nickname)
		{
			console->name = nickname;
			consoles_.MarkDirty();
			PushState({ "consoles" });
		}
	};
	callbacks.psnToken = [this] { return PsnTokenForStream(); };
	xboxSession_->SetCallbacks(callbacks);
	cardSession_->SetCallbacks(callbacks);
	psSession_->SetCallbacks(std::move(callbacks));

	shield_.Create(instance_, window_.Handle(), [this](float x, float y) { input_.MousePosition(x, y); });
	input_.SetMenuChord([this] {
		MainThread::Post([this] {
			if((stream_ && stream_->Streaming()) || DevStreamShown())
				RunHotkey("quickMenu");
		});
	});
	input_.SetNavSink([this](const char *action, bool again, float amount) {
		MainThread::Post([this, action, again, amount] {
			if(amount != 0.0f)
				Emit("pad", { { "action", action }, { "amount", std::round(amount * 100.0f) / 100.0f } });
			else
				Emit("pad", { { "action", action }, { "again", again } });
		});
	});
	input_.SetDpadTouchChanged([this](bool swipes) {
		MainThread::Post([this, swipes] {
			if(stream_ && stream_->Streaming())
			{
				Toast("info", swipes ? Tr("Flèches de la manette : glissements sur le pavé tactile.", "D-pad: swipes on the touchpad.")
									 : Tr("Flèches de la manette : rôle normal.", "D-pad: back to normal."));
			}
		});
	});
	// (Windows can end the user's session at any of the steps above: it tells the window directly)
	if(shuttingDown_)
		return false;
	Log::SetSink([this](const LogLine &line) {
		std::lock_guard lock(logMutex_);
		if(pendingLogs_.size() < 400)
			pendingLogs_.push_back(line);
	});

	adapters_ = ListNetworkAdapters();

	renderer_.SetDrawn([this] { window_.Uncover(); });
	renderer_.SetCapabilitiesChanged([this] {
		KeepKnownGraphics();
		if(preview_.Running())
			MeasurePreview(); // (what the preview waited for is there)
		PushState({ "system" });
		if(preview_.Running())
			ApplyRenderConfig(); // (what the user chose may just have become possible)
		// Development playback starts once the renderer can take pictures.
		if(!options_.playFile.empty() && !devPlayback_ && !shuttingDown_)
		{
			if(renderer_.RequestStreamGraphics())
				return;
			devPlayback_ = std::make_unique<DevPlayback>(&device_, &renderer_);
			renderer_.SetStreamName("aabbccddeeff"); // (the pretend console: see StreamJson)
			if(options_.shotFrame >= 0 && !options_.shotFile.empty())
			{
				devPlayback_->SetPictureHook(static_cast<uint64_t>(options_.shotFrame), [this] {
					renderer_.RequestScreenshot(options_.shotFile, options_.shotSource, [](bool ok, std::filesystem::path file) {
						LogInfo("dev", "Screenshot {}: {}", ok ? "saved" : "failed", Narrow(file.wstring()));
					});
				});
			}
			devPlayback_->SetLate(options_.playLateMs, options_.playLateEvery);
			devPlayback_->SetLost(options_.playLostEvery);
			// (with what a stream does to the system: see StreamBoost)
			boost_.Begin(false, settings_.GetBool("net.highPriority"), false);
			devPlayback_->SetJitter(options_.playJitterMs);
			if(!devPlayback_->Start(options_.playFile, settings_.GetString("decoder.mode") != "software", options_.playFps > 0 ? options_.playFps : 60.0))
				LogError("dev", "Cannot play {}", Narrow(options_.playFile));
			else if(!options_.noUi)
				EnterStreamWindow();
			devStreamStartedEpochMs_ = EpochMs();
			ApplyRenderConfig(); // (the rate of the playback is part of it)
			UpdateWindowCorners();
			UpdateInputRouting();
			PushState({ "stream" });
		}
	});
	renderer_.SetDeviceLost([this] { OnGraphicsLost(); });
	StartTrace("sessions ready");

	// Everything but the picture is ready: the graphics device is the last to come.
	if(!WaitForDevice())
	{
		if(!shuttingDown_)
			Fatal(Widen(Tr("Direct3D 11 n'est pas disponible sur cette carte graphique.", "Direct3D 11 is not available on this graphics card.")));
		return false;
	}
	LogInfo("app", "Graphics card: {} (HEVC {}, HEVC 10-bit {})", device_.Info().name, device_.CanDecodeHevc(), device_.CanDecodeHevc10());
	ReadKnownGraphics();
	if(!renderer_.Start(window_.Handle(), &device_, (Paths::LocalDir() / L"rtx").wstring()))
	{
		Fatal(Widen(Tr("L'affichage n'a pas pu démarrer.", "The display could not start.")));
		return false;
	}

	started_ = true;
	// (after the graphics driver: both load libraries, which Windows does one at a time)
	input_.Start(false);
	ApplyAllSettings();
	StartTrace("renderer started, settings applied");

	if(options_.playFile.empty())
	{
		if(settings_.GetBool("net.discovery"))
			StartLanDiscovery();
		SyncProbes();
		discoveryStartedMs_ = SteadyMs();
	}

	if(SetTimer(window_.Handle(), kTickTimer, kTickMs, TimerProc))
		tickIntervalMs_ = kTickMs;
	StartTrace("message loop next");
	// The page was faster than the graphics driver: what it asked for meanwhile.
	for(const std::string &text : std::exchange(earlyMessages_, {}))
		OnWebMessage(text);
	return true;
}

/// Creates the graphics device on a thread of its own (see Init). Until WaitForDevice,
/// nothing else may look at device_.
void App::StartDevice()
{
	deviceThread_ = std::thread([this, card = settings_.GetString("system.gpu")] {
		SetThreadDescription(GetCurrentThread(), L"Distalink graphics start");
		deviceCreated_ = device_.Create(card);
		StartTrace("graphics device created");
	});
}

/// Waits for StartDevice, dispatching messages meanwhile: the browser of the interface
/// attaches its view to the window through them. false: no device, or the application was
/// closed meanwhile (shuttingDown_).
bool App::WaitForDevice()
{
	bool quit = false;
	for(;;)
	{
		MSG message;
		while(!quit && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			quit = message.message == WM_QUIT;
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		// (closing the application, from one of them, waits for the thread itself)
		if(!deviceThread_.joinable())
			break;
		HANDLE thread = deviceThread_.native_handle();
		if(quit || MsgWaitForMultipleObjects(1, &thread, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0 + 1)
		{
			deviceThread_.join();
			break;
		}
	}
	return !quit && !shuttingDown_ && window_.Handle() && deviceCreated_;
}

bool App::CreateWeb()
{
	WebHost::Options options;
	options.userDataDir = (Paths::LocalDir() / L"WebView2").wstring();
	options.uiDir = Paths::UiDir().wstring();
	options.devTools = options_.devTools;
	options.renderWhenCovered = options_.exitAfterSec > 0;
	web_.SetMessageHandler([this](const std::string &text) { OnWebMessage(text); });
	web_.SetFailureHandler([this](WebHost::Failure failure) {
		uiReady_ = false;
		if(failure == WebHost::Failure::BrowserExited)
		{
			// The whole browser process is gone: build the interface again. The
			// stream, if any, keeps running underneath.
			MainThread::Post([this] {
				if(shuttingDown_)
					return;
				web_.Destroy();
				if(!CreateWeb())
					OnCloseRequest();
			});
		}
	});
	const bool started = web_.Create(window_.Handle(), options, [this](bool ok) {
		if(!ok)
		{
			Fatal(Widen(Tr("L'interface n'a pas pu démarrer : le composant Microsoft Edge WebView2 est introuvable ou endommagé.",
					"The interface could not start: the Microsoft Edge WebView2 component is missing or damaged.")));
			OnCloseRequest();
			return;
		}
		window_.RaiseResizeHandle();
		mappedCaptures_.clear();
		MapCaptures();
		MapScenes();
		pageHidden_ = false; // (a view just made is a visible one)
		UpdatePage();
		if(options_.devTools)
			web_.OpenDevTools();
		if(started_)
			UpdateInputRouting();
	});
	if(!started)
	{
		Fatal(Widen(Tr("L'interface n'a pas pu démarrer : le composant Microsoft Edge WebView2 est introuvable.",
				"The interface could not start: the Microsoft Edge WebView2 component is missing.")));
	}
	return started;
}

int App::Run()
{
	MSG message{};
	while(GetMessageW(&message, nullptr, 0, 0) > 0)
	{
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	return static_cast<int>(message.wParam);
}

void App::EnterStreamWindow()
{
	WINDOWPLACEMENT home{};
	if(homeBeforeStream_ || !window_.GetWindowedPlacement(home))
		return;
	homeBeforeStream_ = home;
	homeWasFullscreen_ = window_.Fullscreen();
	const bool minimized = window_.Minimized();
	if(homeWasFullscreen_)
		window_.SetFullscreen(false);
	if(options_.width <= 0)
	{
		StorePlacement(settings_, kHomePlacement, home);
		WINDOWPLACEMENT stream{};
		if(ReadPlacement(settings_, kStreamPlacement, stream))
			ShowPlacement(window_.Handle(), stream, minimized);
	}
}

void App::LeaveStreamWindow()
{
	if(!homeBeforeStream_ || shuttingDown_)
		return;
	WINDOWPLACEMENT stream{};
	if(options_.width <= 0 && window_.GetWindowedPlacement(stream))
		StorePlacement(settings_, kStreamPlacement, stream);
	const bool minimized = window_.Minimized();
	window_.SetFullscreen(false);
	ShowPlacement(window_.Handle(), *homeBeforeStream_, minimized);
	homeBeforeStream_.reset();
	if(homeWasFullscreen_ && !minimized)
		window_.SetFullscreen(true);
}

void App::UpdateWindowCorners()
{
	const bool picture = (stream_ && stream_->Active() && !stream_->Request().disableVideo) || devPlayback_ != nullptr;
	window_.SetSquareCorners(picture && settings_.GetBool("display.direct"));
}

void App::OnCloseRequest()
{
	if(shuttingDown_)
		return;
	WINDOWPLACEMENT placement{};
	if(options_.width <= 0 && window_.GetWindowedPlacement(placement))
		StorePlacement(settings_, homeBeforeStream_ ? kStreamPlacement : kHomePlacement, placement);
	// Ending a session can take a second or two: do it out of sight.
	ShowWindow(window_.Handle(), SW_HIDE);
	Shutdown();
	if(window_.Handle())
		DestroyWindow(window_.Handle());
}

void App::Shutdown()
{
	if(shuttingDown_)
		return;
	shuttingDown_ = true;
	LogInfo("app", "Shutting down{}", window_.SessionEnding() ? " (Windows is closing the session)" : "");
	// Windows ends the program a few seconds after telling it the session closes,
	// whatever it is doing: what must not be lost is written before the rest.
	if(window_.SessionEnding())
	{
		if(options_.overrides.empty())
			settings_.Flush(true);
		consoles_.Flush(true);
		Log::Flush();
	}
	// (closed while it was starting: the thread uses what goes away below)
	if(deviceThread_.joinable())
		deviceThread_.join();
	// (before the sessions end: closing the application is not news for the lookout)
	StopWatching();
	PrepareInstallAtExit();
	if(pendingInstall_ && !updatingEvent_)
		updatingEvent_ = CreateEventW(nullptr, TRUE, TRUE, L"Local\\Distalink.Updating");
	updater_.Stop();
	vfgKit_.Stop();
	dlss5Kit_.Stop();
	releaseNotes_.Stop();
	if(window_.Handle())
		KillTimer(window_.Handle(), kTickTimer);
	// (closed on a game: its last picture goes straight to the disk, nothing here hears of it any more)
	renderer_.SetLastPicture(!settings_.GetBool("scene.keep") ? Renderer::LastPicture{} : [this, folder = scenes_.Folder()](const std::string &of, std::shared_ptr<StillPicture> picture) {
		if(picture && !of.empty())
			sceneWorker_.Post([of, folder, picture = std::move(picture)] { Scenes::Write(folder, of, *picture); });
	});
	// Nothing queued by other threads may run from here on.
	MainThread::Shutdown();
	Log::SetSink(nullptr);
	uiReady_ = false;

	psnLogin_.Close();
	gamesLogin_.Close();
	if(devPlayback_)
		devPlayback_->Stop();
	if(psSession_)
		psSession_->Shutdown();
	if(xboxSession_)
		xboxSession_->Shutdown();
	if(cardSession_)
		cardSession_->Shutdown();
	StopCards();
	boost_.End();
	ClipCursor(nullptr);
	shield_.Destroy();

	++diagEpoch_;
	StopLanDiscovery();
	StopAllProbes();
	CancelRegistration();
	ioWorker_.Stop();
	diagWorker_.Stop();
	captureWorker_.reset();
	preview_.Stop();

	window_.ClearNotification();
	input_.SetTestSink(nullptr);
	input_.SetControllersChanged(nullptr);
	input_.SetAudioOutputsChanged(nullptr);
	input_.SetMenuChord(nullptr);
	input_.SetDpadTouchChanged(nullptr);
	input_.SetHomePressed(nullptr);
	input_.SetNavSink(nullptr);
	input_.SetRumbleSink(nullptr);
	audio_.Close();
	input_.Stop();
	renderer_.Stop();
	sceneWorker_.Stop(); // (a picture on its way to the disk gets there)
	web_.Destroy();
	// Settings forced from the command line are for that run only.
	if(options_.overrides.empty())
		settings_.Flush(true);
	consoles_.Flush(true);
	Log::Flush();
}

// ------------------------------------------------------------- periodic work

void CALLBACK App::TimerProc(HWND, UINT, UINT_PTR id, DWORD)
{
	if(id == kTickTimer && g_app && !g_app->shuttingDown_)
		g_app->OnTick();
}

void App::UpdateTickRate()
{
	if(!tickIntervalMs_ || shuttingDown_)
		return;
	const bool timedWork = (stream_ && stream_->Active()) || devPlayback_ || !keysDown_.empty() || previewTellAtMs_ != 0
			|| (!options_.uiRoute.empty() && uiRouteAtMs_ >= 0) || (options_.bridgeTest && !bridgeTestStarted_);
	const UINT interval = timedWork ? kTickMs : kIdleTickMs;
	if(interval != tickIntervalMs_ && SetTimer(window_.Handle(), kTickTimer, interval, TimerProc))
		tickIntervalMs_ = interval;
}

void App::OnTick()
{
	const int64_t now = SteadyMs();
	// (tasks from other threads normally run on their wake-up message; this catches
	// any whose message could not be posted)
	MainThread::Drain();
	// (one of them may have closed the application)
	if(shuttingDown_)
		return;
	if(psSession_)
		psSession_->Tick();
	if(xboxSession_)
		xboxSession_->Tick();
	if(cardSession_)
		cardSession_->Tick();
	OnWatchTick(now);
	if(previewTellAtMs_ != 0 && now >= previewTellAtMs_)
		TellPreview();
	ReconcileHeldKeys();
	DrainLogs();
	if(uiRouteAtMs_ > 0 && now >= uiRouteAtMs_)
	{
		uiRouteAtMs_ = -1; // once
		std::wstring route;
		for(wchar_t c : Widen(options_.uiRoute))
		{
			// Letters, digits and a few separators only: this goes into a script.
			if(iswalnum(c) || c == L'/' || c == L'-' || c == L'_' || c == L'.' || c == L'?' || c == L'=' || c == L'&')
				route.push_back(c);
		}
		web_.ExecuteScript(L"location.hash = '#/" + route + L"';");
	}
	if(bridgeTestAtMs_ != 0 && !bridgeTestStarted_ && now >= bridgeTestAtMs_)
	{
		bridgeTestStarted_ = true;
		LogInfo("bridge-test", "Starting");
		web_.ExecuteScript(kBridgeTestScript);
	}
	if(DevStreamShown() && now - devLastStatsMs_ >= 250)
	{
		// The interface is shown the test playback as if it were a console.
		devLastStatsMs_ = now;
		const RenderStats render = renderer_.Stats();
		Emit("stream.stats", { { "fps", std::round(render.fps * 10.0) / 10.0 },
									 { "bitrateMbps", 15.0 },
									 { "latencyMs", 1.0 },
									 { "jitterMs", std::round(render.pacingDelayMs * 10.0) / 10.0 },
									 { "lossPct", 0.0 },
									 { "framesLost", 0 },
									 { "framesDropped", render.framesDropped },
									 { "decodeMs", std::round(devPlayback_->DecodeMs() * 10.0) / 10.0 },
									 { "upscaleMs", std::round(render.upscaleMs * 100.0) / 100.0 },
									 { "renderMs", std::round(render.renderMs * 100.0) / 100.0 },
									 { "displayFps", std::round(render.displayFps * 10.0) / 10.0 },
									 { "frameGen", std::round(render.frameGen * 10.0) / 10.0 },
									 { "frameGenDelayMs", std::round(render.frameGenDelayMs * 10.0) / 10.0 },
									 { "frameGenEngine", render.frameGenEngine },
									 { "frameGenCarried", std::round(render.frameGenCarried * 1000.0) / 1000.0 },
									 { "frameGenFrozen", std::round(render.frameGenFrozen * 10000.0) / 10000.0 },
									 { "displayDelayMs", std::round(render.displayDelayMs * 10.0) / 10.0 },
									 { "evenness", std::round(render.evenness * 1000.0) / 1000.0 },
									 { "frameGenGpuMs", std::round(render.frameGenGpuMs * 100.0) / 100.0 },
									 { "gameFps", std::round(render.gameFps * 10.0) / 10.0 },
									 { "health", 100 },
									 { "healthLabel", "excellent" } });
	}
	if(tickIntervalMs_ == kIdleTickMs || now - lastSlowTickMs_ >= kIdleTickMs)
	{
		lastSlowTickMs_ = now;
		OnSlowTick(now);
	}
	UpdateTickRate();
}

void App::OnSlowTick(int64_t now)
{
	OnUpdateTick(now);
	OnXboxTick(now);
	OnCardTick(now);
	OnGamesTick(now);

	// Settings forced from the command line are for that run only.
	if(options_.overrides.empty())
		settings_.Flush();
	consoles_.Flush();

	// A sound output was plugged in or removed: the list shown follows, and the sound
	// itself when the device chosen by name is the one that left or came back.
	if(audioOutputsChanged_.exchange(false))
	{
		audio_.DevicesChanged();
		if(uiReady_)
			PushState({ "system" });
	}

	TellTableTrouble();

	// What was saved could not be read at start-up: say it once, it explains the
	// empty lists and why nothing done now will be kept.
	if(!storageWarned_ && uiReady_ && (settings_.ReadFailed() || consoles_.ReadFailed()))
	{
		storageWarned_ = true;
		Toast("error", Tr("Les réglages ou les consoles enregistrés n'ont pas pu être lus (fichier tenu par un autre programme ?). "
						   "Rien ne sera enregistré cette fois, pour ne pas les écraser : ferme Distalink puis relance-le.",
								"The saved settings or consoles could not be read (file held by another program?). Nothing will be "
								"saved this time, so as not to overwrite them: close Distalink and start it again."));
	}

	// Saved consoles that nothing confirmed a few seconds after start-up are offline.
	if(!offlineSweepDone_ && discoveryStartedMs_ != 0 && now - discoveryStartedMs_ > 3500)
	{
		offlineSweepDone_ = true;
		if(consoles_.MarkUnseenOffline())
			PushState({ "consoles" });
	}

	// First steps: nothing found and nothing saved yet. On a network Windows
	// calls "public" its firewall is the usual reason: say so instead of
	// leaving an empty list.
	if(!discoveryHintDone_ && uiReady_ && discoveryStartedMs_ != 0 && now - discoveryStartedMs_ > 9000)
	{
		discoveryHintDone_ = true;
		if(consoles_.All().empty() && settings_.GetBool("net.discovery") && OnPublicNetwork())
		{
			Toast("info", Tr("Aucune console trouvée pour l'instant. Windows classe ce réseau comme « public » et son pare-feu peut bloquer "
							   "la recherche : ajoute la console par son adresse IP (onglet Consoles), ou passe le réseau en « privé » "
							   "dans les paramètres Windows.",
									"No console found yet. Windows treats this network as \"public\" and its firewall may block the search: "
									"add the console by its IP address (Consoles tab), or switch the network to \"private\" in Windows "
									"settings."));
		}
	}

	// The window may have moved to another monitor, or HDR may have been switched
	// (cheap unless something did change).
	if(display_.Poll(window_.Handle()))
	{
		ApplyRenderConfig();
		PushState({ "system" });
	}

	const bool streaming = stream_ && stream_->Streaming();
	if((streaming && !stream_->Request().disableVideo) || devPlayback_)
	{
		if(renderer_.TakeHdrFailedNotice())
		{
			Toast("warning", Tr("La sortie HDR n'a pas pu être activée : l'image est affichée en SDR.",
									 "HDR output could not be enabled: the picture is shown in SDR."));
		}
		if(renderer_.TakeVsrInactiveNotice())
		{
			Toast("warning", device_.Info().Intel()
									 ? Tr("La super résolution vidéo Intel n'est pas appliquée par le pilote. Le filtre Lanczos est utilisé à la place.",
											   "Intel Video Super Resolution is not being applied by the driver. The Lanczos filter is used instead.")
									 : Tr("RTX Video Super Resolution n'est pas appliqué par le pilote. Active « Super résolution vidéo RTX » dans "
										  "l'application NVIDIA (Système > Vidéo). En attendant, le filtre Lanczos est utilisé.",
											   "RTX Video Super Resolution is not being applied by the driver. Enable \"RTX Video Super Resolution\" in "
											   "the NVIDIA app (System > Video). Meanwhile the Lanczos filter is used."));
		}
		if(renderer_.TakeFrameGenSlowNotice())
		{
			Toast("warning", Tr("La carte graphique ne suit pas ce niveau de génération d'images : il a été réduit pour ce flux.",
									 "The graphics card cannot keep up with this level of frame generation: it was lowered for this stream."));
		}
		if(renderer_.TakeVfgFailedNotice())
		{
			Toast("warning", Tr("NVIDIA VFG n'a pas pu démarrer avec ce flux : le moteur de Distalink calcule les images à sa place.",
									 "NVIDIA VFG could not start with this stream: Distalink's own engine computes the pictures instead."));
		}
		if(renderer_.TakeReflexMissingNotice())
		{
			// The setting goes back to off: left on, this would be said again at every
			// stream, and the settings no longer show a switch that cannot be used here.
			settings_.Reset("display.reflex");
			ApplyRenderConfig();
			Toast("warning", Tr("NVIDIA Reflex n'est pas disponible ici (il faut une GeForce série 900 ou plus récente et un pilote NVIDIA 455 ou plus récent) : "
									"le réglage a été désactivé.",
									 "NVIDIA Reflex is not available here (a GeForce 900 series card or later and NVIDIA driver 455 or later are needed): "
									 "the setting was switched off."));
			PushState({ "settings", "system" });
		}
		// (DLSS, DLSS 5, FSR or XeSS: the renderer says which one it was)
		if(const std::string failed = renderer_.TakeTechnologyFailedNotice(); !failed.empty())
		{
			Toast("warning", std::string(UpscalerLabel(failed, false))
									 + Tr(" n'a pas pu démarrer avec ce flux. Une autre méthode d'agrandissement a pris le relais.",
											 " could not start with this stream. Another upscaling method took over."));
		}
		if(const std::string slow = renderer_.TakeTemporalSlowNotice(); !slow.empty())
		{
			Toast("warning", std::string(UpscalerLabel(slow, false))
									 + Tr(" prend trop de temps sur cette carte graphique : il est retiré pour ce flux, l'agrandissement reste.",
											 " takes too long on this graphics card: it is left out for this stream, the upscaling stays."));
		}
		const RenderStats render = renderer_.Stats();
		if(render.upscaler != pushedUpscaler_ || render.upscalerModel + render.upscalerStill != pushedUpscalerModel_
				|| render.upscalerActive != pushedUpscalerActive_
				|| render.outputWidth != pushedOutWidth_ || render.outputHeight != pushedOutHeight_
				|| render.outputHdr != pushedOutHdr_ || render.outputBits != pushedOutBits_ || render.rtxHdr != pushedRtxHdr_
				|| render.reflex != pushedReflex_)
			PushState({ "stream" });
	}

	// Network adapters change rarely; never query them while a stream is under way,
	// connecting and reconnecting included (Wi-Fi drivers can hiccup when asked for
	// details, and the queries block this thread).
	if(!(stream_ && stream_->Active()) && now - lastNetworkRefreshMs_ > 15000)
	{
		lastNetworkRefreshMs_ = now;
		auto adapters = ListNetworkAdapters();
		const bool gpuListChanged = device_.RefreshAdapterNames();
		if(adapters != adapters_ || gpuListChanged)
		{
			adapters_ = std::move(adapters);
			PushState({ "system" });
		}
	}

	if(resumeAtMs_ != 0 && now >= resumeAtMs_)
	{
		resumeAtMs_ = 0;
		std::string code, message;
		const std::string consoleId = resumeConsoleId_;
		resumeConsoleId_.clear();
		if(!consoleId.empty() && !stream_->Active() && !StartStream(consoleId, resumeProfileId_, "auto", code, message))
		{
			LogWarn("session", "The stream could not resume: {}", message);
			Toast("error", message);
			WatchHandOverFailed();
		}
	}

	if((options_.devConnect || !options_.devConnectTo.empty()) && options_.devXbox.empty() && !devConnectDone_ && discoveryStartedMs_ != 0
			&& now - discoveryStartedMs_ > 2000)
	{
		devConnectDone_ = true;
		std::string code, message;
		const std::string target = options_.devConnectTo.empty() ? "aabbccddeeff" : options_.devConnectTo;
		if(!StartStream(target, "", "lan", code, message))
			LogError("dev", "Cannot start the test stream: {} ({})", message, code);
	}

	if(autoConnectAtMs_ != 0 && now >= autoConnectAtMs_)
	{
		autoConnectAtMs_ = 0;
		if(!stream_->Active())
		{
			for(const auto &console : consoles_.All())
			{
				if(console.pinned && console.registered && !console.hidden)
				{
					std::string code, message;
					if(!StartStream(console.id, "", "auto", code, message))
					{
						LogWarn("session", "The automatic connection could not start: {}", message);
						Toast("error", message);
					}
					break;
				}
			}
		}
	}

	if(options_.exitAfterSec > 0 && (options_.playFile.empty() || devPlayback_))
	{
		if(devStartedMs_ == 0)
			devStartedMs_ = now;
		if(devPlayback_ && devWarmupDropped_ < 0 && now - devStartedMs_ >= 2000)
		{
			const RenderStats settled = renderer_.Stats();
			devWarmupDropped_ = static_cast<int64_t>(settled.framesDropped);
			devWarmupShown_ = settled.picturesShown;
			devWarmupMissed_ = settled.refreshesMissed;
			devWarmupAtMs_ = now;
		}
		if(!devExitRequested_ && static_cast<double>(now - devStartedMs_) / 1000.0 >= options_.exitAfterSec)
		{
			devExitRequested_ = true;
			// (a run against a real console told to leave it in rest mode: the order
			// goes out first, as when the user ends a session; the picture asked for,
			// if any, is taken before it, while the stream still runs)
			if(!devPlayback_ && stream_ && stream_->Active() && settings_.GetString("session.onDisconnect") == "sleep")
			{
				auto rest = [this] {
					stream_->Stop(true);
					devFinishAtMs_ = SteadyMs() + 1500;
				};
				if(!options_.shotFile.empty() && options_.shotFrame < 0 && options_.shotSeriesCount <= 0 && stream_->Streaming())
				{
					renderer_.RequestScreenshot(options_.shotFile, options_.shotSource, [rest](bool ok, std::filesystem::path file) {
						LogInfo("dev", "Screenshot {}: {}", ok ? "saved" : "failed", Narrow(file.wstring()));
						rest();
					});
				}
				else
					rest();
			}
			else
				FinishAutomatedRun();
		}
		if(devFinishAtMs_ != 0 && now >= devFinishAtMs_)
		{
			devFinishAtMs_ = 0;
			FinishAutomatedRun();
		}
	}
}

/// End of a run started with --exit-after: report, save the requested pictures, leave.
void App::FinishAutomatedRun()
{
	if(devPlayback_)
	{
		const RenderStats stats = renderer_.Stats();
		const VideoStreamInfo video = devPlayback_->Info();
		LogInfo("dev",
				"Playback check: {:.1f} fps, shown {:.1f} (x{:.2f}, +{:.1f} ms, {:.2f} ms GPU, game {:.1f} fps), {}x{} -> {}x{}, upscaler {}{} (active {}), upscale {:.2f} ms GPU, render {:.2f} ms CPU, "
				"decode {} {:.2f} ms, dropped {} while settling then {}",
				stats.fps, stats.displayFps, stats.frameGen, stats.frameGenDelayMs, stats.frameGenGpuMs, stats.gameFps, stats.sourceWidth, stats.sourceHeight, stats.outputWidth, stats.outputHeight, stats.upscaler,
				stats.upscalerModel.empty() ? std::string() : " model " + stats.upscalerModel + (stats.upscalerStill.empty() ? "" : " + " + stats.upscalerStill),
				stats.upscalerActive,
				stats.upscaleMs, stats.renderMs, video.hardware ? "GPU" : "CPU", devPlayback_->DecodeMs(), std::max<int64_t>(devWarmupDropped_, 0),
				static_cast<int64_t>(stats.framesDropped) - std::max<int64_t>(devWarmupDropped_, 0));
		LogInfo("dev", "Display: a picture is on screen {:.1f} ms after it came in, evenness {:.1f} %", stats.displayDelayMs, stats.evenness * 100.0);
		// Frame generation over the whole playback once settled, not its last second:
		// pictures shown, and refreshes of the display that did not get theirs in time.
		if(stats.frameGen > 1.0 && devWarmupAtMs_ != 0 && stats.picturesShown >= devWarmupShown_ && stats.refreshesMissed >= devWarmupMissed_)
		{
			const double seconds = std::max(0.001, static_cast<double>(SteadyMs() - devWarmupAtMs_) / 1000.0);
			LogInfo("dev", "Generated pictures ({}): {:.1f} pictures shown per second over {:.1f} s, {} refreshes missed", stats.frameGenEngine,
					static_cast<double>(stats.picturesShown - devWarmupShown_) / seconds, seconds, stats.refreshesMissed - devWarmupMissed_);
		}
	}

	// Only the application's own layers are ever saved (the rendered video and
	// the page), never the screen: a screen capture would show whatever else
	// the user has open.
	auto captureInterface = [this] {
		if(options_.uiShotFile.empty() || !web_.Ready())
		{
			OnCloseRequest();
			return;
		}
		web_.CapturePreview(options_.uiShotFile, [this](bool ok) {
			LogInfo("dev", "Interface picture {}", ok ? "saved" : "failed");
			// Not from inside the page's own callback.
			MainThread::Post([this] { OnCloseRequest(); });
		});
	};
	if(!options_.shotFile.empty() && options_.shotFrame < 0 && options_.shotSeriesCount <= 0
			&& (devPlayback_ || (stream_ && stream_->Streaming())))
	{
		renderer_.RequestScreenshot(options_.shotFile, options_.shotSource, [this, captureInterface](bool ok, std::filesystem::path file) {
			LogInfo("dev", "Screenshot {}: {}", ok ? "saved" : "failed", Narrow(file.wstring()));
			captureInterface();
		});
	}
	else
		captureInterface();
}

void App::DrainLogs()
{
	std::vector<LogLine> lines;
	{
		std::lock_guard lock(logMutex_);
		lines.swap(pendingLogs_);
	}
	if(!uiReady_)
		return;
	// The log is shown by a page of the main window, which asks for the last
	// lines when it opens ("logs.tail"). While a session has the window nothing
	// reads these, and a bad moment on the network writes them by the hundred:
	// each would cost this thread (the one the keyboard goes through) and the
	// page a message for nothing.
	if((stream_ && stream_->Active()) || DevStreamShown())
		return;
	for(const auto &line : lines)
	{
		Emit("log", { { "time", line.timeMs }, { "level", LogLevelName(line.level) }, { "source", line.source }, { "message", line.message } });
	}
}

// ---------------------------------------------------------------- window events

void App::OnResize(int width, int height, bool minimized)
{
	if(minimized)
	{
		UpdatePage();
		return;
	}
	renderer_.Resize(width, height);
	if(window_.Maximized() != windowMaximized_)
	{
		windowMaximized_ = window_.Maximized();
		PushState({ "app" });
	}
	UpdatePage();
	web_.SetBounds(RECT{ 0, 0, width, height });
	if(preview_.Running())
		ApplyRenderConfig(); // (the picture has another size to be made at)
	shield_.Layout();
	if(mouseCaptured_)
		SetMouseCaptured(false);
	if(fullscreenWhenRestored_)
	{
		// The window is back: the fullscreen it was owed (not from inside this resize).
		fullscreenWhenRestored_ = false;
		MainThread::Post([this] {
			if(shuttingDown_ || !stream_ || !stream_->Streaming() || window_.Fullscreen() || window_.Minimized())
				return;
			window_.SetFullscreen(true);
		});
	}
}

void App::OnActivate(bool active)
{
	windowActive_ = active;
	if(!active)
	{
		ReleaseGameInput();
		UpdateInputRouting();
		return;
	}
	GamesMayHaveChanged();
	// The user is here: what the lookout had to say through Windows has been heard.
	window_.ClearNotification();
	window_.FlashTaskbar(false);
	// Windows gives the focus to the window itself once this message returns:
	// hand it to the page (or keep it for the game) right after.
	pageHasFocus_ = false;
	MainThread::Post([this] {
		if(!shuttingDown_)
			UpdateInputRouting();
	});
}

void App::OnPower(bool suspending)
{
	if(suspending)
	{
		if(stream_ && stream_->Active())
		{
			// "session.onSuspend": resume at wake, put the console to rest too, or just leave.
			const std::string action = settings_.GetString("session.onSuspend");
			const bool sleepConsole = action == "sleep" && stream_->Streaming();
			LogInfo("app", "The PC is going to sleep: closing the stream{}", sleepConsole ? " and putting the console in rest mode" : "");
			resumeConsoleId_.clear();
			resumeAtMs_ = 0;
			if(action == "reconnect")
			{
				resumeConsoleId_ = stream_->Request().console.id;
				resumeProfileId_ = stream_->Request().profileId;
			}
			streamEndAsked_ = true;
			stream_->Stop(sleepConsole);
			if(sleepConsole)
			{
				// Windows suspends as soon as this returns: give the order the time
				// to leave, then close the session (what the regular tick would do).
				Sleep(750);
				stream_->Tick();
			}
		}
	}
	else if(!resumeConsoleId_.empty())
		resumeAtMs_ = SteadyMs() + 5000; // leave the network time to come back
}

void App::OnDisplayChange()
{
	// A display mode changed (HDR switched on or off counts): the renderer must know.
	// (still starting: it is told at the end of Init)
	if(display_.Poll(window_.Handle(), true) && started_)
		ApplyRenderConfig();
	PushState({ "system" });
}

void App::OnFullscreenChange(bool)
{
	if(mouseCaptured_)
		SetMouseCaptured(false);
	PushState({ "stream" });
}

/// The graphics driver was restarted under us (update, crash, card unplugged):
/// rebuild the whole display path and resume the stream.
void App::OnGraphicsLost()
{
	if(shuttingDown_)
		return;
	LogWarn("app", "Rebuilding the display after a graphics device loss");
	const bool wasActive = stream_ && stream_->Active();
	std::string consoleId, profileId;
	if(wasActive)
	{
		consoleId = stream_->Request().console.id;
		profileId = stream_->Request().profileId;
		// Ended from here, to be resumed: no alert from the lookout, which follows
		// the resumed stream.
		streamEndAsked_ = true;
		rearmWatch_ = watch_.Armed();
		stream_->Abort();
	}
	if(devPlayback_)
		devPlayback_->Stop();
	const bool previewed = previewWanted_;
	StopPreview();
	renderer_.Stop();
	// (stopping dispatches messages: the window may have been closed meanwhile)
	if(shuttingDown_)
		return;

	const bool created = device_.Create(settings_.GetString("system.gpu"));
	if(created)
	{
		// (another driver may be in place by now, which does more or less than the one before)
		renderer_.ForgetKnownGraphics();
		ReadKnownGraphics();
	}
	if(!created || !renderer_.Start(window_.Handle(), &device_, (Paths::LocalDir() / L"rtx").wstring()))
	{
		Fatal(Widen(Tr("L'affichage n'a pas pu redémarrer après la réinitialisation de la carte graphique.",
				"The display could not restart after the graphics card was reset.")));
		OnCloseRequest();
		return;
	}
	const SIZE client = window_.ClientSize();
	renderer_.Resize(client.cx, client.cy);
	ApplyRenderConfig();
	ApplyFrame(JsonValue<json>(settings_.UiJson(), "host.frame", json::object()));
	// (what was behind the interface went with the device)
	sceneKey_.clear();
	LoadScene(0);
	if(previewed)
		CmdPreviewStart(0, json::object());
	Toast("warning", Tr("Le pilote graphique a redémarré : l'affichage a été reconstruit.", "The graphics driver restarted: the display was rebuilt."));
	if(wasActive)
	{
		resumeConsoleId_ = consoleId;
		resumeProfileId_ = profileId;
		resumeAtMs_ = SteadyMs() + 1500;
	}
	else if(devPlayback_)
		devPlayback_->Start(options_.playFile, settings_.GetString("decoder.mode") != "software", options_.playFps > 0 ? options_.playFps : 60.0);
	PushState({ "system", "stream" });
}

// ----------------------------------------------------------------------- bridge

void App::OnWebMessage(const std::string &text)
{
	if(!started_)
	{
		earlyMessages_.push_back(text);
		return;
	}
	json message = json::parse(text, nullptr, false);
	if(!message.is_object())
		return;
	const int64_t id = JsonValue<int64_t>(message, "id", 0);
	const std::string command = JsonString(message, "cmd");
	if(command.empty())
		return;
	json args = json::object();
	if(auto it = message.find("args"); it != message.end() && it->is_object())
		args = *it;

	LogDebug("bridge", "<- {} #{}", command, id);
	const auto handler = commands_.find(command);
	if(handler == commands_.end())
	{
		LogWarn("bridge", "Unknown command from the interface: {}", command);
		ReplyError(id, "not_implemented", std::string(Tr("Fonction pas encore disponible : ", "Not available yet: ")) + command);
		return;
	}
	try
	{
		(this->*(handler->second))(id, args);
	}
	catch(const std::exception &error)
	{
		LogError("bridge", "{} failed: {}", command, error.what());
		ReplyError(id, "internal", error.what());
	}
}

void App::Reply(int64_t id, const json &result)
{
	if(id == 0)
		return;
	json message = { { "id", id }, { "ok", true } };
	if(!result.is_null())
		message["result"] = result;
	web_.PostJson(JsonDump(message));
}

void App::ReplyError(int64_t id, std::string_view code, const std::string &message)
{
	if(id == 0)
		return;
	web_.PostJson(JsonDump({ { "id", id }, { "ok", false }, { "error", { { "code", code }, { "message", message } } } }));
}

void App::ReplyNotImplemented(int64_t id, const json &)
{
	ReplyError(id, "not_implemented", Tr("Cette fonction arrive dans une prochaine version.", "This feature comes in a later version."));
}

void App::Emit(std::string_view event, const json &data)
{
	if(!uiReady_)
		return;
	web_.PostJson(JsonDump({ { "event", event }, { "data", data } }));
}

void App::PushState(std::initializer_list<std::string_view> slices)
{
	if(!uiReady_)
		return;
	json data = json::object();
	for(std::string_view slice : slices)
		data[std::string(slice)] = SliceJson(slice);
	if(Log::Level() >= LogLevel::Debug)
	{
		std::string names;
		for(std::string_view slice : slices)
			names.append(names.empty() ? "" : ", ").append(slice);
		// (the sound outputs are only known once SDL is up: worth seeing in the log)
		const auto system = data.find("system");
		if(system != data.end())
			names += std::format(" ({} sound outputs)", (*system)["devices"]["audioOutput"].size());
		LogDebug("bridge", "-> state: {}", names);
	}
	Emit("state", data);
}

void App::Toast(std::string_view level, const std::string &message, const json &action)
{
	LogInfo("toast", "[{}] {}", level, message);
	json data = { { "level", level }, { "message", message } };
	if(action.is_object())
		data["action"] = action;
	Emit("toast", data);
}

json App::SliceJson(std::string_view slice)
{
	if(slice == "app")
		return AppJson();
	if(slice == "system")
		return SystemJson();
	if(slice == "settings")
		return settings_.GlobalJson();
	if(slice == "ui")
		return settings_.UiJson();
	if(slice == "profiles")
		return settings_.ProfilesJson(Language());
	if(slice == "consoles")
	{
		json list = consoles_.ToJson();
		for(auto &console : list)
			console["scene"] = SceneJson(JsonString(console, "id"));
		return list;
	}
	if(slice == "psn")
		return psn_.ToJson();
	if(slice == "xbox")
		return XboxJson();
	if(slice == "games")
		return GamesJson();
	if(slice == "controllers")
		return ControllersJson();
	if(slice == "stream")
		return StreamJson();
	return nullptr;
}

json App::AppJson() const
{
	json vfg = vfgKit_.ToJson();
	vfg["waiting"] = vfgWaiting_;
	return { { "name", "Distalink" },
		{ "version", PSR_VERSION },
		{ "protocol", psr_core_protocol_version() },
		{ "firstRun", settings_.FirstRun() },
		{ "mock", false },
		{ "language", Language() },
		{ "maximized", window_.Maximized() },
		// (the picture behind the interface is drawn here, not by the page; the user's own, if any)
		{ "scene", { { "native", true }, { "ownAt", scenes_.OwnAt() } } },
		{ "update", updater_.ToJson() },
		{ "vfg", std::move(vfg) },
		{ "dlss5", dlss5Kit_.ToJson() } };
}

json App::SystemJson()
{
	const GpuInfo &gpu = device_.Info();
	const bool rtx = gpu.Nvidia() && gpu.name.find("RTX") != std::string::npos;
	const bool arc = gpu.Intel() && gpu.name.find("Arc") != std::string::npos;

	json audioOutputs = json::array();
	// (the sound devices are SDL's to list: not before it has started, on its own
	// thread; the list is pushed again the moment it has)
	if(input_.Ready())
	{
		for(const auto &device : AudioOutput::PlaybackDevices())
			audioOutputs.push_back({ { "id", device.name }, { "name", device.name } });
	}
	json gpus = json::array();
	device_.RefreshAdapterNames();
	for(const auto &name : device_.AdapterNames())
		gpus.push_back({ { "id", name }, { "name", name } });

	json system = { { "gpu",
							{ { "name", gpu.name },
									{ "vendor", gpu.VendorName() },
									{ "vsrDriver", renderer_.VsrDriverAvailable() && (rtx || arc) },
									{ "vsrSdk", renderer_.VsrSdkAvailable() },
									{ "rtxPending", renderer_.RtxPending() },
									{ "upscalersPending", renderer_.UpscalersPending() },
									{ "rtxHdr", renderer_.RtxHdrAvailable() },
									{ "dlss", renderer_.DlssAvailable() },
									{ "nvidiaModule", RtxVideo::ModuleState() },
									// (NVIDIA Reflex comes with the NVIDIA module; the driver itself is only
									// asked the first time a stream wants it)
									{ "reflex", gpu.Nvidia() && std::string_view(RtxVideo::ModuleState()) == "installed" && renderer_.ReflexUsable() },
									// (a card NVIDIA Video Frame Generation runs on; its libraries are fetched on demand: "vfg" of the app)
									{ "vfg", CanRunVfg() },
									// (a card DLSS 5 runs on; its library is the user's to give: "dlss5" of the app)
									{ "dlss5", CanRunDlss5() },
									{ "fsr", renderer_.FsrAvailable() },
									{ "xess", renderer_.XessAvailable() },
									{ "fsrName", renderer_.FsrName() },
									{ "xessName", renderer_.XessName() },
									{ "upscalersModule", Upscalers::ModuleState() },
									{ "hevc", device_.CanDecodeHevc() },
									{ "hevc10", device_.CanDecodeHevc10() } } },
		{ "display", DisplayInfoJson(window_.Handle(), display_.State()) },
		{ "network", NetworkAdaptersJson(adapters_) },
		{ "devices", { { "audioOutput", std::move(audioOutputs) }, { "audioInput", json::array() }, { "gpu", std::move(gpus) } } } };
	return system;
}

json App::ControllersJson()
{
	json list = json::array();
	for(const auto &controller : input_.Controllers())
	{
		list.push_back({ { "id", controller.id },
				{ "name", controller.name },
				{ "kind", controller.kind },
				{ "connection", controller.connection },
				{ "batteryPct", controller.batteryPct },
				{ "charging", controller.charging },
				{ "features",
						{ { "rumble", controller.rumble },
								{ "triggerEffects", controller.triggerEffects },
								{ "touchpad", controller.touchpad },
								{ "motion", controller.motion },
								{ "haptics", controller.rumble },
								{ "led", controller.led } } } });
	}
	return list;
}

bool App::DevStreamShown() const
{
	return devPlayback_ && !options_.noUi;
}

json App::StreamJson()
{
	StreamSnapshot snapshot = stream_ ? stream_->Snapshot() : StreamSnapshot{};
	if(DevStreamShown())
	{
		// Test playback: described to the interface as a running stream.
		snapshot = {};
		snapshot.phase = StreamPhase::Streaming;
		snapshot.consoleId = "aabbccddeeff";
		snapshot.profileId = settings_.DefaultProfile().id;
		snapshot.startedAtMs = devStreamStartedEpochMs_;
		snapshot.video = devPlayback_->Info();
		snapshot.haveVideo = snapshot.video.width > 0;
		snapshot.fps = 60;
	}
	const RenderStats render = snapshot.carriesVideo ? renderer_.Stats() : RenderStats{};

	json stream;
	stream["phase"] = StreamPhaseName(snapshot.phase);
	stream["consoleId"] = snapshot.consoleId.empty() ? json(nullptr) : json(snapshot.consoleId);
	stream["profileId"] = snapshot.profileId.empty() ? json(nullptr) : json(snapshot.profileId);
	stream["startedAt"] = snapshot.startedAtMs;
	if(snapshot.phase == StreamPhase::Error)
		stream["error"] = { { "code", snapshot.errorCode }, { "message", snapshot.errorMessage }, { "canRetry", snapshot.errorCanRetry } };
	else
		stream["error"] = nullptr;
	stream["pinIncorrect"] = snapshot.pinIncorrect;
	if(snapshot.phase == StreamPhase::Reconnecting)
		stream["reconnect"] = { { "attempt", std::max(1, snapshot.reconnectAttempt) }, { "max", snapshot.reconnectAttempts } };
	else
		stream["reconnect"] = nullptr;
	if(snapshot.haveVideo)
	{
		const bool tenBitSdr = DevStreamShown() ? options_.keepSdr : (stream_ && stream_->Request().tenBitSdr);
		stream["video"] = { { "width", snapshot.video.width },
			{ "height", snapshot.video.height },
			{ "fps", snapshot.fps },
			{ "codec", !snapshot.cardPixels.empty() ? snapshot.cardPixels : snapshot.video.hevc ? "hevc" : "h264" },
			// (an HDR10 stream asked for its 10 bits alone is shown as SDR: "HEVC 10 bits")
			{ "hdr", snapshot.video.hdr && !tenBitSdr },
			{ "bits", snapshot.video.tenBit ? 10 : 8 } };
	}
	else
		stream["video"] = nullptr;

	// The method really in use, which may differ from the one asked for.
	std::string upscaler = render.upscaler;
	if(upscaler.empty())
		upscaler = settings_.GetString("image.upscaler");
	pushedUpscaler_ = render.upscaler;
	pushedUpscalerModel_ = render.upscalerModel + render.upscalerStill;
	pushedUpscalerActive_ = render.upscalerActive;
	pushedOutWidth_ = render.outputWidth;
	pushedOutHeight_ = render.outputHeight;
	pushedOutHdr_ = render.outputHdr;
	pushedOutBits_ = render.outputBits;
	pushedRtxHdr_ = render.rtxHdr;
	pushedReflex_ = render.reflex;
	std::string upscalerLabel = UpscalerLabel(upscaler, device_.Info().Intel());
	if((upscaler == "dlss" || upscaler == "fsr" || upscaler == "xess") && !render.upscalerModel.empty())
	{
		// Model K is the DLSS 4 generation, L and M the DLSS 4.5 one; FSR and XeSS
		// say themselves what they are ("FSR 3.1.6", "XeSS 2.0.2").
		upscalerLabel = upscaler != "dlss" ? render.upscalerModel
				: std::string(render.upscalerModel == "K" ? "DLSS 4" : "DLSS 4.5") + Tr(" (modèle ", " (model ") + render.upscalerModel + ")";
		// What enlarged the picture before it.
		if(render.upscalerStill == "vsr_sdk")
			upscalerLabel = "RTX VSR + " + upscalerLabel;
		else if(render.upscalerStill == "lanczos")
			upscalerLabel = "Lanczos + " + upscalerLabel;
	}
	// (DLSS 5 works on the picture received: what enlarges comes after it)
	else if(upscaler == "dlss5" && render.upscalerStill == "vsr_sdk")
		upscalerLabel += " + RTX VSR";
	else if(upscaler == "dlss5" && render.upscalerStill == "lanczos")
		upscalerLabel += " + Lanczos";
	stream["upscaler"] = { { "id", upscaler },
		{ "label", upscalerLabel },
		{ "model", render.upscalerModel },
		{ "active", snapshot.carriesVideo && render.upscalerActive },
		{ "outWidth", render.outputWidth },
		{ "outHeight", render.outputHeight } };

	// What the display receives: an HDR10 or an SDR picture, 8 or 10 bits per
	// colour; rtxHdr: that HDR picture is made from an SDR stream by RTX Video HDR;
	// reflex: NVIDIA Reflex is in use for this stream.
	stream["output"] = { { "hdr", render.outputHdr }, { "bits", render.outputBits }, { "rtxHdr", render.rtxHdr }, { "reflex", render.reflex } };

	stream["compare"] = { { "enabled", compare_ }, { "split", compareSplit_ } };
	stream["audio"] = { { "volume", audio_.Volume() }, { "muted", userMuted_ } };
	stream["mic"] = { { "available", false }, { "connected", false }, { "muted", true } };
	stream["recording"] = { { "active", false }, { "seconds", 0 }, { "file", nullptr } };
	stream["keyboard"] = { { "open", snapshot.keyboardOpen }, { "text", snapshot.keyboardText } };
	stream["fullscreen"] = window_.Fullscreen();
	stream["watch"] = WatchJson();
	stream["mouseCaptured"] = mouseCaptured_;
	stream["via"] = snapshot.internet ? "internet" : stream_ && stream_->Request().isCapture && !DevStreamShown() ? "card" : "lan";
	stream["media"] = { { "audio", snapshot.carriesAudio }, { "video", snapshot.carriesVideo } };
	// What was asked of the console; the statistics carry what really arrives.
	stream["requested"] = { { "bitrateKbps", snapshot.requestedBitrateKbps } };
	return stream;
}

// --------------------------------------------------------------------- settings

std::filesystem::path App::CapturesDir() const
{
	const std::string custom = Trim(settings_.GetString("capture.folder"));
	if(!custom.empty())
		return std::filesystem::path(Widen(custom));
	return Paths::DefaultCapturesDir();
}

void App::MapCaptures()
{
	const auto folder = CapturesDir();
	std::error_code ec;
	if(!web_.Ready() || !std::filesystem::is_directory(folder, ec) || folder == mappedCaptures_)
		return;
	web_.MapFolder(kCapturesHost, folder.wstring());
	mappedCaptures_ = folder;
}

std::string App::GraphicsKey() const
{
	// (the modules' libraries by their date and size: another version may do more, or less)
	std::string key = device_.Info().name + "|" + std::to_string(device_.Info().driver) + "|" + PSR_VERSION;
	for(const wchar_t *folder : { L"nvidia", L"upscalers" })
	{
		std::vector<std::string> files;
		std::error_code ec;
		for(std::filesystem::directory_iterator it(Paths::ExeDir() / folder, ec), end; !ec && it != end; it.increment(ec))
		{
			std::error_code ignored;
			if(it->path().extension() == L".dll")
				files.push_back(Narrow(it->path().filename().wstring()) + ":" + std::to_string(it->file_size(ignored)) + ":"
						+ std::to_string(it->last_write_time(ignored).time_since_epoch().count()));
		}
		std::sort(files.begin(), files.end());
		for(const std::string &file : files)
			key += "|" + file;
	}
	return key;
}

void App::ReadKnownGraphics()
{
	std::string text;
	if(!ReadFileText(Paths::LocalDir() / L"graphics.json", text))
		return;
	const json kept = json::parse(text, nullptr, false);
	if(!kept.is_object() || JsonString(kept, "key") != GraphicsKey())
		return;
	Renderer::KnownGraphics known;
	known.vsr = JsonValue<bool>(kept, "vsr", false);
	known.hdr = JsonValue<bool>(kept, "hdr", false);
	known.dlss = JsonValue<bool>(kept, "dlss", false);
	known.fsr = JsonValue<bool>(kept, "fsr", false);
	known.xess = JsonValue<bool>(kept, "xess", false);
	known.fsrName = JsonString(kept, "fsrName");
	known.xessName = JsonString(kept, "xessName");
	renderer_.SetKnownGraphics(known);
	graphicsKept_ = text;
}

void App::KeepKnownGraphics()
{
	Renderer::KnownGraphics known;
	if(shuttingDown_ || !renderer_.GetKnownGraphics(known))
		return;
	const std::string text = JsonDump({ { "key", GraphicsKey() }, { "vsr", known.vsr }, { "hdr", known.hdr }, { "dlss", known.dlss }, { "fsr", known.fsr },
			{ "xess", known.xess }, { "fsrName", known.fsrName }, { "xessName", known.xessName } });
	if(text == graphicsKept_)
		return;
	graphicsKept_ = text;
	sceneWorker_.Post([text] { WriteFileAtomic(Paths::LocalDir() / L"graphics.json", text); });
}

void App::ApplyAllSettings()
{
	ApplyLogLevel();
	ApplyRenderConfig();
	ApplyInputTuning();
	ApplyAudio();
	LoadHotkeys();
}

void App::ApplyLogLevel()
{
	Log::SetSanitize(settings_.GetBool("system.logSanitize"));
	const std::string level = settings_.GetString("system.logLevel");
	if(level == "verbose")
	{
		Log::SetLevel(LogLevel::Debug);
		psr_core_set_log_mask(PSR_LOG_ALL & ~static_cast<uint32_t>(PSR_LOG_DEBUG));
	}
	else if(level == "warning")
	{
		Log::SetLevel(LogLevel::Warning);
		psr_core_set_log_mask(PSR_LOG_ERROR | PSR_LOG_WARNING);
	}
	else
	{
		Log::SetLevel(LogLevel::Info);
		psr_core_set_log_mask(PSR_LOG_ERROR | PSR_LOG_WARNING | PSR_LOG_INFO);
	}
}

namespace {

/// A style of picture ("image.look"): what it adds to the user's own adjustments, which keep
/// working on top of it.
struct PictureLook
{
	const char *id;
	int brightness, contrast, saturation, gamma, temperature, shadows, highlights, vibrance, clarity, grain;
};
constexpr PictureLook kLooks[] = {
	{ "vivid", 0, 8, 0, 0, 0, 0, 0, 30, 25, 0 },
	{ "cinema", 0, 6, -8, 0, 8, 8, -20, 0, 0, 14 },
	{ "soft", 0, -8, 0, 0, 5, 8, -20, 0, 0, 0 },
	{ "visibility", 0, 0, 0, 6, 0, 32, 0, 8, 30, 0 },
	{ "night", -5, 0, 0, 0, 24, 0, -25, 0, 0, 0 },
	{ "mono", 0, 10, -50, 0, 0, 0, 0, 0, 20, 14 },
};

void ApplyLook(const std::string &id, RenderConfig &config)
{
	for(const PictureLook &look : kLooks)
	{
		if(id != look.id)
			continue;
		config.brightness = std::clamp(config.brightness + look.brightness, -50, 50);
		config.contrast = std::clamp(config.contrast + look.contrast, -50, 50);
		config.saturation = std::clamp(config.saturation + look.saturation, -50, 50);
		config.gamma = std::clamp(config.gamma + look.gamma, -50, 50);
		config.temperature = std::clamp(config.temperature + look.temperature, -50, 50);
		config.shadows = std::clamp(config.shadows + look.shadows, -50, 50);
		config.highlights = std::clamp(config.highlights + look.highlights, -50, 50);
		config.vibrance = std::clamp(config.vibrance + look.vibrance, -50, 50);
		config.clarity = std::clamp(config.clarity + look.clarity, 0, 100);
		config.grain = std::clamp(config.grain + look.grain, 0, 100);
		return;
	}
}

} // namespace

void App::ChangeSetting(const std::string &key, const json &value)
{
	std::string error;
	if(!settings_.Set(key, value, error))
	{
		LogWarn("app", "Cannot set {}: {}", key, error);
		return;
	}
	OnSettingChanged(key);
	PushState({ "settings" });
}

void App::NextLook()
{
	const std::string now = settings_.GetString("image.look");
	size_t next = 0; // (from "off" to the first, and from the last back to "off")
	for(size_t i = 0; i < std::size(kLooks); i++)
	{
		if(now == kLooks[i].id)
			next = i + 1;
	}
	const std::string id = next < std::size(kLooks) ? kLooks[next].id : "off";
	ChangeSetting("image.look", id);
	const char *name = id == "vivid" ? Tr("Éclatant", "Vivid") : id == "cinema" ? Tr("Cinéma", "Cinema") : id == "soft" ? Tr("Doux", "Soft")
			: id == "visibility" ? Tr("Visibilité", "Visibility") : id == "night" ? Tr("Nuit", "Night") : id == "mono" ? Tr("Noir et blanc", "Black and white")
			: Tr("Naturel", "Natural");
	Toast("info", std::string(Tr("Style d'image : ", "Picture style: ")) + name);
}

/// The colour table chosen, once it has been read.
std::shared_ptr<const ColorTable> App::PictureTable()
{
	const std::string chosen = Trim(settings_.GetString("image.lut"));
	if(chosen != tableAsked_)
		ReadPictureTable();
	return !chosen.empty() && chosen == tableFile_ ? table_ : nullptr;
}

/// Reads the colour table chosen, or reads it again if its file has changed. On a thread of
/// its own that is never waited for: a file on a share that does not answer would hold the
/// window for as long.
void App::ReadPictureTable()
{
	tableAsked_ = Trim(settings_.GetString("image.lut"));
	tableTrouble_ = false;
	if(tableAsked_.empty())
	{
		table_.reset();
		tableFile_.clear();
		return;
	}
	const bool known = tableAsked_ == tableFile_;
	std::thread([this, chosen = tableAsked_, known, before = tableWritten_] {
		SetThreadDescription(GetCurrentThread(), L"Distalink colour table");
		const std::filesystem::path file(Widen(chosen));
		std::error_code ec;
		const auto written = std::filesystem::last_write_time(file, ec);
		if(known && !ec && written == before)
			return;
		std::string why;
		std::shared_ptr<const ColorTable> table = ColorTable::Load(file, why);
		MainThread::Post([this, chosen, written, table, why] {
			if(chosen != tableAsked_)
				return; // (another one was chosen meanwhile)
			tableFile_ = chosen;
			tableWritten_ = written;
			table_ = table;
			tableTrouble_ = !table;
			if(table)
				LogInfo("app", "Colour table read: {} points along each side", table->size);
			else
				LogWarn("app", "The colour table cannot be used: {}", why);
			ApplyRenderConfig();
			TellTableTrouble();
		});
	}).detach();
}

/// (said once the interface is there: the file is read before that at start-up)
void App::TellTableTrouble()
{
	if(!tableTrouble_ || !uiReady_)
		return;
	tableTrouble_ = false;
	Toast("warning", Tr("Ce fichier de couleurs (.cube) ne peut pas être utilisé : l'image garde ses couleurs.",
							 "This colour file (.cube) cannot be used: the picture keeps its colours."));
}

bool App::CanRunVfg() const
{
	return device_.Info().Nvidia() && std::string_view(RtxVideo::ModuleState()) == "installed" && VfgKit::RunsOn(device_.Info().name);
}

std::wstring App::VfgFolder()
{
	// (development aid: the libraries where a test says they are)
	wchar_t text[512];
	size_t length = 0;
	if(_wgetenv_s(&length, text, std::size(text), L"DISTALINK_VFG_DIR") == 0 && length > 1)
		return text;
	if(!CanRunVfg() || settings_.GetString("image.frameGenEngine") != "nvidia" || settings_.GetString("image.frameGen") == "off")
		return {};
	return vfgKit_.Folder();
}

bool App::CanRunDlss5() const
{
	return device_.Info().Nvidia() && std::string_view(RtxVideo::ModuleState()) == "installed" && Dlss5RunsOn(device_.Info().name);
}

std::wstring App::Dlss5Folder()
{
	// (development aid: the library where a test says it is)
	wchar_t text[512];
	size_t length = 0;
	if(_wgetenv_s(&length, text, std::size(text), L"DISTALINK_DLSS5_DIR") == 0 && length > 1)
		return text;
	if(!CanRunDlss5() || settings_.GetString("image.upscaler") != "dlss5")
		return {};
	return dlss5Kit_.Folder();
}

void App::ApplyRenderConfig()
{
	if(!started_)
		return; // (the graphics device is not there yet: Init does it once it is)
	RenderConfig config;
	config.upscaler = settings_.GetString("image.upscaler");
	config.vsrQuality = settings_.GetInt("image.vsrQuality");
	config.dlssModel = settings_.GetString("image.dlssPreset");
	config.fsrVersion = settings_.GetString("image.fsrVersion");
	config.enlargeBefore = settings_.GetString("image.enlargeBefore");
	config.dlss5Folder = Dlss5Folder();
	config.dlss5Intensity = settings_.GetInt("image.dlss5Intensity");
	const std::string dlss5Style = settings_.GetString("image.dlss5Style");
	config.dlss5Style = dlss5Style == "dark" ? 1 : dlss5Style == "marked" ? 2 : 0;
	config.debugView = options_.debugView;
	config.motionStats = options_.motionStats;
	config.shotWindow = options_.shotWindow;
	config.shotPhase = options_.shotPhase;
	if(options_.shotSeriesCount > 0 && !options_.shotFile.empty())
	{
		config.shotSeriesDir = options_.shotFile;
		config.shotSeriesFirst = options_.shotSeriesFirst;
		config.shotSeriesCount = options_.shotSeriesCount;
		config.shotSeriesStep = options_.shotSeriesStep;
	}
	// "off", "auto" (a new picture at every refresh of the display), "x2" ... "x8"
	const std::string frameGen = settings_.GetString("image.frameGen");
	// (kept for the shortcut that switches it off and on, across restarts too)
	if(frameGen != "off" && frameGen != frameGenBefore_)
	{
		frameGenBefore_ = frameGen;
		settings_.SetUi(kFrameGenBefore, frameGen);
	}
	config.frameGen = frameGen == "auto" ? kFrameGenAll : frameGen.size() == 2 && frameGen[0] == 'x' ? std::clamp(frameGen[1] - '0', 1, 8) : 1;
	config.frameGenCadence = settings_.GetBool("image.frameGenCadence");
	// How far the motion of the last picture is carried on while the next is on its way.
	const std::string priority = settings_.GetString("image.frameGenPriority");
	config.frameGenCarry = priority == "quality" ? 0.0 : priority == "reactive" ? 0.5 : priority == "latency" ? 1.0 : 0.25;
	config.frameGenBridge = settings_.GetBool("image.frameGenBridge");
	config.frameGenAdapt = settings_.GetBool("image.frameGenAdapt");
	config.frameGenEngine = settings_.GetString("image.frameGenEngine");
	config.vfgMode = settings_.GetString("image.frameGenQuality") == "high" ? PSR_NV_FRAMEGEN_HIGH : PSR_NV_FRAMEGEN_MEDIUM;
	config.vfgFolder = VfgFolder();
	config.sharpen = settings_.GetInt("image.sharpen");
	config.scaling = settings_.GetString("image.scaling");
	config.brightness = settings_.GetInt("image.brightness");
	config.contrast = settings_.GetInt("image.contrast");
	config.saturation = settings_.GetInt("image.saturation");
	config.gamma = settings_.GetInt("image.gamma");
	config.hue = settings_.GetInt("image.hue");
	config.temperature = settings_.GetInt("image.temperature");
	config.shadows = settings_.GetInt("image.shadows");
	config.highlights = settings_.GetInt("image.highlights");
	config.vibrance = settings_.GetInt("image.vibrance");
	config.clarity = settings_.GetInt("image.clarity");
	config.grain = settings_.GetInt("image.grain");
	ApplyLook(settings_.GetString("image.look"), config);
	config.table = PictureTable();
	config.tableStrength = settings_.GetInt("image.lutStrength");
	config.cleanup = settings_.GetString("image.cleanup");
	config.deband = settings_.GetString("image.deband");
	config.zoom = settings_.GetInt("image.zoom");
	config.hdrOutput = settings_.GetString("image.hdrOutput");
	config.outputDepth = settings_.GetString("image.outputDepth");
	config.keepSdr = devPlayback_ ? options_.keepSdr : (stream_ && stream_->Active() && stream_->Request().tenBitSdr);
	config.rtxHdr = settings_.GetBool("image.rtxHdr");
	config.rtxHdrContrast = settings_.GetInt("image.rtxHdrContrast");
	config.rtxHdrSaturation = settings_.GetInt("image.rtxHdrSaturation");
	config.rtxHdrMiddleGray = settings_.GetInt("image.rtxHdrMiddleGray");
	config.rtxHdrPeakNits = settings_.GetInt("image.rtxHdrPeak");
	const DisplayState &display = display_.State();
	config.displayHdr = display.hdr;
	config.displayBits = display.bitsPerColor;
	config.displayPeakNits = display.peakNits;
	config.displaySdrWhiteNits = display.sdrWhiteNits;
	config.displayHz = options_.displayHz > 0 ? options_.displayHz : display.refreshHz;
	if(devPlayback_)
		config.streamFps = options_.playFps > 0 ? static_cast<int>(std::lround(options_.playFps)) : 60;
	else if(stream_ && stream_->Active())
		config.streamFps = stream_->Request().fps;
	streamFpsGiven_ = config.streamFps;
	config.forceHdr = options_.forceHdr;
	config.pacing = settings_.GetString("display.smoothness");
	config.vsync = settings_.GetBool("display.vsync");
	config.reflex = settings_.GetBool("display.reflex");
	config.compare = compare_;
	config.compareSplit = compareSplit_;
	const bool preview = preview_.Running();
	if(preview)
		PreviewConfig(config);
	renderer_.SetConfig(config);
	if(preview)
		RefreshPreview(config);
}

void App::ApplyInputTuning()
{
	InputTuning tuning;
	tuning.deadzoneLeft = settings_.GetInt("input.deadzoneLeft");
	tuning.deadzoneRight = settings_.GetInt("input.deadzoneRight");
	tuning.curve = settings_.GetString("input.curve");
	tuning.invertLeftY = settings_.GetBool("input.invertLeftY");
	tuning.invertRightY = settings_.GetBool("input.invertRightY");
	tuning.swapSticks = settings_.GetBool("input.swapSticks");
	tuning.triggerDeadzone = settings_.GetInt("input.triggerDeadzone");
	tuning.rumblePercent = settings_.GetInt("input.rumble");
	tuning.triggerEffects = settings_.GetBool("input.triggerEffects");
	tuning.motion = settings_.GetBool("input.motion");
	tuning.touchpad = settings_.GetBool("input.touchpad");
	tuning.lightbar = settings_.GetBool("input.lightbar");
	tuning.buttonsByPosition = settings_.GetBool("input.buttonsByPosition");
	tuning.background = settings_.GetBool("input.background");
	tuning.keyboard = settings_.GetBool("keyboard.enabled");
	tuning.mouseMode = settings_.GetString("mouse.mode");
	tuning.mouseSensitivity = settings_.GetInt("mouse.sensitivity");
	tuning.mouseGyroWindowMs = settings_.GetInt("mouse.gyroWindow");
	tuning.hapticsMode = settings_.GetString("haptics.mode");
	tuning.hapticsIntensity = settings_.GetInt("haptics.intensity");
	InputHub::ApplyKeyBindings(settings_.Get("keyboard.bindings"), tuning);
	InputHub::ApplyPadRemap(settings_.Get("input.remap"), tuning);
	tuning.menuChord = InputHub::ChordMask(settings_.GetString("input.menuChord"));
	tuning.dpadTouch = settings_.GetBool("input.dpadTouch");
	tuning.dpadTouchChord = InputHub::ChordMask(settings_.GetString("input.dpadTouchChord"));
	// One combination cannot do both (a settings file edited by hand could say so):
	// the quick menu keeps it, the swipe toggle takes its usual one.
	if(tuning.dpadTouchChord != 0 && tuning.dpadTouchChord == tuning.menuChord)
		tuning.dpadTouchChord = InputHub::ChordMask("l1r1");
	tuning.dpadTouchSpeed = settings_.GetInt("input.dpadTouchSpeed");
	input_.SetTuning(tuning);
}

void App::ApplyAudio()
{
	audio_.SetDevice(settings_.GetString("audio.device"));
	audio_.SetVolume(settings_.GetInt("audio.volume"));
	audio_.SetBufferMs(settings_.GetInt("audio.bufferMs"));
	audio_.SetMuted(userMuted_ || (!windowActive_ && settings_.GetBool("audio.muteInBackground")));
}

void App::ApplyFrame(const json &frame)
{
	// { background: "#RRGGBB", dark: bool }, sent by the interface for its theme. (A light one was
	// left by a version before 1.0: the interface writes in white now, and says so in a moment.)
	const std::string background = JsonValue<bool>(frame, "dark", true) ? JsonString(frame, "background", "#0B1622") : "#0B1622";
	unsigned red = 0x0B, green = 0x16, blue = 0x22;
	if(background.size() == 7 && background[0] == '#')
	{
		try
		{
			const unsigned long value = std::stoul(background.substr(1), nullptr, 16);
			red = (value >> 16) & 0xFF;
			green = (value >> 8) & 0xFF;
			blue = value & 0xFF;
		}
		catch(const std::exception &)
		{
		}
	}
	renderer_.SetIdleColor(static_cast<float>(red) / 255.0f, static_cast<float>(green) / 255.0f, static_cast<float>(blue) / 255.0f);
	if(window_.Handle())
		window_.SetFrameAppearance(RGB(red, green, blue), true);
}

void App::OnSettingChanged(const std::string &key)
{
	if(StartsWith(key, "image.") || key == "display.smoothness" || key == "display.vsync" || key == "display.reflex")
		ApplyRenderConfig();
	else if(StartsWith(key, "scene.") || key == "system.streamerMode")
		OnSceneSetting(key);
	else if(key == "home.games")
		OnGamesSetting();
	else if(StartsWith(key, "audio."))
		ApplyAudio();
	else if(StartsWith(key, "input.") || StartsWith(key, "keyboard.") || StartsWith(key, "mouse.") || StartsWith(key, "haptics."))
	{
		// The quick menu and the swipe toggle cannot share one combination of buttons:
		// the menu keeps it, the toggle goes back to its own, and the user is told.
		if(key == "input.menuChord" || key == "input.dpadTouchChord")
		{
			const std::string menu = settings_.GetString("input.menuChord");
			if(menu != "off" && menu == settings_.GetString("input.dpadTouchChord"))
			{
				settings_.Reset("input.dpadTouchChord");
				Toast("info", Tr("Cette combinaison ouvre déjà le menu rapide : la bascule entre flèches et glissements revient sur L1 + R1.",
									  "This combination already opens the quick menu: the switch between D-pad and swipes goes back to L1 + R1."));
			}
		}
		ApplyInputTuning();
		if(key == "mouse.mode")
			SetMouseCaptured(false);
		UpdateInputRouting();
	}
	else if(key == "display.direct")
		UpdateWindowCorners();
	else if(StartsWith(key, "hotkey."))
		LoadHotkeys();
	else if(key == "system.language")
	{
		SetLanguage(settings_.GetString("system.language"));
		PushState({ "app", "profiles", "stream" });
	}
	else if(key == "system.logLevel" || key == "system.logSanitize")
		ApplyLogLevel();
	else if(key == "system.launchAtLogin")
	{
		if(!SetLaunchAtLogin(settings_.GetBool("system.launchAtLogin")))
			LogWarn("app", "Cannot change the launch-at-login entry");
	}
	else if(key == "net.discovery")
	{
		if(settings_.GetBool("net.discovery"))
			StartLanDiscovery();
		else
		{
			StopLanDiscovery();
			// A search that stops sends no last word: what it had seen is forgotten
			// here, or those consoles would look present for ever.
			if(consoles_.ApplyLanDiscovery({}))
				ConsolesChanged();
		}
	}
	else if(key == "capture.folder")
		MapCaptures();
	else if(key == "display.keepAwake" || key == "net.highPriority" || key == "net.wifiStreamingMode")
	{
		if(boost_.Active())
			boost_.Begin(settings_.GetBool("display.keepAwake"), settings_.GetBool("net.highPriority"), settings_.GetBool("net.wifiStreamingMode"));
	}
}

} // namespace psr
