#pragma once

#include "app/ConsoleStore.h"
#include "app/Games.h"
#include "app/PicturePreview.h"
#include "app/Psn.h"
#include "app/Settings.h"
#include "app/StreamWatch.h"
#include "app/SystemInfo.h"
#include "app/ReleaseNotes.h"
#include "app/Scenes.h"
#include "app/Updater.h"
#include "app/Dlss5Kit.h"
#include "app/VfgKit.h"
#include "audio/AudioOutput.h"
#include "capture/CaptureDevices.h"
#include "capture/CaptureSession.h"
#include "input/InputHub.h"
#include "render/D3DDevice.h"
#include "render/Renderer.h"
#include "stream/StreamSession.h"
#include "ui/InputShield.h"
#include "ui/MainWindow.h"
#include "ui/PsnLoginWindow.h"
#include "ui/WebHost.h"
#include "util/Json.h"
#include "util/Log.h"
#include "util/Worker.h"
#include "xbox/XboxAccount.h"
#include "xbox/XboxSession.h"

#include <windows.h>

#include <cfgmgr32.h>

#include <atomic>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace psr {

class DevPlayback;

/// Options given on the command line (all of them are for development).
struct LaunchOptions
{
	bool devTools = false;
	/// Shows only the video, without the interface above it.
	bool noUi = false;
	/// Plays an H.264 / HEVC elementary stream file instead of a console.
	std::wstring playFile;
	/// Saves the rendered picture to this file, then exits.
	std::wstring shotFile;
	bool shotSource = false;
	/// The saved picture is the window as presented (framing, zoom, bars) instead of the picture alone.
	bool shotWindow = false;
	/// With playFile: saves that picture of the playback (counted from its start,
	/// across loops) instead of the one on screen when leaving. -1: not used.
	int64_t shotFrame = -1;
	/// Saves a picture of the interface to this file before exiting.
	std::wstring uiShotFile;
	double exitAfterSec = 0;
	std::string upscaler;
	/// "motion": shows the motion estimated between pictures instead of the picture (DLSS mode).
	std::string debugView;
	/// Logs figures about the estimated motion twice a second (DLSS mode).
	bool motionStats = false;
	/// Behaves as if the display were in HDR mode, to check the HDR path on a display that is not.
	bool forceHdr = false;
	/// Test playback: an HDR10 file is shown as SDR, as a stream asked for its 10
	/// bits alone is (see RenderConfig::keepSdr).
	bool keepSdr = false;
	/// With shotFrame: saves that generated picture of the interval before it
	/// (1 = the first after the previous picture) instead of the picture itself.
	int shotPhase = 0;
	/// With playFile: shotFile is a folder, and every picture shown for `count`
	/// pictures of the playback (the first one, then one every `step`) is saved in
	/// it, the generated ones included (see RenderConfig::shotSeriesDir).
	int64_t shotSeriesFirst = 0;
	int64_t shotSeriesCount = 0;
	int shotSeriesStep = 1;
	/// Writes the video of every PlayStation session, as received, to the captures
	/// folder (see StreamSession::SetRecording): what to send when a defect of the
	/// picture is to be looked at again without the console.
	bool recordStream = false;
	/// Behaves as if the display showed this many pictures per second (frame
	/// generation never goes above what the display shows). 0: the real figure.
	int displayHz = 0;
	/// Pictures per second of the test playback (60 when not given).
	double playFps = 0;
	/// Test playback: pictures handed over at their exact time, each late by up to this
	/// many milliseconds (negative: the system timer's own irregularity).
	double playJitterMs = -1.0;
	/// Test playback: one picture in playLateEvery comes playLateMs late.
	int playLateMs = 0;
	int playLateEvery = 0;
	/// Test playback: one picture in playLostEvery never comes.
	int playLostEvery = 0;
	/// "key=value" settings applied for this run (the value is JSON, or plain text).
	std::vector<std::string> overrides;
	/// Adds a pretend paired console at this address (see tools/mock_console.py).
	std::string devConsoleHost;
	/// Starts a stream to the pretend console shortly after launch.
	bool devConnect = false;
	/// Starts a stream to this paired console (its id, as in consoles.json) shortly
	/// after launch: a test run against a real console.
	std::string devConnectTo;
	/// PS5 test runs: what the console is asked for apart from the codec
	/// ("sdr", "hdr"; empty: what the codec says), and the streaming type sent in
	/// place of the codec's (0: the codec's).
	std::string devRange;
	int devStreamingType = 0;
	/// Exercises every command of the interface through the real bridge, then exits.
	bool bridgeTest = false;
	/// Screen the interface opens on, as a route ("settings/image", "about"...).
	std::string uiRoute;
	/// Looks for a new version right away, even in an automated run (which never
	/// installs anything).
	bool checkUpdate = false;
	/// Fetches the libraries of NVIDIA Video Frame Generation at once (NVIDIA's licence is accepted by whoever runs it).
	bool fetchVfg = false;
	/// A pretend Xbox account whose streaming servers are this test server
	/// (http://127.0.0.1:port, tests/xbox_fake_console.cpp); with devConnect, a
	/// stream to its console starts by itself.
	std::string devXbox;
	/// The lists of games, and the sign-in that opens Sony's, come from this test server
	/// (http://127.0.0.1:port, tools/mock_games.py).
	std::string devGames;
	/// Presses this button once the stream is live ("cross"), to check the controls.
	std::string devPress;
	/// Sets the lookout this many seconds after the picture arrived (0: not used).
	double devWatchSec = 0;
	/// Pretends the console makes the controller vibrate, this many seconds after
	/// the picture arrived (0: not used).
	double devRumbleSec = 0;
	/// Lets the lookout call the user in a run started by a script too (its sound,
	/// the taskbar, the Windows notification), to check that path.
	bool devAlerts = false;
	int width = 0;
	int height = 0;
};

