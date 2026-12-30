// Checks how the lists of the games last played are read and kept (app/Games), on answers of
// the shape PlayStation Network and Xbox Live give. Nothing is asked of either.
// Built on demand: cmake --build <build folder> --target psr_games_check
#include "app/Games.h"
#include "util/Text.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

using namespace psr;

namespace {

void Check(bool condition, const std::string &message)
{
	if(!condition)
		throw std::runtime_error(message);
}

void CheckDates()
{
	Check(ParseIsoTime("1970-01-02T00:00:01Z") == 86401000, "a date read wrong");
	Check(ParseIsoTime("2024-08-03T19:28:27.12Z") == 1722713307000, "a date with a fraction read wrong");
	Check(ParseIsoTime("") == 0 && ParseIsoTime("yesterday") == 0, "a date read out of nothing");
	Check(Games::ReadDuration("PT228H56M33S") == 228 * 3600 + 56 * 60 + 33, "hours, minutes and seconds");
	Check(Games::ReadDuration("PT45M") == 2700 && Games::ReadDuration("PT8S") == 8 && Games::ReadDuration("P1DT2H") == 93600, "parts of a duration");
	Check(Games::ReadDuration("PT1M30.75S") == 90, "a fraction of a second");
	for(const char *wrong : { "", "PT", "P", "12", "PTH", "PT5", "PT5X", "P3M", "PT99999999999999999999H5" })
		Check(Games::ReadDuration(wrong) == 0, std::string("a duration read out of ") + wrong);
}

void CheckPlayStation()
{
	std::vector<PlayedGame> games;
	Check(Games::ReadPlayStation(R"({"titles":[
		{"titleId":"CUSA01433_00","name":"Old Game","localizedName":"Vieux jeu","imageUrl":"http://gs2-sec.ww.prod.dl.playstation.net/a/icon0.png",
		 "localizedImageUrl":null,"category":"ps4_game","lastPlayedDateTime":"2024-01-02T10:00:00Z","playDuration":"PT2H"},
		{"titleId":"PPSA20599_00","name":"New\u2122 Game\u00ae  II","localizedName":"","imageUrl":"https://image.api.playstation.com/vulcan/b.png",
		 "localizedImageUrl":"https://image.api.playstation.com/vulcan/c.png","category":"ps5_native_game","lastPlayedDateTime":"2024-08-03T19:28:27.12Z","playDuration":"PT1M"},
		{"titleId":"CUSA20599_00","name":"NEW GAME II","imageUrl":"https://image.api.playstation.com/vulcan/d.png","lastPlayedDateTime":"2023-08-03T19:28:27Z"},
		{"titleId":"PPSA00001_00","name":"Elsewhere","imageUrl":"https://playstation.com.example.org/x.png","lastPlayedDateTime":"2022-08-03T19:28:27Z"},
		{"titleId":"PPSA00002_00","name":"  "},
		{"name":"No number"},
		"nonsense"],"totalItemCount":7})", games), "a list of games refused");
	Check(games.size() == 3, "the wrong number of games: " + std::to_string(games.size()));
	Check(games[0].name == "New Game II" && games[0].id == "PPSA20599_00", "the last one played is not the first: " + games[0].name);
	Check(games[0].image == "https://image.api.playstation.com/vulcan/c.png" && games[0].playedSec == 60, "its picture or its time");
	Check(games[1].name == "Vieux jeu" && games[1].image == "https://gs2-sec.ww.prod.dl.playstation.net/a/icon0.png", "a picture asked for without encryption");
	Check(games[2].name == "Elsewhere" && games[2].image.empty(), "a picture taken from somebody else's server");
	Check(Games::ReadPlayStation(R"({"titles":[]})", games) && games.empty(), "no game is a list too");
	for(const char *wrong : { "", "[]", "{}", R"({"titles":{}})", R"({"error":{"message":"no"}})", "<html>" })
		Check(!Games::ReadPlayStation(wrong, games), std::string("read as a list: ") + wrong);

