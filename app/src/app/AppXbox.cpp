// Xbox remote play in the application: the Microsoft account (sign-in with a
// code typed on Microsoft's page), the account's consoles in the console list,
// waking them, and starting a session through XboxSession.
#include "app/App.h"

#include "app/MainThread.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"
#include "util/Text.h"
#include "xbox/XboxApi.h"

#include <thread>

namespace psr {

namespace {

// The consoles' states are asked of Xbox Live this often while the application runs.
constexpr int64_t kXboxListEveryMs = 2 * 60 * 1000;

} // namespace

void App::InitXbox()
{
	xbox_.Load(Paths::ConfigDir() / L"xbox.json");
	if(!options_.devXbox.empty())
	{
		xbox_.UseTestServer(options_.devXbox);
		LogInfo("dev", "Pretend Xbox account on {}", options_.devXbox);
	}
	// (a moment after start-up, when the interface is there)
	xboxListDueMs_ = xbox_.SignedIn() ? SteadyMs() + 3000 : 0;
}

json App::XboxJson() const
{
	json out = xbox_.ToJson();
	json login = { { "phase", xboxLogin_.phase } };
	if(!xboxLogin_.userCode.empty())
	{
		login["userCode"] = xboxLogin_.userCode;
		login["verificationUri"] = xboxLogin_.verificationUri;
		login["expiresAt"] = xboxLogin_.expiresAtMs;
	}
	if(!xboxLogin_.error.empty())
		login["error"] = xboxLogin_.error;
	out["login"] = login;
	out["error"] = xboxError_;
	return out;
}

void App::WithXboxAuthorization(std::function<void(const XboxAuthorization *, const std::string &)> done)
{
	if(const XboxAuthorization *current = xbox_.Current(EpochMs()))
	{
		done(current, {});
		return;
	}
	if(!xbox_.SignedIn())
	{
		done(nullptr, Tr("Connecte-toi d'abord à ton compte Microsoft.", "Sign in to your Microsoft account first."));
		return;
	}
	xboxWaiters_.push_back(std::move(done));
	if(xboxAuthorizing_)
		return;
	xboxAuthorizing_ = true;
	const std::string refreshToken = xbox_.RefreshToken();
	std::thread([this, refreshToken] {
		SetThreadDescription(GetCurrentThread(), L"Distalink Xbox sign-in");
		XboxAuthorization authorization;
		std::string error;
		const bool ok = XboxAccount::Authorize(refreshToken, {}, authorization, error);
		MainThread::Post([this, ok, authorization, error, refreshToken] {
			xboxAuthorizing_ = false;
			// Signed out (or another account) meanwhile: these belong to nobody here.
			const bool same = xbox_.SignedIn() && xbox_.RefreshToken() == refreshToken;
			if(ok && same)
			{
				xbox_.Apply(authorization);
				xboxError_.clear();
			}
			else if(!ok)
			{
				LogWarn("xbox", "Xbox Live refused the account: {}", error);
				xboxError_ = error;
			}
			PushState({ "xbox" });
			auto waiters = std::move(xboxWaiters_);
			xboxWaiters_.clear();
			const XboxAuthorization *current = ok && same ? xbox_.Current(EpochMs()) : nullptr;
			// (no authorization yet no reason from the servers: the account changed
			// meanwhile, or what came back is already about to expire; the waiters
			// show the reason, which must not be empty)
			std::string failure = ok ? std::string() : error;
			if(!current && failure.empty())
				failure = Tr("La connexion au compte Microsoft n'a pas abouti : réessaie.", "The Microsoft sign-in did not go through: try again.");
			for(auto &waiter : waiters)
				waiter(current, failure);
		});
	}).detach();
}

void App::RefreshXboxConsoles()
{
	if(!xbox_.SignedIn() || xboxListing_)
		return;
	xboxListing_ = true;
	xboxListDueMs_ = SteadyMs() + kXboxListEveryMs;
	WithXboxAuthorization([this](const XboxAuthorization *authorization, const std::string &) {
		if(!authorization)
		{
			xboxListing_ = false;
			return;
		}
		const XboxAuthorization copy = *authorization;
		std::thread([this, copy] {
			SetThreadDescription(GetCurrentThread(), L"Distalink Xbox consoles");
			std::vector<XboxConsoleInfo> list;
			std::string error;
			const bool ok = XboxApi::ListConsoles(copy, list, error);
			MainThread::Post([this, ok, list = std::move(list), error] {
				xboxListing_ = false;
				if(!ok)
				{
					LogWarn("xbox", "The Xbox consoles could not be listed: {}", error);
					return;
				}
				if(!xbox_.SignedIn())
					return;
				if(consoles_.ApplyXboxConsoles(list))
				{
					consoles_.Flush();
					ConsolesChanged();
				}
			});
		}).detach();
	});
}

void App::OnXboxTick(int64_t now)
{
	// Test runs: a stream to the pretend console as soon as it is listed, then one button.
	if(!options_.devXbox.empty() && options_.devConnect && !devConnectDone_)
	{
		for(const auto &console : consoles_.All())
		{
			if(!console.xbox)
				continue;
			devConnectDone_ = true;
			std::string code, message;
			if(!StartStream(console.id, "", "lan", code, message))
				LogError("dev", "Cannot start the test stream: {} ({})", message, code);
			break;
		}
	}
	if(!options_.devPress.empty() && !devPressDone_ && stream_ && stream_->Streaming())
	{
		if(devStreamingSinceMs_ == 0)
			devStreamingSinceMs_ = now;
		else if(now - devStreamingSinceMs_ > 1500)
		{
			devPressDone_ = true;
			const uint32_t button = options_.devPress == "ps" ? PSR_BUTTON_PS : options_.devPress == "options" ? PSR_BUTTON_OPTIONS : PSR_BUTTON_CROSS;
			input_.TapButton(button, 300);
			LogInfo("dev", "Pressed {}", options_.devPress);
		}
	}
	if(xboxListDueMs_ != 0 && now >= xboxListDueMs_ && xbox_.SignedIn())
		RefreshXboxConsoles();
}

// ------------------------------------------------------------------ sign-in

void App::CmdXboxLogin(int64_t id, const json &)
{
	if(xboxLogin_.phase == "starting" || xboxLogin_.phase == "code" || xboxLogin_.phase == "signingIn")
	{
		Reply(id);
		return;
	}
	std::shared_ptr<std::atomic<uint64_t>> epochs = xboxLoginEpoch_;
	const uint64_t epoch = ++*epochs;
	xboxLogin_ = {};
	xboxLogin_.phase = "starting";
	PushState({ "xbox" });
	Reply(id);
	std::thread([this, epoch, epochs] {
		SetThreadDescription(GetCurrentThread(), L"Distalink Microsoft sign-in");
		auto post = [this, epoch, epochs](std::function<void()> task) {
			MainThread::Post([epoch, epochs, task = std::move(task)] {
				if(epoch == epochs->load())
					task();
			});
		};
		XboxDeviceCode code;
		std::string error;
		if(!XboxAccount::RequestDeviceCode(code, error))
		{
			post([this, error] {
				xboxLogin_ = {};
				xboxLogin_.phase = "error";
				xboxLogin_.error = error;
				PushState({ "xbox" });
			});
			return;
		}
		post([this, code] {
			xboxLogin_.phase = "code";
			xboxLogin_.userCode = code.userCode;
			xboxLogin_.verificationUri = code.verificationUri;
			xboxLogin_.expiresAtMs = code.expiresAtMs;
			PushState({ "xbox" });
		});
		int interval = code.intervalSec;
		while(EpochMs() < code.expiresAtMs)
		{
			for(int waited = 0; waited < interval * 1000; waited += 250)
			{
				Sleep(250);
				if(epochs->load() != epoch)
					return;
			}
			std::string refreshToken, accessToken, pollError;
			switch(XboxAccount::PollDeviceCode(code.deviceCode, refreshToken, accessToken, pollError))
			{
				case XboxAccount::Poll::Pending:
					continue;
				case XboxAccount::Poll::SlowDown:
					interval += 5;
					continue;
				case XboxAccount::Poll::Done:
				{
					post([this] {
						xboxLogin_.phase = "signingIn";
						PushState({ "xbox" });
					});
					XboxAuthorization authorization;
					std::string authError;
					const bool ok = XboxAccount::Authorize(refreshToken, accessToken, authorization, authError);
					post([this, ok, authorization, authError, refreshToken] {
						xboxLogin_ = {};
						if(!ok)
						{
							xboxLogin_.phase = "error";
							xboxLogin_.error = authError;
							PushState({ "xbox" });
							return;
						}
						xbox_.Apply(authorization);
						xboxError_.clear();
						xboxLogin_.phase = "done";
						LogInfo("xbox", "Signed in to the Microsoft account");
						Toast("success", std::string(Tr("Compte Xbox connecté : ", "Xbox account signed in: ")) + xbox_.Gamertag());
						PushState({ "xbox", "games" });
						RefreshXboxConsoles();
						if(GamesWanted())
							RefreshXboxGames();
					});
					return;
				}
				case XboxAccount::Poll::Expired:
					post([this] {
						xboxLogin_ = {};
						xboxLogin_.phase = "error";
						xboxLogin_.error = Tr("Le code a expiré : recommence.", "The code has expired: start again.");
						PushState({ "xbox" });
					});
					return;
				case XboxAccount::Poll::Declined:
					post([this] {
						xboxLogin_ = {};
						PushState({ "xbox" });
					});
					return;
				case XboxAccount::Poll::Failed:
					post([this, pollError] {
						xboxLogin_ = {};
						xboxLogin_.phase = "error";
						xboxLogin_.error = pollError;
						PushState({ "xbox" });
					});
					return;
			}
		}
		post([this] {
			xboxLogin_ = {};
			xboxLogin_.phase = "error";
			xboxLogin_.error = Tr("Le code a expiré : recommence.", "The code has expired: start again.");
			PushState({ "xbox" });
		});
	}).detach();
}

void App::CmdXboxLoginCancel(int64_t id, const json &)
{
	++*xboxLoginEpoch_;
	xboxLogin_ = {};
	Reply(id);
	PushState({ "xbox" });
}

void App::CmdXboxLogout(int64_t id, const json &)
{
	if(stream_ && stream_->Active() && stream_->Request().isXbox)
	{
		ReplyError(id, "busy", Tr("Quitte d'abord le flux de la Xbox.", "Leave the Xbox stream first."));
		return;
	}
	++*xboxLoginEpoch_;
	xboxLogin_ = {};
	xbox_.SignOut();
	xboxError_.clear();
	games_.Forget(true);
	SweepGamePictures();
	LogInfo("xbox", "Signed out of the Microsoft account");
	if(consoles_.RemoveXboxConsoles())
	{
		consoles_.Flush();
		ConsolesChanged();
	}
	Reply(id);
	PushState({ "xbox", "games" });
}

// ------------------------------------------------------------------ consoles

void App::WakeXbox(const ConsoleEntry &console)
{
	const std::string serverId = console.xboxServerId;
	WithXboxAuthorization([this, serverId](const XboxAuthorization *authorization, const std::string &error) {
		if(!authorization)
		{
			Toast("error", error);
			return;
		}
		const std::string token = authorization->webToken;
		std::thread([this, token, serverId] {
			std::string failure;
			const bool ok = XboxApi::Command(token, serverId, "Power", "WakeUp", failure);
			MainThread::Post([this, ok, failure] {
				if(ok)
				{
					Toast("info", Tr("Signal de réveil envoyé. La console met quelques secondes à démarrer.",
										  "Wake-up signal sent. The console takes a few seconds to start."));
					xboxListDueMs_ = SteadyMs() + 8000;
				}
				else
					Toast("error", std::string(Tr("La console n'a pas pu être réveillée : ", "The console could not be woken: ")) + failure);
			});
		}).detach();
	});
}

bool App::StartXboxStream(const ConsoleEntry &console, const StreamProfile &profile, std::string &errorCode, std::string &errorMessage)
{
	if(!xbox_.SignedIn())
	{
		errorCode = "xbox_signed_out";
		errorMessage = Tr("Connecte-toi à ton compte Microsoft pour jouer sur ta Xbox.", "Sign in to your Microsoft account to play on your Xbox.");
		return false;
	}
	if(console.xboxStreamingOff)
	{
		errorCode = "xbox_streaming_off";
		errorMessage = Tr("La lecture à distance est désactivée sur cette Xbox : sur la console, Paramètres > Appareils et connexions > "
						  "Fonctionnalités à distance, coche « Activer les fonctionnalités à distance ».",
				"Remote play is off on this Xbox: on the console, Settings > Devices & connections > Remote features, check "
				"\"Enable remote features\".");
		return false;
	}
	if(AnotherSession(xboxSession_.get()))
	{
		errorCode = "busy";
		errorMessage = Tr("Quitte d'abord le flux en cours.", "Leave the current stream first.");
		return false;
	}

	auto value = [&](const char *key) { return settings_.ProfileValue(profile, key); };
	StreamRequest request;
	request.console = console;
	request.profileId = profile.id;
	request.profileName = settings_.ProfileName(profile, Language());
	request.isXbox = true;
	// An Xbox sends 720p or 1080p, at 60 frames per second, in H.264.
	const int resolution = value("video.resolution").get<int>();
	const bool hd = resolution > 720;
	request.width = hd ? 1920 : 1280;
	request.height = hd ? 1080 : 720;
	request.fps = 60;
	request.codec = PSR_CODEC_H264;
	request.bitrateKbps = std::max(0, value("video.bitrate").get<int>());
	request.hardwareDecode = settings_.GetString("decoder.mode") != "software";
	const std::string media = settings_.GetString("session.media");
	request.disableAudio = media == "noAudio" || media == "none";
	request.wakeOnConnect = settings_.GetBool("session.wakeOnConnect") || startWake_;
	request.wakeTimeoutSec = settings_.GetInt("net.wakeTimeoutSec");
	request.xbox.serverId = console.xboxServerId;
	request.xbox.osName = hd ? "windows" : "android";
	request.xbox.wake = console.status != ConsoleStatus::Ready && request.wakeOnConnect;
	request.xbox.locale = Language() == "fr" ? "fr-FR" : "en-US";
	request.xbox.keyboard = settings_.GetBool("input.consoleKeyboard");

	resumeConsoleId_.clear();
	resumeAtMs_ = 0;
	const uint64_t launch = ++launchEpoch_;
	stream_ = xboxSession_.get();
	WithXboxAuthorization([this, launch, request](const XboxAuthorization *authorization, const std::string &error) mutable {
		if(launch != launchEpoch_)
			return;
		if(!authorization)
		{
			Toast("error", error);
			return;
		}
		request.xbox.baseUris = authorization->baseUris;
		request.xbox.gsToken = authorization->gsToken;
		request.xbox.webToken = authorization->webToken;
		request.xbox.refreshToken = xbox_.RefreshToken();
		LaunchStream(std::move(request));
	});
	return true;
}

void App::CmdXboxRefresh(int64_t id, const json &)
{
	RefreshXboxConsoles();
	Reply(id);
}

} // namespace psr