/// The application: owns every module and is the single place where they meet.
/// It answers the interface's commands (see ui/js/contract.d.ts) and tells it
/// about every change of state. Main thread only.
class App
{
public:
	App(HINSTANCE instance, LaunchOptions options);
	~App();
	App(const App &) = delete;
	App &operator=(const App &) = delete;

	bool Init(int showCommand);
	int Run();
	/// The installation of a new version to start once the application has closed
	/// and released its single-instance mutex (main.cpp does it).
	std::optional<UpdateInstall> TakePendingInstall() { return std::exchange(pendingInstall_, std::nullopt); }

private:
	using Handler = void (App::*)(int64_t id, const json &args);

	// ---- life cycle
	bool CreateWeb();
	void StartDevice();
	bool WaitForDevice();
	void OnCloseRequest();
	void EnterStreamWindow();
	void LeaveStreamWindow();
	/// The window's corners: square while a picture is shown in it (see
	/// MainWindow::SetSquareCorners), unless the settings say otherwise.
	void UpdateWindowCorners();
	/// The folder of NVIDIA's Video Frame Generation libraries; empty when they are not there.
	/// Where the libraries of NVIDIA Video Frame Generation are, when that engine is chosen
	/// and they are there and checked; empty otherwise.
	std::wstring VfgFolder();
	bool CanRunVfg() const;
	std::wstring Dlss5Folder();
	bool CanRunDlss5() const;
	std::shared_ptr<const ColorTable> PictureTable();
	void ReadPictureTable();
	void TellTableTrouble();
	void Shutdown();
	void Fatal(const std::wstring &message);
	static void CALLBACK TimerProc(HWND window, UINT message, UINT_PTR id, DWORD time);
	void UpdateTickRate();
	void OnTick();
	void OnSlowTick(int64_t now);
	void FinishAutomatedRun();

	// ---- window events
	void OnResize(int width, int height, bool minimized);
	void OnActivate(bool active);
	void OnRawInput(HRAWINPUT input);
	void OnRawEvent(const RawEvent &event);
	/// Ctrl, Alt or the Windows key is held and is not itself a key of the game.
	bool ShortcutModifierHeld();
	/// Nothing stays pressed in the game, and the mouse goes back to Windows.
	void ReleaseGameInput();
	/// Releases in the game the keys whose release never reached this window.
	void ReconcileHeldKeys();
	void OnPower(bool suspending);
	void OnDisplayChange();
	void OnFullscreenChange(bool fullscreen);
	void OnGraphicsLost();

