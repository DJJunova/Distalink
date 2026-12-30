#include "app/Games.h"

#include "util/Files.h"
#include "util/Https.h"
#include "util/Log.h"
#include "util/Picture.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <utility>

namespace psr {

namespace {

// Public client of Sony's own mobile application, as the open-source tools that read the list
// of games of an account use it (psn-api, PSNAWP).
constexpr char kClientId[] = "09515159-7237-4370-9b40-3806e67c0891";
constexpr char kClientSecret[] = "ucPjka5tntB2KqsP";
constexpr char kRedirectUrl[] = "com.scee.psxandroid.scecompcall://redirect";
constexpr char kScope[] = "psn:mobile.v2.core psn:clientapp";

/// The pictures are shown some 130 points wide: twice that for the displays that enlarge.
constexpr int kPictureSize = 256;
/// Past this, the pictures still missing wait for the next time.
constexpr int64_t kPicturesMs = 30 * 1000;

std::string BasicAuthorization()
{
	const std::string pair = std::string(kClientId) + ":" + kClientSecret;
	return "Basic " + Base64Encode(reinterpret_cast<const uint8_t *>(pair.data()), pair.size());
}

std::string Failure(const HttpsResponse &response)
{
	if(!response.error.empty())
		return response.error;
	const json body = json::parse(response.body, nullptr, false);
	std::string detail = JsonString(body, "error_description");
	if(detail.empty())
		detail = JsonString(JsonValue<json>(body, "error", json::object()), "message");
	return "HTTP " + std::to_string(response.status) + (detail.empty() ? "" : " (" + TruncateUtf8(detail, 160) + ")");
}

/// "https://image.api.playstation.com/..." -> "image.api.playstation.com"
std::string HostOf(const std::string &url)
{
	const size_t scheme = url.find("://");
	if(scheme == std::string::npos)
		return {};
	const size_t start = scheme + 3;
	return ToLower(url.substr(start, url.find_first_of(":/?#", start) - start));
}

/// The address of a picture, as it is asked for: never without encryption, and only from the
/// two makers' own servers.
std::string PictureUrl(std::string url)
{
	if(StartsWith(url, "http://"))
		url = "https://" + url.substr(7);
	if(!StartsWith(url, "https://"))
		return {};
	const std::string host = HostOf(url);
	for(const std::string_view maker : { "playstation.com", "playstation.net", "s-microsoft.com", "xboxlive.com", "microsoft.com" })
	{
		if(host == maker || host.ends_with("." + std::string(maker)))
			return url;
	}
	return {};
}

/// The trademark signs stay out of the names: they are read on a small label.
std::string Name(std::string text)
{
	for(const std::string_view sign : { "\xE2\x84\xA2", "\xC2\xAE", "\xC2\xA9" }) // (TM), (R), (C)
	{
		for(size_t at = text.find(sign); at != std::string::npos; at = text.find(sign, at))
			text.erase(at, sign.size());
	}
	for(size_t at = text.find("  "); at != std::string::npos; at = text.find("  ", at))
		text.erase(at, 1);
	return TruncateUtf8(Trim(text), 120);
}

/// The last played first, one entry for each name (a game has one for each console it was
/// played on, PS4 and PS5), as many as are kept.
void Tidy(std::vector<PlayedGame> &games)
{
	std::stable_sort(games.begin(), games.end(), [](const PlayedGame &a, const PlayedGame &b) { return a.lastPlayedMs > b.lastPlayedMs; });
	std::set<std::string> seen;
	std::erase_if(games, [&](const PlayedGame &game) { return !seen.insert(ToLower(game.name)).second; });
	if(games.size() > Games::kKept)
		games.resize(Games::kKept);
}

bool ReadSession(const HttpsResponse &response, GamesSession &out, std::string &error, const std::string &before = {})
{
	if(!response.Ok())
	{
		error = Failure(response);
		return false;
	}
	const json body = json::parse(response.body, nullptr, false);
	out.accessToken = JsonString(body, "access_token");
	out.refreshToken = JsonString(body, "refresh_token", before);
	const int64_t lasts = JsonValue<int64_t>(body, "expires_in", 0);
	out.expiresAtMs = EpochMs() + (lasts > 0 ? lasts : 3600) * 1000;
	if(out.accessToken.empty() || out.refreshToken.empty())
	{
		error = "unexpected answer from the sign-in server";
		return false;
	}
	return true;
}

HttpsResponse AskSession(const GameServers &servers, std::vector<std::pair<std::string, std::string>> fields)
{
	fields.emplace_back("token_format", "jwt");
	HttpsRequest request;
	request.method = "POST";
	request.url = servers.account + "/token";
	request.headers = { { "Content-Type", "application/x-www-form-urlencoded" }, { "Authorization", BasicAuthorization() } };
	request.body = FormEncode(fields);
	request.timeoutMs = 20000;
	request.allowLoopbackHttp = servers.test;
	return HttpsSend(request);
}

json ToJson(const std::vector<PlayedGame> &games)
{
	json list = json::array();
	for(const PlayedGame &game : games)
		list.push_back({ { "id", game.id }, { "name", game.name }, { "image", game.image }, { "lastPlayed", game.lastPlayedMs }, { "playedSec", game.playedSec } });
	return list;
}

GameLibrary::Account ReadAccount(const json &document, const char *key)
{
	GameLibrary::Account out;
	const json account = JsonValue<json>(document, key, json::object());
	out.toldAtMs = JsonValue<int64_t>(account, "at", 0);
	for(const json &game : JsonValue<json>(account, "games", json::array()))
	{
		PlayedGame read{ JsonString(game, "id"), JsonString(game, "name"), JsonString(game, "image"), JsonValue<int64_t>(game, "lastPlayed", 0),
			JsonValue<int64_t>(game, "playedSec", 0) };
		if(!read.name.empty() && out.games.size() < Games::kKept)
			out.games.push_back(std::move(read));
	}
	return out;
}

} // namespace

GameServers GameServers::Test(const std::string &baseUri)
{
	GameServers out;
	out.account = baseUri + "/oauth";
	out.playstation = baseUri;
	out.xbox = baseUri;
	out.test = true;
	return out;
}

namespace Games {

// ------------------------------------------------------------------ PlayStation Network

std::wstring LoginUrl(const GameServers &servers)
{
	std::string url = servers.account + "/authorize?access_type=offline&client_id=" + kClientId;
	url += "&redirect_uri=" + UrlEncode(kRedirectUrl);
	url += "&response_type=code&scope=" + UrlEncode(kScope);
	url += "&service_entity=urn%3Aservice-entity%3Apsn&ui=pr&service_logo=ps&PlatformPrivacyWs1=minimal&request_locale=";
	url += French() ? "fr_FR" : "en_US";
	return Widen(url);
}

bool ParseRedirect(const std::wstring &url, std::string &code)
{
	const std::string text = Narrow(url);
	if(!StartsWith(ToLower(text), kRedirectUrl))
		return false;
	code.clear();
	size_t at = text.find('?');
	while(at != std::string::npos && at + 1 < text.size() && text[at] != '#')
	{
		const size_t end = std::min(text.find_first_of("&#", at + 1), text.size());
		const std::string_view pair(text.data() + at + 1, end - at - 1);
		if(StartsWith(pair, "code="))
		{
			code = std::string(pair.substr(5));
			break;
		}
		at = end;
	}
	return true;
}

bool ExchangeCode(const GameServers &servers, const std::string &code, GamesSession &out, std::string &error)
{
	return ReadSession(AskSession(servers, { { "grant_type", "authorization_code" }, { "code", code }, { "redirect_uri", kRedirectUrl } }), out, error);
}

bool Refresh(const GameServers &servers, const std::string &refreshToken, GamesSession &out, std::string &error, bool &refused)
{
	const HttpsResponse response = AskSession(servers, { { "grant_type", "refresh_token" }, { "refresh_token", refreshToken }, { "scope", kScope } });
	const std::string code = JsonString(json::parse(response.body, nullptr, false), "error");
	refused = response.error.empty() && (response.status == 401 || code == "invalid_grant" || code == "invalid_token");
	return ReadSession(response, out, error, refreshToken);
}

bool FetchPlayStation(const GameServers &servers, const std::string &accessToken, std::vector<PlayedGame> &out, std::string &error)
{
	HttpsRequest request;
	// (some are left out below: more are asked for than are kept)
	request.url = servers.playstation + "/api/gamelist/v2/users/me/titles?categories=ps4_game,ps5_native_game&limit=30&offset=0";
	request.headers = { { "Authorization", "Bearer " + accessToken }, { "Accept", "application/json" },
		{ "Accept-Language", French() ? "fr-FR" : "en-US" } };
	request.timeoutMs = 20000;
	request.allowLoopbackHttp = servers.test;
	const HttpsResponse response = HttpsSend(request);
	if(!response.Ok())
	{
		error = Failure(response);
		return false;
	}
	if(!ReadPlayStation(response.body, out))
	{
		error = "unexpected answer from PlayStation Network";
		return false;
	}
	return true;
}

bool ReadPlayStation(const std::string &body, std::vector<PlayedGame> &out)
{
	out.clear();
	const json answer = json::parse(body, nullptr, false);
	if(!answer.is_object() || !answer.contains("titles") || !answer["titles"].is_array())
		return false;
	for(const json &title : answer["titles"])
	{
		PlayedGame game;
		game.id = JsonString(title, "titleId");
		game.name = Name(JsonString(title, "localizedName"));
		if(game.name.empty())
			game.name = Name(JsonString(title, "name"));
		// The square one, with the game's title on it: what the console's own home shows.
		game.image = PictureUrl(JsonString(title, "localizedImageUrl"));
		if(game.image.empty())
			game.image = PictureUrl(JsonString(title, "imageUrl"));
		game.lastPlayedMs = ParseIsoTime(JsonString(title, "lastPlayedDateTime"));
		game.playedSec = ReadDuration(JsonString(title, "playDuration"));
		if(!game.name.empty() && !game.id.empty())
			out.push_back(std::move(game));
	}
	Tidy(out);
	return true;
}

// ------------------------------------------------------------------ Xbox Live

bool FetchXbox(const GameServers &servers, const std::string &webToken, const std::string &xuid, std::vector<PlayedGame> &out, std::string &error)
{
	if(xuid.empty() || !std::all_of(xuid.begin(), xuid.end(), [](unsigned char c) { return isdigit(c) != 0; }))
	{
		error = "the account has no Xbox number";
		return false;
	}
	HttpsRequest request;
	request.url = servers.xbox + "/users/xuid(" + xuid + ")/titles/titlehistory/decoration/image?maxItems=40";
	request.headers = { { "Authorization", webToken }, { "x-xbl-contract-version", "2" }, { "Accept", "application/json" },
		{ "Accept-Language", French() ? "fr-FR" : "en-US" } };
	request.timeoutMs = 20000;
	request.allowLoopbackHttp = servers.test;
	const HttpsResponse response = HttpsSend(request);
	if(!response.Ok())
	{
		error = Failure(response);
		return false;
	}
	if(!ReadXbox(response.body, out))
	{
		error = "unexpected answer from Xbox Live";
		return false;
	}
	return true;
}

bool ReadXbox(const std::string &body, std::vector<PlayedGame> &out)
{
	out.clear();
	const json answer = json::parse(body, nullptr, false);
	if(!answer.is_object() || !answer.contains("titles") || !answer["titles"].is_array())
		return false;
	for(const json &title : answer["titles"])
	{
		if(JsonString(title, "type") != "Game")
			continue; // (applications are in the same history)
		const std::vector<std::string> devices = JsonValue<std::vector<std::string>>(title, "devices", {});
		if(std::none_of(devices.begin(), devices.end(), [](const std::string &device) { return StartsWith(device, "Xbox"); }))
			continue;
		const json history = JsonValue<json>(title, "titleHistory", json::object());
		if(!JsonValue<bool>(history, "visible", true))
			continue; // (the user hid it from their history)
		PlayedGame game;
		game.id = JsonString(title, "titleId");
		game.name = Name(JsonString(title, "name"));
		for(const json &image : JsonValue<json>(title, "images", json::array()))
		{
			if(JsonString(image, "type") == "BoxArt")
				game.image = PictureUrl(JsonString(image, "url"));
		}
		if(game.image.empty())
			game.image = PictureUrl(JsonString(title, "displayImage"));
		game.lastPlayedMs = ParseIsoTime(JsonString(history, "lastTimePlayed"));
		if(!game.name.empty() && !game.id.empty())
			out.push_back(std::move(game));
	}
	Tidy(out);
	return true;
}

// ------------------------------------------------------------------ pictures

std::string PictureName(const std::string &image)
{
	uint64_t hash = 14695981039346656037ull;
	for(const char c : image)
		hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
	char name[32];
	sprintf_s(name, "%016llx.jpg", static_cast<unsigned long long>(hash));
	return name;
}

void FetchPictures(const GameServers &servers, const std::filesystem::path &folder, const std::vector<PlayedGame> &games, const std::vector<PlayedGame> &kept)
{
	std::error_code ec;
	std::filesystem::create_directories(folder, ec);
	const int64_t until = SteadyMs() + kPicturesMs;
	for(const PlayedGame &game : games)
	{
		if(game.image.empty())
			continue;
		const std::filesystem::path file = folder / PictureName(game.image);
		if(std::filesystem::exists(file, ec))
			continue;
		if(SteadyMs() > until)
			break;
		HttpsRequest request;
		request.url = game.image;
		if(servers.test) // (the same path, from the test server)
			request.url = servers.playstation + "/picture/" + HostOf(game.image) + game.image.substr(game.image.find('/', 8));
		// Both makers' servers send it at the width asked for: a hundredth of the full one.
		if(request.url.find('?') == std::string::npos)
			request.url += "?w=440";
		request.timeoutMs = 10000;
		request.allowLoopbackHttp = servers.test;
		const HttpsResponse response = HttpsSend(request);
		const auto picture = response.Ok() ? LoadPicture(std::vector<uint8_t>(response.body.begin(), response.body.end()), kPictureSize, kPictureSize) : nullptr;
		if(!picture || !SavePicture(file, *picture, 88))
			LogWarn("games", "The picture of a game could not be fetched: {}", response.Ok() ? "it cannot be read" : Failure(response));
	}

	std::set<std::string> names;
	for(const PlayedGame &game : kept)
		names.insert(PictureName(game.image));
	std::vector<std::filesystem::path> old;
	for(std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
	{
		if(!names.contains(Narrow(it->path().filename().wstring())))
			old.push_back(it->path());
	}
	for(const auto &file : old)
		std::filesystem::remove(file, ec);
}

int64_t ReadDuration(const std::string &text)
{
	if(!StartsWith(text, "P"))
		return 0;
	int64_t total = 0;
	int64_t number = -1;
	bool time = false;
	bool fraction = false;
	for(const char c : text.substr(1))
	{
		if(isdigit(static_cast<unsigned char>(c)))
		{
			if(!fraction && number < 1'000'000'000)
				number = std::max<int64_t>(number, 0) * 10 + (c - '0');
			continue;
		}
		if(c == '.' || c == ',')
		{
			fraction = true; // (of a second: not kept)
			continue;
		}
		if(c == 'T')
			time = true;
		else if(number < 0)
			return 0;
		else if(c == 'D' && !time)
			total += number * 86400;
		else if(c == 'H' && time)
			total += number * 3600;
		else if(c == 'M' && time)
			total += number * 60;
		else if(c == 'S' && time)
			total += number;
		else
			return 0; // (years and months: no service counts a game in them)
		number = -1;
		fraction = false;
	}
	return number < 0 ? total : 0;
}

} // namespace Games

// ------------------------------------------------------------------ what is kept

void GameLibrary::Load(const std::filesystem::path &file)
{
	file_ = file;
	std::string text;
	switch(ReadFileTextChecked(file_, text))
	{
		case FileRead::Missing:
			return;
		case FileRead::Failed:
			LogError("games", "games.json exists but cannot be read; nothing is written over it this time");
			readFailed_ = true;
			return;
		case FileRead::Ok:
			break;
	}
	const json document = json::parse(text, nullptr, false);
	if(!document.is_object())
		return;
	playstation_ = ReadAccount(document, "playstation");
	xbox_ = ReadAccount(document, "xbox");
	if(const std::string sealed = JsonString(document, "session"); !sealed.empty())
	{
		std::vector<uint8_t> raw;
		if(UnprotectFromBase64(sealed, raw))
			session_.refreshToken.assign(raw.begin(), raw.end());
		else
			LogWarn("games", "The saved session of the list of games cannot be read on this Windows account; link it again");
	}
}

void GameLibrary::Save()
{
	if(file_.empty() || readFailed_)
		return;
	json document = { { "version", 1 },
		{ "playstation", { { "at", playstation_.toldAtMs }, { "games", ToJson(playstation_.games) } } },
		{ "xbox", { { "at", xbox_.toldAtMs }, { "games", ToJson(xbox_.games) } } } };
	if(Linked())
	{
		const std::string sealed = ProtectToBase64(reinterpret_cast<const uint8_t *>(session_.refreshToken.data()), session_.refreshToken.size());
		// Windows could not protect it just now: the file on disk is left as it is rather than
		// written without the session.
		if(sealed.empty())
		{
			LogWarn("games", "The session of the list of games could not be protected; it is not saved this time");
			return;
		}
		document["session"] = sealed;
	}
	if(!WriteFileAtomic(file_, document.dump(2, ' ', false, json::error_handler_t::replace)))
		LogError("games", "Cannot save the list of games");
}

void GameLibrary::SetSession(const GamesSession &session)
{
	const bool other = session.refreshToken != session_.refreshToken;
	session_ = session;
	if(other)
		Save();
}

void GameLibrary::DropSession()
{
	if(!Linked())
		return;
	session_ = {};
	Save();
}

bool GameLibrary::Told(bool xbox, std::vector<PlayedGame> games, int64_t atMs)
{
	Account &account = xbox ? xbox_ : playstation_;
	const bool other = account.games != games || account.toldAtMs == 0;
	account.games = std::move(games);
	account.toldAtMs = atMs;
	if(other)
		Save();
	return other;
}

void GameLibrary::Forget(bool xbox)
{
	Account &account = xbox ? xbox_ : playstation_;
	if(account.games.empty() && account.toldAtMs == 0)
		return;
	account = {};
	Save();
}

} // namespace psr
