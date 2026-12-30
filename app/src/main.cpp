#include "app/App.h"
#include "app/Updater.h"
#include "util/StartTrace.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace {

/// Command-line options. They are all development aids; a normal launch has none.
///   --devtools              developer tools of the interface
///   --no-ui                 video only, no interface above it
///   --play <file>           play an H.264 / HEVC elementary stream instead of a console
///   --shot <file>           with --exit-after: save the rendered picture before leaving
///   --shot-source           ... the picture as received, before upscaling
///   --shot-window           ... the whole window as presented: framing, zoom and bars included
///   --shot-frame <n>        ... picture number n of the playback rather than the last one
///   --ui-shot <file>        with --exit-after: save a picture of the interface before leaving
///   --exit-after <seconds>  leave by itself; the window stays behind the others
///   --upscaler <id>         override the upscaling method
///   --debug-view motion     DLSS mode: show the motion estimated between pictures
///   --motion-stats          DLSS mode: log figures about that motion
///   --shot-phase <j>        ... the j-th picture generated before picture n (frame generation;
///                           when the game's own rate is followed, j goes up to factor x ratio - 1)
///   --shot-series <first>:<count>[:<step>]
///                           --shot names a folder: every picture shown for `count` pictures of the
///                           playback from `first` on (one every `step`), generated ones included,
///                           is saved there as p<picture>_j<phase>_n<pictures>_r<ratio>.raw
///   --record-stream         also write the video of every PlayStation session, as received, to the
///                           captures folder (flux-<date>-<time>.h265, 1 GB at most per connection):
///                           a file --play reads, to look at a defect again without the console
///   --display-hz <n>        treat the display as showing n pictures per second (frame generation)
///   --play-fps <n>          play the file at n pictures per second instead of 60 (59.94: what a console sends)
///   --play-jitter <ms>      hand the pictures over at their exact time, each late by up to that many
///                           milliseconds (without it: the system timer's own irregularity, about one)
///   --play-late <ms>:<n>    one picture in n of the file comes that many milliseconds late (the
///                           following ones on time), as on a network
///   --play-lost <n>         one picture in n of the file never comes
///   --force-hdr             treat the display as an HDR one, to check the HDR path without it
///                           (a --shot file named *.raw then holds the values sent to the display)
///   --keep-sdr              with --play: show an HDR10 file as SDR, as a PS5 stream asked for
///                           its 10 bits alone ("image.outputDepth") is
///   --set <key>=<value>     override any setting for this run (repeatable)
///   --size <width>x<height> window size
///   --dev-console <host>    add a pretend paired console at this address (tools/mock_console.py)
///   --dev-connect           start a stream to the pretend console after launch
///   --dev-connect-to <id>   start a stream to this paired console after launch (a real one)
///   --dev-range sdr|hdr     PS5: ask for this dynamic range whatever the codec
///   --dev-streaming-type <n>  PS5: send this streaming type (1 H.264, 2 HEVC, 3 HEVC HDR)
///                           in place of the codec's
///   --bridge-test           run every interface command through the real bridge, log the results, exit
///   --ui-route <route>      open the interface on this screen ("settings/image", "about"...)
///   --dev-games <uri>       take the lists of games last played from this test server (tools/mock_games.py)
///   --dev-watch <seconds>   set the lookout that long after the picture arrived
///   --dev-rumble <seconds>  pretend the console makes the controller vibrate, that long after the picture arrived
///   --dev-alerts            let the lookout call the user in such a run too (sound, taskbar, Windows notification)
psr::LaunchOptions ParseArguments()
{
	psr::LaunchOptions options;
	int count = 0;
	LPWSTR *raw = CommandLineToArgvW(GetCommandLineW(), &count);
	if(!raw)
		return options;
	const std::vector<std::wstring> args(raw, raw + count);
	LocalFree(raw);

	for(size_t i = 1; i < args.size(); i++)
	{
		const std::wstring &arg = args[i];
		const bool hasValue = i + 1 < args.size();
		if(arg == L"--devtools")
			options.devTools = true;
		else if(arg == L"--no-ui")
			options.noUi = true;
		else if(arg == L"--shot-source")
			options.shotSource = true;
		else if(arg == L"--shot-window")
			options.shotWindow = true;
		else if(arg == L"--play" && hasValue)
			options.playFile = args[++i];
		else if(arg == L"--shot" && hasValue)
			options.shotFile = args[++i];
		else if(arg == L"--shot-frame" && hasValue)
			options.shotFrame = _wtoi64(args[++i].c_str());
		else if(arg == L"--ui-shot" && hasValue)
			options.uiShotFile = args[++i];
		else if(arg == L"--exit-after" && hasValue)
			options.exitAfterSec = _wtof(args[++i].c_str());
		else if(arg == L"--upscaler" && hasValue)
			options.upscaler = psr::Narrow(args[++i]);
		else if(arg == L"--debug-view" && hasValue)
			options.debugView = psr::Narrow(args[++i]);
		else if(arg == L"--motion-stats")
			options.motionStats = true;
		else if(arg == L"--force-hdr")
			options.forceHdr = true;
		else if(arg == L"--keep-sdr")
			options.keepSdr = true;
		else if(arg == L"--shot-phase" && hasValue)
			options.shotPhase = _wtoi(args[++i].c_str());
		else if(arg == L"--shot-series" && hasValue)
		{
			// first:count[:step]
			const std::wstring &series = args[++i];
			const size_t one = series.find(L':');
			const size_t two = one == std::wstring::npos ? one : series.find(L':', one + 1);
			if(one != std::wstring::npos)
			{
				options.shotSeriesFirst = _wtoi64(series.c_str());
				options.shotSeriesCount = _wtoi64(series.c_str() + one + 1);
				options.shotSeriesStep = two == std::wstring::npos ? 1 : std::max(1, _wtoi(series.c_str() + two + 1));
			}
		}
		else if(arg == L"--record-stream")
			options.recordStream = true;
		else if(arg == L"--display-hz" && hasValue)
			options.displayHz = _wtoi(args[++i].c_str());
		else if(arg == L"--play-fps" && hasValue)
			options.playFps = _wtof(args[++i].c_str());
		else if(arg == L"--play-jitter" && hasValue)
			options.playJitterMs = _wtof(args[++i].c_str());
		else if(arg == L"--play-lost" && hasValue)
			options.playLostEvery = _wtoi(args[++i].c_str());
		else if(arg == L"--play-late" && hasValue)
		{
			const std::wstring value = args[++i];
			const size_t colon = value.find(L':');
			options.playLateMs = _wtoi(value.c_str());
			options.playLateEvery = colon == std::wstring::npos ? 0 : _wtoi(value.c_str() + colon + 1);
		}
		else if(arg == L"--set" && hasValue)
			options.overrides.push_back(psr::Narrow(args[++i]));
		else if(arg == L"--dev-console" && hasValue)
			options.devConsoleHost = psr::Narrow(args[++i]);
		else if(arg == L"--dev-connect")
			options.devConnect = true;
		else if(arg == L"--dev-connect-to" && hasValue)
			options.devConnectTo = psr::Narrow(args[++i]);
		else if(arg == L"--dev-range" && hasValue)
			options.devRange = psr::Narrow(args[++i]);
		else if(arg == L"--dev-streaming-type" && hasValue)
			options.devStreamingType = _wtoi(args[++i].c_str());
		else if(arg == L"--bridge-test")
			options.bridgeTest = true;
		else if(arg == L"--check-update")
			options.checkUpdate = true;
		else if(arg == L"--fetch-vfg")
			options.fetchVfg = true;
		else if(arg == L"--dev-xbox" && hasValue)
			options.devXbox = psr::Narrow(args[++i]);
		else if(arg == L"--dev-games" && hasValue)
			options.devGames = psr::Narrow(args[++i]);
		else if(arg == L"--dev-press" && hasValue)
			options.devPress = psr::Narrow(args[++i]);
		else if(arg == L"--dev-watch" && hasValue)
			options.devWatchSec = _wtof(args[++i].c_str());
		else if(arg == L"--dev-rumble" && hasValue)
			options.devRumbleSec = _wtof(args[++i].c_str());
		else if(arg == L"--dev-alerts")
			options.devAlerts = true;
		else if(arg == L"--ui-route" && hasValue)
			options.uiRoute = psr::Narrow(args[++i]);
		else if(arg == L"--size" && hasValue)
		{
			const std::wstring &size = args[++i];
			const size_t separator = size.find(L'x');
			if(separator != std::wstring::npos)
			{
				options.width = _wtoi(size.substr(0, separator).c_str());
				options.height = _wtoi(size.substr(separator + 1).c_str());
			}
		}
	}
	return options;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
	const psr::LaunchOptions options = ParseArguments();

	// One instance at a time: a second launch brings the first one forward.
	HANDLE instanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\Distalink.Instance");
	if(instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS && options.playFile.empty())
	{
		// The other instance is either running (its window is shown: bring it
		// forward) or closing (its window already hidden or gone: started again right
		// after closing, the user expects it to open, so wait for it to finish). A
		// window that is still being created shows within a moment.
		// One closing to install an update says so (Local\Distalink.Updating, open
		// until it has started the installer): this start then leaves at once, as it
		// always did, or the installer would find it running and give up.
		const auto updating = [] {
			HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, L"Local\\Distalink.Updating");
			if(!event)
				return false;
			CloseHandle(event);
			return true;
		};
		bool acquired = false;
		for(int waited = 0; waited < 15000 && !acquired; waited += 100)
		{
			HWND existing = FindWindowW(L"DistalinkMainWindow", nullptr);
			if(existing && IsWindowVisible(existing))
			{
				if(IsIconic(existing))
					ShowWindow(existing, SW_RESTORE);
				SetForegroundWindow(existing);
				break;
			}
			if(updating())
				break;
			const DWORD wait = WaitForSingleObject(instanceMutex, 100);
			acquired = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
		}
		if(acquired && updating())
		{
			ReleaseMutex(instanceMutex);
			acquired = false;
		}
		if(!acquired)
		{
			CloseHandle(instanceMutex);
			return 0;
		}
	}

	if(FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
		return 1;

	psr::Paths::Init();
	psr::Log::Init(psr::Paths::LocalDir() / L"logs");
	psr::Log::InstallCrashHandler();
	psr::LogInfo("app", "Distalink {} starting", PSR_VERSION);
	psr::StartTrace("log open");

	// An automated check must not take the keyboard away from whoever is working.
	if(options.exitAfterSec > 0)
		showCommand = SW_SHOWNOACTIVATE;

	int result = 1;
	std::optional<psr::UpdateInstall> install;
	{
		psr::App app(instance, options);
		if(app.Init(showCommand))
			result = app.Run();
		install = app.TakePendingInstall();
	}

	if(install)
		psr::LogInfo("update", "Starting the installation of version {}", install->version);
	psr::LogInfo("app", "Distalink exiting with code {}", result);
	// The installer refuses to start while this mutex exists: released first.
	if(instanceMutex)
		CloseHandle(instanceMutex);
	if(install && !psr::LaunchUpdateInstaller(*install))
		psr::LogError("update", "The installer of version {} could not be started ({})", install->version, GetLastError());
	psr::Log::Shutdown();
	CoUninitialize();
	return result;
}