	// ---- bridge
	void RegisterCommands();
	void OnWebMessage(const std::string &text);
	void Reply(int64_t id, const json &result = nullptr);
	void ReplyError(int64_t id, std::string_view code, const std::string &message);
	void ReplyNotImplemented(int64_t id, const json &args);
	void Emit(std::string_view event, const json &data);
	void PushState(std::initializer_list<std::string_view> slices);
	void Toast(std::string_view level, const std::string &message, const json &action = nullptr);

	json SliceJson(std::string_view slice);
	json AppJson() const;
	json SystemJson();
	json ControllersJson();
	json StreamJson();

	// ---- commands
	void CmdAppReady(int64_t id, const json &args);
	void CmdProbeGraphics(int64_t id, const json &args);
	void CmdAppWindow(int64_t id, const json &args);
	void CmdAppOpenPath(int64_t id, const json &args);
	void CmdAppOpenExternal(int64_t id, const json &args);
	void CmdAppQuit(int64_t id, const json &args);
	void CmdAppPickFolder(int64_t id, const json &args);
	void CmdSettingsSet(int64_t id, const json &args);
	void CmdSettingsReset(int64_t id, const json &args);
	void CmdUiSet(int64_t id, const json &args);
	void CmdUiOverlay(int64_t id, const json &args);
	void CmdProfilesSave(int64_t id, const json &args);
	void CmdProfilesDuplicate(int64_t id, const json &args);
	void CmdProfilesDelete(int64_t id, const json &args);
	void CmdProfilesReset(int64_t id, const json &args);
	void CmdConsolesScan(int64_t id, const json &args);
	void CmdConsolesAddManual(int64_t id, const json &args);
	void CmdConsolesUpdate(int64_t id, const json &args);
	void CmdConsolesRemove(int64_t id, const json &args);
	void CmdConsolesWake(int64_t id, const json &args);
	void CmdConsolesRegister(int64_t id, const json &args);
	void CmdConsolesRegisterCancel(int64_t id, const json &args);
	void CmdPsnLogin(int64_t id, const json &args);
	void CmdPsnLogout(int64_t id, const json &args);
	void CmdPsnSetAccountId(int64_t id, const json &args);
	void CmdStreamStart(int64_t id, const json &args);
	void CmdStreamStop(int64_t id, const json &args);
	void CmdStreamSendPin(int64_t id, const json &args);
	void CmdStreamButton(int64_t id, const json &args);
	void CmdStreamGoHome(int64_t id, const json &args);
	void CmdStreamKeyboard(int64_t id, const json &args);
	void CmdStreamScreenshot(int64_t id, const json &args);
	void CmdStreamCompare(int64_t id, const json &args);
	void CmdStreamCaptureMouse(int64_t id, const json &args);
	void CmdStreamMute(int64_t id, const json &args);
	void CmdStreamWatch(int64_t id, const json &args);
	void CmdControllersRumbleTest(int64_t id, const json &args);
	void CmdControllersTestMode(int64_t id, const json &args);
	void CmdNetDiagnose(int64_t id, const json &args);
	void CmdCapturesList(int64_t id, const json &args);
	Worker &CaptureWorker();
	void CmdCapturesSmall(int64_t id, const json &args);
	void CmdCapturesReveal(int64_t id, const json &args);
	void CmdCapturesDelete(int64_t id, const json &args);
	void CmdLogsTail(int64_t id, const json &args);
	void CmdUpdateCheck(int64_t id, const json &args);
	void CmdUpdateInstall(int64_t id, const json &args);
	void CmdReleaseNotes(int64_t id, const json &args);
	void CmdVfgInstall(int64_t id, const json &args);
	void CmdVfgCancel(int64_t id, const json &args);
	void CmdVfgRemove(int64_t id, const json &args);
	void CmdDlss5Fetch(int64_t id, const json &args);
	void CmdDlss5Add(int64_t id, const json &args);
	void CmdDlss5Remove(int64_t id, const json &args);
	void CmdXboxLogin(int64_t id, const json &args);
	void CmdXboxLoginCancel(int64_t id, const json &args);
	void CmdXboxLogout(int64_t id, const json &args);
	void CmdXboxRefresh(int64_t id, const json &args);
	void CmdCardsList(int64_t id, const json &args);
	void CmdCardsAdd(int64_t id, const json &args);
	void CmdCardsOffer(int64_t id, const json &args);
	void CmdGamesLink(int64_t id, const json &args);
	void CmdSceneShow(int64_t id, const json &args);
	void CmdSceneChoose(int64_t id, const json &args);
	/// A picture of the user's own, read by `read` on another thread, becomes the background.
	void TakeOwnPicture(int64_t id, bool use, std::function<std::shared_ptr<StillPicture>()> read);
	void CmdPreviewStart(int64_t id, const json &args);
	void CmdPreviewSplit(int64_t id, const json &args);
	void CmdPreviewStop(int64_t id, const json &args);
	void CmdDevStart(int64_t id, const json &args);
	void CmdDevReport(int64_t id, const json &args);
	void CmdDevSanitize(int64_t id, const json &args);

