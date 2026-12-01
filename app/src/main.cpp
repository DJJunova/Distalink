#include "app/App.h"
#include "app/Updater.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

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
///   --display-hz <n>        treat the display as showing n pictures per second (frame generation)
///   --play-fps <n>          play the file at n pictures per second instead of 60
///   --force-hdr             treat the display as an HDR one, to check the HDR path without it
///                           (a --shot file named *.raw then holds the values sent to the display)
///   --set <key>=<value>     override any setting for this run (repeatable)
///   --size <width>x<height> window size
///   --dev-console <host>    add a pretend paired console at this address (tools/mock_console.py)
///   --dev-connect           start a stream to the pretend console after launch
///   --bridge-test           run every interface command through the real bridge, log the results, exit
///   --ui-route <route>      open the interface on this screen ("settings/image", "about"...)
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
		else if(arg == L"--shot-phase" && hasValue)
			options.shotPhase = _wtoi(args[++i].c_str());
		else if(arg == L"--display-hz" && hasValue)
			options.displayHz = _wtoi(args[++i].c_str());
		else if(arg == L"--play-fps" && hasValue)
			options.playFps = _wtoi(args[++i].c_str());
		else if(arg == L"--set" && hasValue)
			options.overrides.push_back(psr::Narrow(args[++i]));
		else if(arg == L"--dev-console" && hasValue)
			options.devConsoleHost = psr::Narrow(args[++i]);
		else if(arg == L"--dev-connect")
			options.devConnect = true;
		else if(arg == L"--bridge-test")
			options.bridgeTest = true;
		else if(arg == L"--check-update")
			options.checkUpdate = true;
		else if(arg == L"--dev-xbox" && hasValue)
			options.devXbox = psr::Narrow(args[++i]);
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
		if(HWND existing = FindWindowW(L"DistalinkMainWindow", nullptr))
		{
			if(IsIconic(existing))
				ShowWindow(existing, SW_RESTORE);
			SetForegroundWindow(existing);
		}
		CloseHandle(instanceMutex);
		return 0;
	}

	if(FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
		return 1;

	psr::Paths::Init();
	psr::Log::Init(psr::Paths::LocalDir() / L"logs");
	psr::LogInfo("app", "Distalink {} starting", PSR_VERSION);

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
	psr::Log::Shutdown();
	// The installer refuses to start while this mutex exists: released first.
	if(instanceMutex)
		CloseHandle(instanceMutex);
	if(install)
		psr::LaunchUpdateInstaller(*install);
	CoUninitialize();
	return result;
}
