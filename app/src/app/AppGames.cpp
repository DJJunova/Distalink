// The games last played, shown on the home ("home.games"): asked of PlayStation Network and of
// Xbox Live when Distalink starts, when a session ends and when the user comes back to it, never
// during a stream, and kept in between.
#include "app/App.h"

#include "app/MainThread.h"
#include "util/Log.h"
#include "util/Paths.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <thread>

namespace psr {

namespace {

/// After the start, once the interface is there and the network has been looked at.
constexpr int64_t kAfterStartMs = 2500;
/// After a session: the time for the services to learn what was played.
constexpr int64_t kAfterStreamMs = 12 * 1000;
/// When the user comes back to the window: not more often than this.
constexpr int64_t kStaleMs = 10 * 60 * 1000;
/// The sign-in that goes on by itself, without a window, is given this long.
constexpr unsigned kQuietLinkMs = 9000;

} // namespace

void App::InitGames()
{
	if(!options_.devGames.empty())
	{
		gameServers_ = GameServers::Test(options_.devGames);
		LogInfo("dev", "Pretend lists of games on {}", options_.devGames);
	}
	games_.Load(Paths::ConfigDir() / L"games.json");
	// (an automated check never asks anything of the user's accounts)
	if(!AutomatedRun() || gameServers_.test)
		gamesDueMs_ = SteadyMs() + kAfterStartMs;
}

bool App::GamesWanted() const
{
	return settings_.GetBool("home.games");
}

std::filesystem::path App::GamePictures() const
{
	return scenes_.Folder() / "games";
}

json App::GamesJson() const
{
	// (while the screen is being shown to others, nothing of what was played)
	const bool shown = GamesWanted() && !settings_.GetBool("system.streamerMode");
	const auto account = [&](bool xbox, bool linked) {
		json list = json::array();
		std::error_code ec;
		for(const PlayedGame &game : games_.Of(xbox).games)
		{
			if(!shown || !linked)
				break;
			const std::string picture = Games::PictureName(game.image);
			const bool there = !game.image.empty() && std::filesystem::exists(GamePictures() / picture, ec);
			list.push_back({ { "id", game.id },
				{ "name", game.name },
				{ "lastPlayed", game.lastPlayedMs },
				{ "playedSec", game.playedSec },
				{ "picture", there ? SceneUrl("games/" + picture) : std::string() } });
		}
		return json{ { "linked", linked }, { "told", games_.Of(xbox).toldAtMs != 0 }, { "list", std::move(list) } };
	};
	return { { "shown", shown }, { "playstation", account(false, games_.Linked()) }, { "xbox", account(true, xbox_.SignedIn()) } };
}

void App::OnGamesTick(int64_t now)
{
	if(gamesDueMs_ == 0 || now < gamesDueMs_ || !uiReady_ || (stream_ && stream_->Active()) || devPlayback_)
		return;
	gamesDueMs_ = 0;
	RefreshGames();
}

/// The window is in front again: what was played meanwhile, on the console itself.
void App::GamesMayHaveChanged()
{
	if(gamesDueMs_ == 0 && gamesAskedMs_ != 0 && SteadyMs() - gamesAskedMs_ > kStaleMs)
		gamesDueMs_ = SteadyMs();
}

void App::GamesAfterStream()
{
	if(gamesAskedMs_ != 0)
		gamesDueMs_ = SteadyMs() + kAfterStreamMs;
}

void App::RefreshGames()
{
	if(!GamesWanted())
		return;
	gamesAskedMs_ = SteadyMs();
	RefreshPlayStationGames();
	RefreshXboxGames();
}

void App::RefreshPlayStationGames()
{
	if(!games_.Linked() || gamesAsking_)
		return;
	gamesAsking_ = true;
	const GamesSession session = games_.Session();
	std::thread([this, session, servers = gameServers_, folder = GamePictures(), others = games_.Of(true).games] {
		SetThreadDescription(GetCurrentThread(), L"Distalink games (PlayStation)");
		GamesSession current = session;
		std::vector<PlayedGame> list;
		std::string error;
		bool refused = false;
		bool ok = true;
		if(current.accessToken.empty() || EpochMs() + 60 * 1000 > current.expiresAtMs)
			ok = Games::Refresh(servers, session.refreshToken, current, error, refused);
		const bool renewed = ok;
		if(ok)
			ok = Games::FetchPlayStation(servers, current.accessToken, list, error);
		if(ok)
		{
			std::vector<PlayedGame> kept = list;
			kept.insert(kept.end(), others.begin(), others.end());
			Games::FetchPictures(servers, folder, list, kept);
		}
		MainThread::Post([this, session, current, renewed, ok, refused, error, list = std::move(list)] {
			gamesAsking_ = false;
			if(shuttingDown_)
				return;
			// (signed out, or linked again, meanwhile: these belong to nobody here)
			if(games_.Session().refreshToken != session.refreshToken)
			{
				if(games_.Linked())
					gamesDueMs_ = SteadyMs();
				return;
			}
			if(renewed)
				games_.SetSession(current);
			if(!ok)
			{
				LogWarn("games", "The games of the PlayStation account could not be listed: {}", error);
				if(refused)
				{
					games_.DropSession();
					PushState({ "games" });
				}
				return;
			}
			if(!GamesWanted())
				return; // (turned off meanwhile)
			LogInfo("games", "{} games listed by PlayStation Network", list.size());
			games_.Told(false, list, EpochMs());
			PushState({ "games" });
		});
	}).detach();
}

void App::RefreshXboxGames()
{
	if(!xbox_.SignedIn() || gamesAskingXbox_)
		return;
	gamesAskingXbox_ = true;
	WithXboxAuthorization([this](const XboxAuthorization *authorization, const std::string &) {
		if(!authorization)
		{
			gamesAskingXbox_ = false; // (the reason is told where the account is)
			return;
		}
		std::thread([this, webToken = gameServers_.test ? std::string("XBL3.0 x=test;test") : authorization->webToken, xuid = authorization->xuid, servers = gameServers_, folder = GamePictures(),
							others = games_.Of(false).games] {
			SetThreadDescription(GetCurrentThread(), L"Distalink games (Xbox)");
			std::vector<PlayedGame> list;
			std::string error;
			const bool ok = Games::FetchXbox(servers, webToken, xuid, list, error);
			if(ok)
			{
				std::vector<PlayedGame> kept = list;
				kept.insert(kept.end(), others.begin(), others.end());
				Games::FetchPictures(servers, folder, list, kept);
			}
			MainThread::Post([this, ok, error, xuid, list = std::move(list)] {
				gamesAskingXbox_ = false;
				if(shuttingDown_)
					return;
				if(!ok)
				{
					LogWarn("games", "The games of the Xbox account could not be listed: {}", error);
					return;
				}
				const XboxAuthorization *current = xbox_.Current(EpochMs());
				if(!xbox_.SignedIn() || (current && current->xuid != xuid))
					return;
				if(!GamesWanted())
					return;
				LogInfo("games", "{} games listed by Xbox Live", list.size());
				games_.Told(true, list, EpochMs());
				PushState({ "games" });
			});
		}).detach();
	});
}

/// Sony's list of games takes a sign-in of its own (Games.h), on Sony's page. quiet: right
/// after the other one, that page has nothing left to ask and answers at once; nothing is
/// shown, and when it does ask for something it is left for the button of the home.
void App::LinkGames(bool quiet, std::function<void(bool linked, bool cancelled)> done)
{
	if(gamesLogin_.IsOpen())
		gamesLogin_.Close();
	PsnLoginWindow::Page page;
	page.url = Games::LoginUrl(gameServers_);
	page.parse = Games::ParseRedirect;
	page.quietMs = quiet ? kQuietLinkMs : 0;
	page.behind = AutomatedRun();
	const uint64_t epoch = ++gamesLinkEpoch_;
	const bool opened = gamesLogin_.Open(instance_, window_.Handle(), web_.Environment(), page, [this, quiet, epoch, done](bool completed, const std::string &code) {
		if(!completed || code.empty())
		{
			if(quiet)
				LogInfo("games", "The list of games was not linked along with the account");
			if(done)
				done(false, !completed && !gamesLogin_.Failed());
			return;
		}
		std::thread([this, code, epoch, done, servers = gameServers_] {
			SetThreadDescription(GetCurrentThread(), L"Distalink games (link)");
			GamesSession session;
			std::string error;
			const bool ok = Games::ExchangeCode(servers, code, session, error);
			MainThread::Post([this, ok, epoch, session, error, done] {
				const bool current = !shuttingDown_ && epoch == gamesLinkEpoch_;
				if(ok && current)
				{
					LogInfo("games", "The list of games of the PlayStation account is linked");
					games_.SetSession(session);
					PushState({ "games" });
					RefreshGames();
				}
				else if(!ok)
					LogError("games", "The list of games could not be linked: {}", error);
				if(done)
					done(ok && current, false);
			});
		}).detach();
	});
	if(!opened && done)
		done(false, false);
}

void App::UnlinkGames()
{
	++gamesLinkEpoch_;
	gamesLogin_.Close();
	games_.DropSession();
	games_.Forget(false);
	SweepGamePictures();
}

/// Removes the pictures of the games that are no longer kept.
void App::SweepGamePictures()
{
	std::vector<PlayedGame> kept = games_.Of(false).games;
	kept.insert(kept.end(), games_.Of(true).games.begin(), games_.Of(true).games.end());
	std::thread([folder = GamePictures(), kept = std::move(kept)] { Games::FetchPictures({}, folder, {}, kept); }).detach();
}

void App::OnGamesSetting()
{
	if(GamesWanted())
		RefreshGames();
	else
	{
		// (whoever does not want them shown does not want them kept either; the account stays linked)
		games_.Forget(false);
		games_.Forget(true);
		SweepGamePictures();
	}
	PushState({ "games" });
}

void App::CmdGamesLink(int64_t id, const json &args)
{
	if(!web_.Environment())
	{
		ReplyError(id, "failed", Tr("L'interface n'est pas prête.", "The interface is not ready."));
		return;
	}
	// (without a window: only so that a test run can check how that goes)
	LinkGames(gameServers_.test && JsonValue<bool>(args, "quiet", false), [this, id](bool linked, bool cancelled) {
		if(shuttingDown_)
			return;
		if(!linked && !cancelled)
			Toast("error", Tr("Sony n'a pas donné accès à la liste de tes jeux. Réessaie dans un moment.",
								   "Sony did not give access to the list of your games. Try again in a moment."));
		Reply(id, { { "linked", linked }, { "cancelled", cancelled } });
	});
}

} // namespace psr