	// ---- settings
	/// What the graphics card can do, as an earlier run found out on it with the same driver
	/// and the same modules (local\graphics.json).
	std::string GraphicsKey() const;
	void ReadKnownGraphics();
	void KeepKnownGraphics();
	void ApplyAllSettings();
	void ApplyRenderConfig();
	void ApplyInputTuning();
	void ApplyAudio();
	void ApplyLogLevel();
	void ApplyFrame(const json &frame);
	void LoadHotkeys();
	/// A setting changed by the application itself, as the interface would.
	void ChangeSetting(const std::string &key, const json &value);
	/// The next picture style ("image.look"), and its name on screen.
	void NextLook();
	void OnSettingChanged(const std::string &key);
	std::filesystem::path CapturesDir() const;
	/// Lets the page show the captures as pictures. The folder is never created
	/// here: it appears with the first capture.
	void MapCaptures();

	// ---- consoles
	struct HostProbe;
	struct RegistContext;
	static void PSR_CALL LanDiscoveryCallback(const psr_host_info *hosts, size_t count, void *user);
	static void PSR_CALL HostDiscoveryCallback(const psr_host_info *hosts, size_t count, void *user);
	static void PSR_CALL RegistCallback(int result, const psr_registered_host *host, void *user);
	void StartLanDiscovery();
	void StopLanDiscovery();
	void SyncProbes();
	void StopAllProbes();
	void OnLanHosts(const std::vector<psr_host_info> &hosts);
	void OnHostProbe(const std::string &host, const std::optional<psr_host_info> &info);
	void ConsolesChanged();
	void OnRegistResult(uint64_t epoch, int result, const std::optional<psr_registered_host> &host);
	bool CancelRegistration();
	void LinkPsnDevices();

	// ---- stream
	bool StartStream(const std::string &consoleId, const std::string &profileId, const std::string &via, std::string &errorCode,
			std::string &errorMessage);
	void LaunchStream(StreamRequest request);
	/// A session other than this one is under way.
	bool AnotherSession(const RemoteSession *wanted) const;
	void OnStreamChanged();
	void OnStreamUnstable();
	void UpdateInputRouting();
	/// The page is out of the way when it shows nothing over the game, and while the window is
	/// minimised: it then has no surface of its own, and its browser gives back what it can.
	void UpdatePage();
	void OnPointer(bool pressed);
	void SetMouseCaptured(bool captured);
	void ToggleFullscreen();
	/// The token for an attempt through PSN; renews it in the background when it expired.
	std::string PsnTokenForStream();
	/// What a renewal of the PSN session brought back, on the main thread: the new
	/// tokens are kept (unless the account changed meanwhile, or another renewal
	/// already replaced the one sent); a session Sony refused for good is dropped
	/// and the user asked to sign in again.
	void ApplyPsnRefresh(const std::string &sentRefreshToken, bool ok, bool refused, const PsnTokens &tokens, const std::string &error);
	void TakeScreenshot(int64_t replyId);
	bool HandleHotkey(unsigned virtualKey);
	void RunHotkey(const std::string &action);
	void DrainLogs();

