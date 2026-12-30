#pragma once

#include "util/Json.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace psr {

/// A game of the user's account, as PlayStation Network or Xbox Live tells it.
struct PlayedGame
{
	std::string id;
	std::string name;
	/// The address of its official picture (https); empty: the service gave none.
	std::string image;
	/// ms since 1970; 0: not told.
	int64_t lastPlayedMs = 0;
	/// 0: not told (Xbox Live does not say).
	int64_t playedSec = 0;

	bool operator==(const PlayedGame &) const = default;
};

/// Where the lists of games come from. Test runs replace every address by one server on this
/// computer (tools/mock_games.py).
struct GameServers
{
	std::string account = "https://ca.account.sony.com/api/authz/v3/oauth";
	std::string playstation = "https://m.np.playstation.com";
	std::string xbox = "https://titlehub.xboxlive.com";
	bool test = false;

	static GameServers Test(const std::string &baseUri);
};

struct GamesSession
{
	std::string accessToken;
	std::string refreshToken;
	int64_t expiresAtMs = 0;
};

/// The games last played, as each service lists them. Blocking calls: worker threads. The
/// readings of the answers (Read...) are plain logic.
namespace Games {

/// Games kept of each account.
inline constexpr size_t kKept = 12;

// ---- PlayStation Network. Remote play's own session does not open the list of games: it takes
// one of Sony's mobile application, for the same account, signed in to on the same page.
std::wstring LoginUrl(const GameServers &servers);
/// True when url is where Sony goes back to after the sign-in; extracts its code.
bool ParseRedirect(const std::wstring &url, std::string &code);
bool ExchangeCode(const GameServers &servers, const std::string &code, GamesSession &out, std::string &error);
/// refused: Sony turned the session down for good, only signing in again helps.
bool Refresh(const GameServers &servers, const std::string &refreshToken, GamesSession &out, std::string &error, bool &refused);
bool FetchPlayStation(const GameServers &servers, const std::string &accessToken, std::vector<PlayedGame> &out, std::string &error);
bool ReadPlayStation(const std::string &body, std::vector<PlayedGame> &out);

// ---- Xbox Live, with the session that lists the consoles. webToken: "XBL3.0 x=...".
bool FetchXbox(const GameServers &servers, const std::string &webToken, const std::string &xuid, std::vector<PlayedGame> &out, std::string &error);
/// Only what was played on a console (the same history holds the games of the PC).
bool ReadXbox(const std::string &body, std::vector<PlayedGame> &out);

// ---- their pictures
/// The name of the file a picture is kept in: another address has another one.
std::string PictureName(const std::string &image);
/// Fetches the pictures that are not in the folder yet, small, and removes those of no game of
/// `kept`. Stops by itself after a while: what is missing is fetched the next time.
void FetchPictures(const GameServers &servers, const std::filesystem::path &folder, const std::vector<PlayedGame> &games, const std::vector<PlayedGame> &kept);

/// "PT228H56M33S" in seconds (0 when it does not read).
int64_t ReadDuration(const std::string &text);

} // namespace Games

/// What is kept of them on this PC: the lists as they were last told, shown at once at the next
/// start, and the session of PlayStation's list, encrypted for the current Windows user. Main
/// thread only.
class GameLibrary
{
public:
	struct Account
	{
		std::vector<PlayedGame> games;
		/// When the service last told them (ms since 1970); 0: never.
		int64_t toldAtMs = 0;
	};

	void Load(const std::filesystem::path &file);

	bool Linked() const { return !session_.refreshToken.empty(); }
	const GamesSession &Session() const { return session_; }
	void SetSession(const GamesSession &session);
	void DropSession();

	const Account &Of(bool xbox) const { return xbox ? xbox_ : playstation_; }
	/// Returns true when the list is not the one it was.
	bool Told(bool xbox, std::vector<PlayedGame> games, int64_t atMs);
	void Forget(bool xbox);

private:
	void Save();

	std::filesystem::path file_;
	GamesSession session_;
	Account playstation_;
	Account xbox_;
	/// The file is there and could not be read: it is not written over this run.
	bool readFailed_ = false;
};

} // namespace psr
