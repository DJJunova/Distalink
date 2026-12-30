#pragma once

#include "util/Json.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace psr {

/// What Microsoft's page asks the user to type (device code sign-in, RFC 8628).
struct XboxDeviceCode
{
	/// Kept by the program to ask whether the user is done; never shown.
	std::string deviceCode;
	/// "ABCD1234": typed by the user on the page.
	std::string userCode;
	/// https://www.microsoft.com/link
	std::string verificationUri;
	int64_t expiresAtMs = 0;
	int intervalSec = 5;
};

/// Everything a session needs, all short-lived, obtained from the account's
/// refresh token: the xHome streaming token and its region, and the Xbox Live
/// token that lists and wakes the consoles.
struct XboxAuthorization
{
	/// "Bearer" token of the streaming servers.
	std::string gsToken;
	int64_t gsExpiresAtMs = 0;
	/// The region's host, first the one Microsoft marks as default.
	std::vector<std::string> baseUris;
	/// "XBL3.0 x=<uhs>;<token>" for xccs.xboxlive.com (console list, wake).
	std::string webToken;
	int64_t webExpiresAtMs = 0;
	std::string gamertag;
	/// The account's number at Xbox Live, which its history of games is asked by.
	std::string xuid;
	/// The refresh token Microsoft handed back with these (it changes at each use).
	std::string refreshToken;

	bool Valid(int64_t nowMs) const { return !gsToken.empty() && nowMs + 5 * 60 * 1000 < gsExpiresAtMs && nowMs + 5 * 60 * 1000 < webExpiresAtMs; }
	const std::string &BaseUri() const;
};

/// The Microsoft account used to reach the user's Xbox consoles through Xbox
/// Live (remote play, "xHome").
///
/// The password never goes through this program: the user signs in on
/// Microsoft's own page with a short code (the same public client the reference
/// open-source clients use); only the resulting refresh token is kept,
/// encrypted for the current Windows user. Main thread only, except the static
/// network functions (worker threads).
class XboxAccount
{
public:
	void Load(const std::filesystem::path &file);

	bool SignedIn() const { return !refreshToken_.empty(); }
	const std::string &RefreshToken() const { return refreshToken_; }
	const std::string &Gamertag() const { return gamertag_; }
	/// The authorization obtained last, when still valid.
	const XboxAuthorization *Current(int64_t nowMs) const;
	void Apply(const XboxAuthorization &authorization);
	void SignOut();
	/// Test runs: a pretend account whose streaming servers are a test server on
	/// this computer (tests/xbox_fake_console.cpp). Nothing is saved.
	void UseTestServer(const std::string &baseUri);
	json ToJson() const;

	// ---- network (worker threads)
	static bool RequestDeviceCode(XboxDeviceCode &out, std::string &error);
	enum class Poll { Pending, SlowDown, Done, Expired, Declined, Failed };
	/// Done: refreshToken and accessToken are filled.
	static Poll PollDeviceCode(const std::string &deviceCode, std::string &refreshToken, std::string &accessToken, std::string &error);
	/// From the account's refresh token (and an access token when one was just
	/// obtained), everything a session needs. error: words for the user.
	static bool Authorize(const std::string &refreshToken, const std::string &accessToken, XboxAuthorization &out, std::string &error);
	/// The short-lived "transfer" token a streaming server may ask for (state
	/// ReadyToConnect).
	static bool TransferToken(const std::string &refreshToken, std::string &token, std::string &error);

private:
	void Save();

	std::filesystem::path file_;
	bool test_ = false;
	std::string refreshToken_;
	std::string gamertag_;
	std::optional<XboxAuthorization> current_;
};

} // namespace psr