	// ---- the lookout, and the vibrations shown on screen (AppWatch.cpp)
	void InitWatch();
	/// Called on the controllers' thread.
	void OnRumbleLevel(float left, float right, bool felt);
	void PushRumble();
	/// Sets the lookout on the stream on screen, or calls it off.
	void SetWatch(bool armed);
	void StopWatching();
	void OnWatchTick(int64_t now);
	/// The stream the lookout was set on is no longer there: lost, ended by the
	/// console itself (both are news), or ended from here (which is not).
	void WatchStreamGone();
	/// The stream started over the watched one (see rearmWatch_) did not come: the
	/// lookout says the stream it watched is lost.
	void WatchHandOverFailed();
	/// reason: rumble, picture, sound, lost, ended.
	void WatchFired(const std::string &reason);
	json WatchJson() const;

	// ---- Xbox (AppXbox.cpp)
	void InitXbox();
	json XboxJson() const;
	/// Valid tokens for the account (renewed first when they are old), or null and why.
	void WithXboxAuthorization(std::function<void(const XboxAuthorization *, const std::string &)> done);
	void RefreshXboxConsoles();
	void OnXboxTick(int64_t now);
	void WakeXbox(const ConsoleEntry &console);
	bool StartXboxStream(const ConsoleEntry &console, const StreamProfile &profile, std::string &errorCode, std::string &errorMessage);

	// ---- capture cards (AppCapture.cpp)
	void InitCards();
	void WatchCards();
	void StopCards();
	void OnCardTick(int64_t now);
	void RefreshCards(std::function<void()> then = {});
	void ApplyCards();
	std::vector<std::string> OtherCards(const std::string &consoleId);
	bool StartCard(const ConsoleEntry &console, std::string &errorCode, std::string &errorMessage);
	void OnCardOpened(const std::string &consoleId, const std::vector<CaptureFormat> &offered, bool soundWithPictures, const CaptureFormat &chosen);
	bool PatchCard(int64_t id, ConsoleEntry &console, const json &patch);

	// ---- what is behind the interface (AppScene.cpp)
	struct ScenePicture
	{
		std::string key; // tells one picture from another
		std::filesystem::path file; // empty: the plain colour
	};
	void InitScene();
	ScenePicture SceneFor(const std::string &consoleId) const;
	void LoadScene(int fadeMs);
	json SceneJson(const std::string &consoleId) const;
	std::string SceneUrl(const std::string &name) const;
	void OnLastPicture(const std::string &of, const std::shared_ptr<StillPicture> &picture);
	void OnSceneSetting(const std::string &key);
	void MapScenes();
	void StopPreview();
	void PreviewConfig(RenderConfig &config);
	void RefreshPreview(const RenderConfig &config);
	void MeasurePreview();
	void TellPreview();

	// ---- the games last played (AppGames.cpp)
	void InitGames();
	bool GamesWanted() const;
	std::filesystem::path GamePictures() const;
	json GamesJson() const;
	void OnGamesTick(int64_t now);
	void GamesMayHaveChanged();
	void GamesAfterStream();
	void RefreshGames();
	void RefreshPlayStationGames();
	void RefreshXboxGames();
	void LinkGames(bool quiet, std::function<void(bool linked, bool cancelled)> done);
	void UnlinkGames();
	void SweepGamePictures();
	void OnGamesSetting();

	// ---- updates (AppUpdates.cpp)
	void InitUpdates();
	/// A run started by a script (checks, captures, the bridge test): no automatic
	/// check, and never an installation.
	bool AutomatedRun() const;
	/// Automatic checks: not in automated runs, nor when the user turned them off.
	bool AutomaticUpdates() const;
	void OnUpdateTick(int64_t now);
	void OnUpdateFound(const std::string &version, bool manual);
	void OnUpdateReady(const std::string &version);
	/// Closes the application to install the downloaded version, then starts it again.
	void InstallUpdateNow();
	/// At shutdown: the downloaded version is installed now that the user closes the application.
	void PrepareInstallAtExit();

