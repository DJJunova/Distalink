// The lookout ("Vigie") and the vibrations shown on screen: both live on what
// the console asks of the controller, which InputHub reports whether or not a
// controller is there to render it.
#include "app/App.h"

#include "app/MainThread.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <cmath>

namespace psr {

static_assert(StreamWatch::kWidth == Renderer::kProbeWidth && StreamWatch::kHeight == Renderer::kProbeHeight,
		"the lookout reads the pictures the renderer's probe makes");

namespace {

/// How long after the lookout is set a button of the game still belongs to
/// "before" (the hand leaving the controller).
constexpr int64_t kWatchGraceMs = 1500;

} // namespace

void App::InitWatch()
{
	input_.SetRumbleSink([this](float left, float right, bool felt) { OnRumbleLevel(left, right, felt); });
}

/// Controllers' thread: the console changed what it asks of the controller.
void App::OnRumbleLevel(float left, float right, bool felt)
{
	watch_.Rumble(std::max(left, right));
	const auto byte = [](float level) { return static_cast<uint32_t>(std::lround(std::clamp(level, 0.0f, 1.0f) * 255.0f)); };
	rumbleNow_.store(byte(left) | (byte(right) << 8) | (felt ? 1u << 16 : 0u), std::memory_order_relaxed);
	// One message to the main thread at a time: it reads the latest level.
	if(!rumblePosted_.exchange(true))
	{
		MainThread::Post([this] {
			rumblePosted_ = false;
			if(!shuttingDown_)
				PushRumble();
		});
	}
}

/// The vibrations as the page shows them ("input.visualRumble"): always, or only
/// when no controller in the player's hands renders them.
void App::PushRumble()
{
	const uint32_t packed = rumbleNow_.load(std::memory_order_relaxed);
	const bool felt = (packed >> 16) & 1u;
	const std::string mode = settings_.GetString("input.visualRumble");
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	const bool show = streaming && (mode == "always" || (mode == "auto" && !felt));
	const uint32_t levels = show ? (packed & 0xFFFFu) : 0u;
	if(levels == rumbleShown_)
	{
		rumbleDirty_ = false;
		return;
	}
	// Not more often than a display shows pictures: a busy scene changes the level
	// a hundred times a second, and each change is a message to the page. (The
	// end of a vibration is never held back.)
	const int64_t now = SteadyMs();
	if(levels != 0 && now - rumbleShownMs_ < 15)
	{
		rumbleDirty_ = true;
		return;
	}
	rumbleDirty_ = false;
	rumbleShown_ = levels;
	rumbleShownMs_ = now;
	const auto level = [](uint32_t value) { return std::round(static_cast<double>(value) / 255.0 * 1000.0) / 1000.0; };
	Emit("stream.rumble", { { "left", level(levels & 0xFFu) }, { "right", level((levels >> 8) & 0xFFu) } });
}

json App::WatchJson() const
{
	const StreamWatch::Config &config = watch_.Settings();
	const bool armed = watch_.Armed();
	json fired = nullptr;
	if(!watchFired_.empty())
		fired = { { "reason", watchFired_ }, { "at", watchFiredAtMs_ } };
	return { { "armed", armed },
		{ "since", armed ? watchArmedEpochMs_ : 0 },
		{ "watching",
				{ { "rumble", armed && config.rumble }, { "picture", armed && watch_.PictureWatched() }, { "sound", armed && config.sound } } },
		{ "fired", fired } };
}

void App::StopWatching()
{
	watch_.Disarm();
	renderer_.SetPictureProbe(nullptr);
	audio_.SetMeasuring(false);
}

void App::SetWatch(bool armed)
{
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	if(armed && !streaming)
		return;
	if(!armed)
	{
		if(!watch_.Armed())
			return;
		StopWatching();
		PushState({ "stream" });
		return;
	}

	StreamWatch::Config config;
	config.rumble = settings_.GetBool("watch.rumble");
	const std::string picture = settings_.GetString("watch.picture");
	config.pictureShare = picture == "off" ? 0.0 : picture == "low" ? 0.6 : picture == "high" ? 0.1 : 0.3;
	config.sound = settings_.GetBool("watch.sound");
	// A session that carries no picture or no sound has none to watch; a card brings no vibration.
	if(stream_ && stream_->Streaming() && !DevStreamShown())
	{
		if(stream_->Request().isCapture)
			config.rumble = false;
		const StreamSnapshot snapshot = stream_->Snapshot();
		if(!snapshot.carriesVideo)
			config.pictureShare = 0.0;
		if(!snapshot.carriesAudio)
			config.sound = false;
	}
	if(!config.rumble && config.pictureShare <= 0 && !config.sound)
	{
		Toast("warning", Tr("La vigie n'a rien à surveiller : choisis au moins un signal dans Réglages > Application > Vigie.",
								 "The lookout has nothing to watch: choose at least one signal in Settings > Application > Lookout."));
		return;
	}

	watchFired_.clear();
	watchFiredAtMs_ = 0;
	watchPictureTold_ = false;
	window_.ClearNotification();
	window_.FlashTaskbar(false);
	watchArmedTick_ = static_cast<int64_t>(GetTickCount64());
	watchArmedEpochMs_ = EpochMs();
	watch_.Arm(config, SteadyMs());
	if(config.pictureShare > 0)
		renderer_.SetPictureProbe([this](const uint8_t *bgra, int width, int height, int stride) { watch_.Picture(bgra, width, height, stride); });
	else
		renderer_.SetPictureProbe(nullptr);
	audio_.SetMeasuring(config.sound);
	LogInfo("watch", "Lookout set (vibration {}, picture {:.0f} %, sound {})", config.rumble, config.pictureShare * 100.0, config.sound);
	Toast("info", Tr("Vigie activée : fais autre chose, Distalink te prévient quand il se passe quelque chose.",
						  "Lookout on: do something else, Distalink tells you when something happens."));
	PushState({ "stream" });
}

/// About ten times a second while a stream is on.
void App::OnWatchTick(int64_t now)
{
	if(rumbleDirty_)
		PushRumble();

	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();

	// Development aids: the lookout set, and a vibration from a pretend console, a
	// given time after the picture arrived.
	if(streaming && (options_.devWatchSec > 0 || options_.devRumbleSec > 0))
	{
		if(devWatchSinceMs_ == 0)
			devWatchSinceMs_ = now;
		const double elapsed = static_cast<double>(now - devWatchSinceMs_) / 1000.0;
		if(options_.devWatchSec > 0 && !devWatchDone_ && elapsed >= options_.devWatchSec)
		{
			devWatchDone_ = true;
			SetWatch(true);
		}
		if(options_.devRumbleSec > 0 && devRumbleStep_ == 0 && elapsed >= options_.devRumbleSec)
		{
			devRumbleStep_ = 1;
			LogInfo("dev", "Pretend vibration from the console");
			input_.Rumble(200, 80);
		}
		// (long enough for a picture of the interface to be taken meanwhile)
		else if(devRumbleStep_ == 1 && elapsed >= options_.devRumbleSec + 2.5)
		{
			devRumbleStep_ = 2;
			input_.Rumble(0, 0);
		}
	}

	// What the lookout saw stays on screen until the player takes the game back.
	if(!watchFired_.empty() && input_.LastGameInputMs() > watchFiredTick_ + 300)
	{
		watchFired_.clear();
		PushState({ "stream" });
	}

	if(!watch_.Armed())
		return;
	if(!streaming)
	{
		WatchStreamGone();
		return;
	}
	// A button, a stick, a key of the game: the player is back.
	if(input_.LastGameInputMs() > watchArmedTick_ + kWatchGraceMs)
	{
		StopWatching();
		LogInfo("watch", "Lookout over: the player is back");
		Toast("info", Tr("Vigie arrêtée : te revoilà.", "Lookout off: you are back."));
		PushState({ "stream" });
		return;
	}

	const StreamWatch::Reason reason = watch_.Tick(now, audio_.TakePeak());
	if(!watchPictureTold_ && watch_.PictureDecided())
	{
		watchPictureTold_ = true;
		if(watch_.Settings().pictureShare > 0 && !watch_.PictureWatched())
		{
			const bool others = watch_.Settings().rumble || watch_.Settings().sound;
			Toast("info", others ? Tr("Vigie : l'image bouge trop pour être surveillée ; les autres signaux le restent.",
									   "Lookout: the picture moves too much to be watched; the other signals still are.")
								 : Tr("Vigie : l'image bouge trop pour être surveillée, et aucun autre signal n'est choisi.",
										   "Lookout: the picture moves too much to be watched, and no other signal is chosen."));
			if(!others)
				StopWatching();
		}
		PushState({ "stream" });
	}
	switch(reason)
	{
		case StreamWatch::Reason::Rumble:
			WatchFired("rumble");
			break;
		case StreamWatch::Reason::Picture:
			WatchFired("picture");
			break;
		case StreamWatch::Reason::Sound:
			WatchFired("sound");
			break;
		default:
			break;
	}
}

void App::WatchHandOverFailed()
{
	if(!rearmWatch_)
		return;
	rearmWatch_ = false;
	WatchFired("lost");
}

void App::WatchStreamGone()
{
	if(!watch_.Armed())
		return;
	const StreamPhase phase = stream_ ? stream_->Phase() : StreamPhase::Idle;
	StopWatching();
	// Ended from here (the user disconnects, the PC goes to sleep, the application
	// closes): nothing to say.
	if(shuttingDown_ || phase == StreamPhase::Ending || (phase == StreamPhase::Idle && streamEndAsked_))
		PushState({ "stream" });
	// The console closed the session by itself (switched off, rest mode): whoever
	// waits for an alert must not wait for ever.
	else if(phase == StreamPhase::Idle)
		WatchFired("ended");
	// The connection dropped (being retried, or given up).
	else
		WatchFired("lost");
}

/// Something happened: say so, in the page and, when the user is elsewhere, through Windows.
void App::WatchFired(const std::string &reason)
{
	const int64_t waitedMs = EpochMs() - watchArmedEpochMs_;
	StopWatching();
	watchFired_ = reason;
	watchFiredAtMs_ = EpochMs();
	watchFiredTick_ = static_cast<int64_t>(GetTickCount64());
	const char *what = reason == "rumble" ? Tr("la manette vient de vibrer", "the controller just rumbled")
			: reason == "picture" ? Tr("l'écran vient de changer", "the screen just changed")
			: reason == "sound" ? Tr("le son vient de reprendre", "the sound just came back")
			: reason == "ended" ? Tr("la console a mis fin à la session", "the console ended the session")
			: Tr("la connexion à la console est perdue", "the connection to the console is lost");
	const std::string message = std::string(Tr("Vigie : ", "Lookout: ")) + what + ".";
	LogInfo("watch", "Lookout: {} after {:.1f} s", reason, static_cast<double>(waitedMs) / 1000.0);
	Toast(reason == "lost" || reason == "ended" ? "warning" : "success", message);
	PushState({ "stream" });

	// A run started by a script never calls the user (unless it is there to check just that).
	if(AutomatedRun() && !options_.devAlerts)
		return;
	const bool chime = settings_.GetBool("watch.chime");
	if(chime)
		MessageBeep(MB_ICONASTERISK);
	const bool away = !windowActive_ || window_.Minimized();
	if(!away)
	{
		LogInfo("watch", "Alert: the window is in front (sound {})", chime);
		return;
	}
	window_.FlashTaskbar(true);
	// (silent: the sound above is the alert, whatever Windows does with the notification)
	const bool notify = settings_.GetBool("watch.notify");
	const bool notified = notify && window_.Notify(L"Distalink", Widen(message), true);
	const bool raise = settings_.GetBool("watch.raise");
	if(raise)
		window_.RaiseWithoutFocus();
	LogInfo("watch", "Alert: the window is behind (sound {}, taskbar flashing, notification {}, raised {})", chime,
			!notify ? "not asked for" : notified ? "shown" : "refused by Windows", raise);
}

void App::CmdStreamWatch(int64_t id, const json &args)
{
	const bool enabled = args.contains("enabled") ? JsonValue<bool>(args, "enabled", false) : !watch_.Armed();
	const bool streaming = (stream_ && stream_->Streaming()) || DevStreamShown();
	if(enabled && !streaming)
	{
		ReplyError(id, "not_streaming", Tr("La vigie surveille un flux en cours.", "The lookout watches a running stream."));
		return;
	}
	SetWatch(enabled);
	Reply(id);
}

} // namespace psr