	std::string many = R"({"titles":[)";
	for(int i = 0; i < 40; i++)
		many += (i ? "," : "") + std::string(R"({"titleId":"T)") + std::to_string(i) + R"(","name":"Game )" + std::to_string(i) + R"("})";
	Check(Games::ReadPlayStation(many + "]}", games) && games.size() == Games::kKept && games[0].name == "Game 0", "not cut to what is kept");
}

void CheckXbox()
{
	std::vector<PlayedGame> games;
	Check(Games::ReadXbox(R"({"xuid":"1","titles":[
		{"titleId":"1","name":"Both","type":"Game","devices":["PC","XboxOne"],"displayImage":"http://store-images.s-microsoft.com/image/apps.1",
		 "images":[{"url":"http://store-images.s-microsoft.com/image/poster","type":"Poster"},{"url":"http://store-images.s-microsoft.com/image/box","type":"BoxArt"}],
		 "titleHistory":{"lastTimePlayed":"2020-10-08T01:55:12.4411936Z","visible":true,"canHide":false}},
		{"titleId":"2","name":"PC only","type":"Game","devices":["Win32"],"displayImage":"https://images-eds-ssl.xboxlive.com/image?url=x",
		 "titleHistory":{"lastTimePlayed":"2021-10-08T01:55:12Z","visible":true}},
		{"titleId":"3","name":"A film player","type":"App","devices":["XboxSeries"],"titleHistory":{"lastTimePlayed":"2021-10-08T01:55:12Z","visible":true}},
		{"titleId":"4","name":"Hidden","type":"Game","devices":["XboxSeries"],"titleHistory":{"lastTimePlayed":"2021-10-08T01:55:12Z","visible":false}},
		{"titleId":"5","name":"Newer","type":"Game","devices":["XboxSeries"],"displayImage":"https://store-images.s-microsoft.com/image/apps.5","images":null,
		 "titleHistory":{"lastTimePlayed":"2021-10-09T01:55:12Z","visible":true}}]})", games), "a history refused");
	Check(games.size() == 2 && games[0].name == "Newer" && games[1].name == "Both", "the wrong games of an Xbox");
	Check(games[0].image == "https://store-images.s-microsoft.com/image/apps.5" && games[1].image == "https://store-images.s-microsoft.com/image/box", "their pictures");
	Check(!Games::ReadXbox("{}", games), "nothing read as a history");
}

void CheckSignIn()
{
	std::string code = "before";
	Check(!Games::ParseRedirect(L"https://my.account.sony.com/sonyacct/signin/?redirect_uri=com.scee.psxandroid.scecompcall%3A%2F%2Fredirect&code=1", code) && code == "before",
			"Sony's own page taken for the end of the sign-in");
	Check(Games::ParseRedirect(L"com.scee.psxandroid.scecompcall://redirect/?code=v3.AbC&cid=1", code) && code == "v3.AbC", "the code was not read: " + code);
	Check(Games::ParseRedirect(L"com.scee.psxandroid.scecompcall://redirect?cid=1&code=v3.d#x", code) && code == "v3.d", "the code further on was not read: " + code);
	Check(Games::ParseRedirect(L"com.scee.psxandroid.scecompcall://redirect/?error=access_denied", code) && code.empty(), "a refusal with a code");
	const std::wstring url = Games::LoginUrl({});
	Check(url.starts_with(L"https://ca.account.sony.com/") && url.find(L"redirect_uri=com.scee.psxandroid.scecompcall%3A%2F%2Fredirect&") != std::wstring::npos,
			"the address of the sign-in");
}

void CheckKept()
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("distalink-games-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(folder);
	const std::filesystem::path file = folder / "games.json";
	const std::vector<PlayedGame> games = { { "PPSA1", "\xC3\x89l\xC3\xA9ment", "https://image.api.playstation.com/a.png", 1722713307000, 60 }, { "CUSA2", "Second", "", 0, 0 } };
	{
		GameLibrary library;
		library.Load(file);
		Check(!library.Linked() && library.Of(false).games.empty(), "something kept of nothing");
		library.SetSession({ "short-lived", "a-secret-of-the-user", 5 });
		Check(library.Told(false, games, 1000) && !library.Told(false, games, 2000), "a list that did not change told as another one");
		library.Told(true, { { "9", "Xbox game", "", 5, 0 } }, 1000);
	}
	std::string text;
	{
		std::ifstream stream(file, std::ios::binary);
		text.assign(std::istreambuf_iterator<char>(stream), {});
	}
	Check(text.find("a-secret-of-the-user") == std::string::npos && text.find("short-lived") == std::string::npos, "the session is on the disk as it is");
	{
		GameLibrary library;
		library.Load(file);
		Check(library.Linked() && library.Session().refreshToken == "a-secret-of-the-user" && library.Session().accessToken.empty(), "the session was not read again");
		Check(library.Of(false).games == games && library.Of(true).games.size() == 1, "the lists were not read again");
		library.DropSession();
		library.Forget(false);
	}
	GameLibrary library;
	library.Load(file);
	Check(!library.Linked() && library.Of(false).games.empty() && library.Of(false).toldAtMs == 0 && library.Of(true).games.size() == 1, "forgotten games came back");

	// The pictures of games no longer kept go, the others stay.
	const std::filesystem::path pictures = folder / "pictures";
	std::filesystem::create_directories(pictures);
	std::ofstream(pictures / Games::PictureName(games[0].image)) << "x";
	std::ofstream(pictures / Games::PictureName("https://image.api.playstation.com/old.png")) << "x";
	Games::FetchPictures({}, pictures, {}, games);
	Check(std::filesystem::exists(pictures / Games::PictureName(games[0].image)), "the picture of a game kept is gone");
	Check(!std::filesystem::exists(pictures / Games::PictureName("https://image.api.playstation.com/old.png")), "the picture of a game no longer kept stayed");
	std::filesystem::remove_all(folder);
}

} // namespace

int main()
{
	try
	{
		CheckDates();
		CheckPlayStation();
		CheckXbox();
		CheckSignIn();
		CheckKept();
	}
	catch(const std::exception &error)
	{
		std::printf("FAILED: %s\n", error.what());
		return 1;
	}
	std::printf("Lists of games: all checks passed\n");
	return 0;
}