	HINSTANCE instance_;
	LaunchOptions options_;
	bool shuttingDown_ = false;
	bool uiReady_ = false;
	/// Init is past the graphics device: the state can be told and commands obeyed.
	bool started_ = false;
	/// What the page sent before that, in order.
	std::vector<std::string> earlyMessages_;
	/// Creates device_ while the rest of the application starts.
	std::thread deviceThread_;
	bool deviceCreated_ = false;
	/// The controllers' thread has said once what it found: SDL is up.
	bool inputAnnounced_ = false;

	Settings settings_;
	ConsoleStore consoles_;
	PsnAccount psn_;
	MainWindow window_;
	D3DDevice device_;
	Renderer renderer_;
	WebHost web_;
	InputShield shield_;
	PsnLoginWindow psnLogin_;
	PsnLoginWindow gamesLogin_;
	InputHub input_;
	AudioOutput audio_;
	std::unique_ptr<StreamSession> psSession_;
	std::unique_ptr<XboxSession> xboxSession_;
	std::unique_ptr<CaptureSession> cardSession_;
	/// The session the application drives: the PlayStation one, or the Xbox one or
	/// the capture card's from the moment one of these is asked for.
	RemoteSession *stream_ = nullptr;

	// Capture cards: those plugged in when last looked at, and what each added one offers.
	std::vector<CaptureDevice> cards_;
	struct CardOffer
	{
		std::vector<CaptureFormat> formats;
		std::string running;
		bool soundWithPictures = false;
	};
	std::unordered_map<std::string, CardOffer> cardOffers_;
	HCMNOTIFICATION cardNotices_[2] = {};
	int64_t cardsDueMs_ = 0;
	/// The pace the renderer was last told: a card only says its own once it is open.
	int streamFpsGiven_ = 0;

