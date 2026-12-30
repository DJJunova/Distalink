// New versions of the application: when to look for one, when to download it,
// when to install it. The work itself is done by Updater.
//
// Rules, in the order of the project's priorities: nothing is downloaded during a
// stream (it has the network), nothing is ever installed during one, and nothing
// is installed without the user having either asked for it or chosen "download
// and install" (the default) — then it happens when they close Distalink.
#include "app/App.h"

#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

namespace psr {

namespace {

// The first check waits until the application has settled; then twice a day.
constexpr int64_t kFirstCheckDelayMs = 20 * 1000;
constexpr int64_t kCheckEveryMs = 12LL * 60 * 60 * 1000;

} // namespace

bool App::AutomatedRun() const
{
	return options_.exitAfterSec > 0 || options_.bridgeTest || options_.checkUpdate || !options_.playFile.empty() || !options_.shotFile.empty()
		|| !options_.uiShotFile.empty() || !options_.devConsoleHost.empty() || !options_.devXbox.empty();
}

bool App::AutomaticUpdates() const
{
	return !AutomatedRun() && settings_.GetString("system.updates") != "off";
}

void App::InitUpdates()
{
	Updater::Callbacks callbacks;
	callbacks.changed = [this] {
		// "Install now" was for that download: when it fails, a later automatic
		// check must not close Distalink to install without being asked again.
		if(updater_.GetPhase() == Updater::Phase::Error)
			updateInstallNow_ = false;
		if(uiReady_)
			PushState({ "app" });
	};
	callbacks.found = [this](const std::string &version, bool manual) { OnUpdateFound(version, manual); };
	callbacks.ready = [this](const std::string &version) { OnUpdateReady(version); };
	updater_.Init(std::move(callbacks));
	vfgKit_.Init([this] {
		ApplyRenderConfig(); // (its folder, once it is there and checked)
		if(uiReady_)
			PushState({ "app" });
	});
	dlss5Kit_.Init([this] {
		ApplyRenderConfig(); // (the same)
		if(uiReady_)
			PushState({ "app" });
	});
	releaseNotes_.Init();
	updateCheckDueMs_ = SteadyMs() + kFirstCheckDelayMs;
	if(options_.checkUpdate)
		updater_.Check(true);
	if(options_.fetchVfg)
		vfgKit_.Download();
}

void App::OnUpdateTick(int64_t now)
{
	if(shuttingDown_)
		return;
	const bool session = stream_ && stream_->Active();
	const bool install = settings_.GetString("system.updates") == "install";
	// (follows the setting: "notify only" chosen meanwhile installs nothing at exit)
	updater_.SetInstallAtExit(install && updater_.GetPhase() == Updater::Phase::Ready);

	if(session && vfgKit_.GetPhase() == VfgKit::Phase::Downloading)
	{
		vfgKit_.Cancel();
		vfgWaiting_ = true;
		TellFilesWait();
	}
	else if(vfgWaiting_ && !session)
	{
		vfgWaiting_ = false;
		vfgKit_.Download();
	}
	Dlss5Kit::Moment moment;
	moment.ms = now;
	moment.runs = CanRunDlss5() && (!AutomatedRun() || Dlss5Kit::Tested());
	moment.chosen = settings_.GetString("image.upscaler") == "dlss5";
	// (it comes with the application, as its new versions do: under the same setting)
	moment.unasked = install;
	moment.playing = session;
	if(dlss5Kit_.Tick(moment))
		TellFilesWait();
	if(releaseNotesWaiting_ && !session)
	{
		releaseNotesWaiting_ = false;
		releaseNotes_.Fetch();
	}
	if(updateDownloadWaiting_ && !session && !updater_.Busy())
	{
		updateDownloadWaiting_ = false;
		updater_.Download();
	}
	if(updateCheckDueMs_ != 0 && now >= updateCheckDueMs_)
	{
		updateCheckDueMs_ = now + kCheckEveryMs;
		if(AutomaticUpdates() && !updater_.Busy() && updater_.GetPhase() != Updater::Phase::Ready)
			updater_.Check(false);
	}
}

void App::OnUpdateFound(const std::string &version, bool manual)
{
	const bool session = stream_ && stream_->Active();
	// Its patch notes, kept here: they read before installing it, and once it is
	// installed even without a connection.
	releaseNotesWaiting_ = true;
	// "Download and install": the download starts by itself, out of a stream's way.
	if((settings_.GetString("system.updates") == "install" || updateInstallNow_) && updater_.CanInstall())
	{
		if(session)
			updateDownloadWaiting_ = true;
		else
			updater_.Download();
		return;
	}
	// Otherwise a message says so, once per version (a check asked for by the user
	// shows its answer where it was asked).
	if(manual || !updateAnnounced_.insert(version).second)
		return;
	const json action = updater_.CanInstall()
		? json{ { "label", Tr("Installer", "Install") }, { "cmd", "app.update.install" } }
		: json{ { "label", Tr("Voir", "View") }, { "cmd", "app.openExternal" }, { "args", { { "url", updater_.ToJson().value("url", "") } } } };
	Toast("info", std::string("Distalink ") + version + Tr(" est disponible.", " is available."), action);
}

void App::OnUpdateReady(const std::string &version)
{
	if(updateInstallNow_)
	{
		updateInstallNow_ = false;
		if(!(stream_ && stream_->Active()))
		{
			InstallUpdateNow();
			return;
		}
	}
	if(settings_.GetString("system.updates") != "install")
		return;
	updater_.SetInstallAtExit(true);
	if(updateAnnounced_.insert(version).second)
		Toast("info",
				std::string("Distalink ") + version
						+ Tr(" est prête : elle s'installera quand tu fermeras Distalink.", " is ready: it will be installed when you close Distalink."),
				{ { "label", Tr("Installer maintenant", "Install now") }, { "cmd", "app.update.install" } });
}

void App::InstallUpdateNow()
{
	if(AutomatedRun())
	{
		LogInfo("update", "Version {} would be installed now (not in a test run)", updater_.LatestVersion());
		return;
	}
	std::optional<UpdateInstall> install = updater_.InstallCommand(true);
	if(!install)
		return;
	pendingInstall_ = std::move(install);
	LogInfo("update", "Closing to install version {}", pendingInstall_->version);
	window_.RequestClose();
}

void App::PrepareInstallAtExit()
{
	// Windows closing the session is not the moment: the installer would be cut off.
	// A test run never installs anything.
	if(pendingInstall_ || window_.SessionEnding() || AutomatedRun())
		return;
	if(!updater_.InstallAtExit() || settings_.GetString("system.updates") != "install")
		return;
	pendingInstall_ = updater_.InstallCommand(false);
	if(pendingInstall_)
		LogInfo("update", "Version {} is installed now that Distalink closes", pendingInstall_->version);
}

void App::CmdUpdateCheck(int64_t id, const json &)
{
	updater_.Check(true);
	Reply(id);
}

// NVIDIA Video Frame Generation: its libraries come from NVIDIA, at the user's request and
// under NVIDIA's licence, which the interface has shown (see VfgKit).
void App::CmdVfgInstall(int64_t id, const json &args)
{
	if(!CanRunVfg())
	{
		ReplyError(id, "card", Tr("Il faut une GeForce RTX série 40 ou plus récente.", "A GeForce RTX 40 series card or later is needed."));
		return;
	}
	if(!JsonValue<bool>(args, "licenceAccepted", false))
	{
		ReplyError(id, "invalid", "licenceAccepted");
		return;
	}
	if(stream_ && stream_->Active())
	{
		vfgWaiting_ = true;
		TellFilesWait();
	}
	else
		vfgKit_.Download();
	Reply(id);
}

/// Nearly 200 MB would take their share of the network the stream is on.
void App::TellFilesWait()
{
	Toast("info", Tr("Les fichiers de NVIDIA se téléchargeront à la fin de la partie.", "NVIDIA's files will be downloaded when the stream ends."));
	PushState({ "app" });
}

void App::CmdVfgCancel(int64_t id, const json &)
{
	vfgWaiting_ = false;
	vfgKit_.Cancel();
	Reply(id);
}

void App::CmdVfgRemove(int64_t id, const json &)
{
	// (the engine goes back to Distalink's own first: the files are then no longer in use)
	vfgWaiting_ = false;
	settings_.Reset("image.frameGenEngine");
	ApplyRenderConfig();
	vfgKit_.Remove();
	PushState({ "settings", "app" });
	Reply(id);
}

// DLSS 5: its library comes from NVIDIA by itself (see Dlss5Kit, and OnUpdateTick). Should that
// fail, it is tried again, or the user points at a file they have.
void App::CmdDlss5Fetch(int64_t id, const json &)
{
	if(!CanRunDlss5())
	{
		ReplyError(id, "card", Tr("Il faut une GeForce RTX série 50 ou plus récente.", "A GeForce RTX 50 series card or later is needed."));
		return;
	}
	dlss5Kit_.Retry();
	Reply(id);
}

void App::CmdDlss5Add(int64_t id, const json &args)
{
	if(!CanRunDlss5())
	{
		ReplyError(id, "card", Tr("Il faut une GeForce RTX série 50 ou plus récente.", "A GeForce RTX 50 series card or later is needed."));
		return;
	}
	const std::string path = JsonString(args, "path");
	if(path.empty())
	{
		ReplyError(id, "invalid", "path");
		return;
	}
	dlss5Kit_.Add(std::filesystem::path(Widen(path)));
	Reply(id);
}

void App::CmdDlss5Remove(int64_t id, const json &)
{
	// (another technology takes over first: the file is then no longer in use)
	if(settings_.GetString("image.upscaler") == "dlss5")
		settings_.Reset("image.upscaler");
	ApplyRenderConfig();
	dlss5Kit_.Remove();
	PushState({ "settings", "app" });
	Reply(id);
}

void App::CmdUpdateInstall(int64_t id, const json &)
{
	if(stream_ && stream_->Active())
	{
		ReplyError(id, "busy", Tr("L'installation attendra la fin du flux.", "Installing waits for the end of the stream."));
		return;
	}
	if(!updater_.CanInstall())
	{
		ReplyError(id, "unsupported",
				Tr("Cette copie de Distalink ne s'installe pas elle-même : télécharge la nouvelle version depuis sa page.",
						"This copy of Distalink does not install itself: download the new version from its page."));
		return;
	}
	switch(updater_.GetPhase())
	{
	case Updater::Phase::Ready:
		Reply(id);
		InstallUpdateNow();
		return;
	case Updater::Phase::Downloading:
		updateInstallNow_ = true;
		Reply(id);
		return;
	case Updater::Phase::Available:
	case Updater::Phase::Error:
		if(!updater_.LatestVersion().empty())
		{
			updateInstallNow_ = true;
			updateDownloadWaiting_ = false;
			updater_.Download();
			Reply(id);
			return;
		}
		break;
	default:
		break;
	}
	ReplyError(id, "invalid_state", Tr("Aucune nouvelle version à installer.", "No new version to install."));
}

void App::CmdReleaseNotes(int64_t id, const json &args)
{
	auto reply = [this, id](bool failed) {
		json result = releaseNotes_.ToJson();
		result["failed"] = failed;
		Reply(id, result);
	};
	// "auto": nobody asked, so not when the user turned the automatic checks off.
	const std::string fetch = JsonString(args, "fetch", "no");
	const bool wanted = fetch == "yes" || (fetch == "auto" && AutomaticUpdates());
	if(!wanted || releaseNotes_.Fresh())
	{
		reply(false);
		return;
	}
	releaseNotes_.Fetch([reply](bool ok) { reply(!ok); });
}

} // namespace psr