	// Xbox: the Microsoft account, its sign-in in progress, its consoles' list.
	XboxAccount xbox_;
	struct XboxLoginState
	{
		/// idle, starting, code (shown to the user), signingIn, done, error
		std::string phase = "idle";
		std::string userCode;
		std::string verificationUri;
		int64_t expiresAtMs = 0;
		std::string error;
	} xboxLogin_;
	/// Each sign-in attempt has its number; its thread stops when it is no longer the last.
	std::shared_ptr<std::atomic<uint64_t>> xboxLoginEpoch_ = std::make_shared<std::atomic<uint64_t>>(0);
	std::string xboxError_;
	bool xboxAuthorizing_ = false;
	bool xboxListing_ = false;
	int64_t xboxListDueMs_ = 0;
	bool devPressDone_ = false;
	int64_t devStreamingSinceMs_ = 0;
	std::vector<std::function<void(const XboxAuthorization *, const std::string &)>> xboxWaiters_;
	StreamBoost boost_;
	std::unique_ptr<DevPlayback> devPlayback_;
	/// Blocking calls that must not freeze the window (discovery start / stop,
	/// pairing clean-up, PSN requests).
	Worker ioWorker_{ L"Distalink io" };
	Worker diagWorker_{ L"Distalink diagnostics" };
	/// Pictures read and written: never behind a call to the network.
	Worker sceneWorker_{ L"Distalink pictures" };
	std::unique_ptr<Worker> captureWorker_; // (the small pictures of the captures; from the first one on)
	Scenes scenes_;
	std::string sceneConsole_; // the console whose picture is wanted behind the interface
	std::string sceneKey_;     // the picture there now, or on its way (see SceneFor)
	std::atomic<uint64_t> sceneAsked_{ 0 };
	GameLibrary games_;
	GameServers gameServers_;
	int64_t gamesDueMs_ = 0;   // SteadyMs of the next time they are asked for (0: none planned)
	int64_t gamesAskedMs_ = 0; // ...and of the last
	bool gamesAsking_ = false;
	bool gamesAskingXbox_ = false;
	uint64_t gamesLinkEpoch_ = 0;
	PicturePreview preview_{ &renderer_ };
	bool previewWanted_ = false;
	bool probeAfterPreview_ = false; // (see CmdProbeGraphics)
	float previewSplit_ = 0.5f;
	std::string previewMethod_;
	std::string graphicsKept_; // what local\graphics.json holds
	int64_t previewTellAtMs_ = 0;
	Updater updater_;
	VfgKit vfgKit_;
	Dlss5Kit dlss5Kit_;
	/// What frame generation was set to before the shortcut switched it off.
	std::string frameGenBefore_ = "auto";
	/// The libraries of NVIDIA's frame generation wait for the end of the stream to be downloaded.
	bool vfgWaiting_ = false;
	void TellFilesWait();
	// The colour table last read ("image.lut"), from which file and when that file was written
	std::shared_ptr<const ColorTable> table_;
	std::string tableFile_;
	std::filesystem::file_time_type tableWritten_;
	std::string tableAsked_;    // ...and the one last asked for (see ReadPictureTable)
	bool tableTrouble_ = false; // it could not be read, and the user has not been told yet
	ReleaseNotes releaseNotes_;
	/// The patch notes of a version just found wait for the end of the stream.
	bool releaseNotesWaiting_ = false;
	/// SteadyMs of the next automatic check (0: none planned).
	int64_t updateCheckDueMs_ = 0;
	/// A new version waits for the end of the stream to be downloaded.
	bool updateDownloadWaiting_ = false;
	/// The user asked to install as soon as the download is done.
	bool updateInstallNow_ = false;
	/// The versions already announced by a message (once each).
	std::set<std::string> updateAnnounced_;
	std::optional<UpdateInstall> pendingInstall_;
	/// Local\Distalink.Updating, while this copy closes to install an update: a
	/// second start meanwhile leaves rather than wait (see main.cpp). Never closed: it
	/// must outlive the application object, until the installer is started.
	HANDLE updatingEvent_ = nullptr;

	std::unordered_map<std::string, Handler> commands_;

	// consoles
	psr_discovery *lanDiscovery_ = nullptr;
	std::vector<HostProbe *> probes_;
	int64_t discoveryStartedMs_ = 0;
	bool offlineSweepDone_ = false;
	bool discoveryHintDone_ = false;
	bool storageWarned_ = false;
	/// Sound outputs came or went since the last slow tick (set on the SDL thread).
	std::atomic<bool> audioOutputsChanged_{ false };
	psr_regist *regist_ = nullptr;
	RegistContext *registContext_ = nullptr;
	uint64_t registEpoch_ = 0;
	int64_t psnLoginCallId_ = 0;
	std::atomic<uint64_t> diagEpoch_{ 0 };

	// stream
	bool windowActive_ = true;
	bool windowMaximized_ = false;
	bool pageHasFocus_ = false;
	bool overlayInteractive_ = false;
	/// The page shows something, or is about to (it says so: see CmdUiOverlay).
	bool pageWanted_ = true;
	bool pageHidden_ = false;
	bool mouseCaptured_ = false;
	/// Asked from a menu of the interface, which still had the mouse: the capture
	/// starts when that menu closes.
	bool mouseCaptureWanted_ = false;
	bool userMuted_ = false;
	bool compare_ = false;
	float compareSplit_ = 0.5f;
	std::optional<WINDOWPLACEMENT> homeBeforeStream_;
	bool homeWasFullscreen_ = false;
	/// The picture arrived while the window was minimised: it fills the screen when
	/// the window comes back, not behind the user's back.
	bool fullscreenWhenRestored_ = false;
	/// Whether to go fullscreen was decided for the session on screen (once, when its
	/// picture first appears: a reconnection must not force it again).
	bool fullscreenDecided_ = false;
	/// Counts the stream launches asked for: one waiting for a PSN token gives up
	/// when another launch, a stop or a sign-out came in between.
	uint64_t launchEpoch_ = 0;
	bool psnRefreshRunning_ = false;
	/// Set while stream.start runs for a "wake and play" button: the console is woken
	/// first even when session.wakeOnConnect is off.
	bool startWake_ = false;
	bool wasStreamActive_ = false;
	bool wasStreaming_ = false;
	/// The session on screen was asked to end from here (the user, or the PC going
	/// to sleep), as opposed to the console closing it by itself.
	bool streamEndAsked_ = false;
	/// The stream was started over from here while the lookout watched it (a lower
	/// profile, the display rebuilt): the lookout is set again on the new stream of
	/// the same console as soon as its picture comes.
	bool rearmWatch_ = false;
	std::string pushedUpscaler_;
	std::string pushedUpscalerModel_;
	bool pushedUpscalerActive_ = true;
	int pushedOutWidth_ = 0;
	int pushedOutHeight_ = 0;
	bool pushedOutHdr_ = false;
	int pushedOutBits_ = 8;
	bool pushedRtxHdr_ = false;
	bool pushedReflex_ = false;
	/// What the display the window is on does with colours (HDR mode, bits per colour).
	DisplayWatcher display_;
	std::string resumeConsoleId_;
	std::string resumeProfileId_;
	int64_t resumeAtMs_ = 0;
	int64_t autoConnectAtMs_ = 0;
	bool autoConnectDone_ = false;

	// The lookout ("Vigie"): what it watches, and what it last saw happen.
	StreamWatch watch_;
	/// GetTickCount64 when it was set: what the controllers report is timed that way.
	int64_t watchArmedTick_ = 0;
	int64_t watchArmedEpochMs_ = 0;
	bool watchPictureTold_ = false;
	std::string watchFired_; // rumble, picture, sound, lost; empty: nothing to show
	int64_t watchFiredAtMs_ = 0;
	int64_t watchFiredTick_ = 0;
	int64_t devWatchSinceMs_ = 0;
	bool devWatchDone_ = false;
	int devRumbleStep_ = 0;
	// What the console asks of the controller (left | right << 8 | felt << 16, set
	// on the controllers' thread), and what the page was last told to show.
	std::atomic<uint32_t> rumbleNow_{ 0 };
	std::atomic<bool> rumblePosted_{ false };
	uint32_t rumbleShown_ = 0;
	int64_t rumbleShownMs_ = 0;
	bool rumbleDirty_ = false;

	// keyboard shortcuts
	struct Hotkey
	{
		std::string action;
		unsigned virtualKey = 0;
		unsigned modifiers = 0;
	};
	std::vector<Hotkey> hotkeys_;
	std::set<uint16_t> keysDown_;
	std::set<uint16_t> keysSwallowed_;
	/// Held according to this window, released according to Windows at the last check.
	std::set<uint16_t> keysSuspect_;

	// development playback
	int64_t devStartedMs_ = 0;
	bool devExitRequested_ = false;
	/// A run against a real console leaves once the order to rest has gone out.
	int64_t devFinishAtMs_ = 0;
	/// Pictures dropped while the playback was settling (first two seconds).
	int64_t devWarmupDropped_ = -1;
	/// Pictures shown and generated pictures given up by then, and when that was.
	uint64_t devWarmupShown_ = 0;
	uint64_t devWarmupMissed_ = 0;
	int64_t devWarmupAtMs_ = 0;
	bool devConnectDone_ = false;
	int64_t bridgeTestAtMs_ = 0;
	bool bridgeTestStarted_ = false;
	int64_t uiRouteAtMs_ = 0;
	int64_t devStreamStartedEpochMs_ = 0;
	int64_t devLastStatsMs_ = 0;
	/// A test stream is playing under the interface, which is told a console is streaming.
	bool DevStreamShown() const;

	// periodic work
	UINT tickIntervalMs_ = 0;
	int64_t lastSlowTickMs_ = 0;
	int64_t lastNetworkRefreshMs_ = 0;
	std::vector<NetworkAdapterInfo> adapters_;
	std::filesystem::path mappedCaptures_;

	std::mutex logMutex_;
	std::vector<LogLine> pendingLogs_;
};

} // namespace psr
