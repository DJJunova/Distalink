#include "xbox/XboxAccount.h"

#include "util/Files.h"
#include "util/Https.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <cstdio>
#include <ctime>
#include <format>

namespace psr {

namespace {

// Public client of Microsoft's own Xbox web player, as the reference open-source
// clients use it (Greenlight's "MSAL" sign-in): consumer accounts, device code.
constexpr char kClientId[] = "1f907974-e22b-4810-a9de-d9647380c97e";
constexpr char kScope[] = "xboxlive.signin openid profile offline_access";
constexpr char kDeviceCodeUrl[] = "https://login.microsoftonline.com/consumers/oauth2/v2.0/devicecode";
constexpr char kTokenUrl[] = "https://login.microsoftonline.com/consumers/oauth2/v2.0/token";
constexpr char kUserAuthUrl[] = "https://user.auth.xboxlive.com/user/authenticate";
constexpr char kXstsUrl[] = "https://xsts.auth.xboxlive.com/xsts/authorize";
constexpr char kXhomeLoginUrl[] = "https://xhome.gssv-play-prod.xboxlive.com/v2/login/user";
constexpr char kTransferUrl[] = "https://login.live.com/oauth20_token.srf";

HttpsResponse PostForm(const char *url, const std::vector<std::pair<std::string, std::string>> &fields)
{
	HttpsRequest request;
	request.method = "POST";
	request.url = url;
	request.headers = { { "Content-Type", "application/x-www-form-urlencoded" }, { "Cache-Control", "no-store, must-revalidate, no-cache" } };
	request.body = FormEncode(fields);
	request.timeoutMs = 20000;
	return HttpsSend(request);
}

HttpsResponse PostJson(const char *url, const json &body, std::vector<std::pair<std::string, std::string>> headers)
{
	HttpsRequest request;
	request.method = "POST";
	request.url = url;
	headers.emplace_back("Content-Type", "application/json");
	headers.emplace_back("Accept", "application/json");
	headers.emplace_back("Cache-Control", "no-cache");
	request.headers = std::move(headers);
	request.body = JsonDump(body);
	request.timeoutMs = 20000;
	return HttpsSend(request);
}

std::string NetworkError(const HttpsResponse &response)
{
	if(!response.error.empty())
		return response.error;
	const json body = json::parse(response.body, nullptr, false);
	std::string detail = JsonString(body, "error_description");
	if(detail.empty())
		detail = JsonString(body, "error");
	if(detail.empty())
		detail = "HTTP " + std::to_string(response.status);
	// (Microsoft adds trace and correlation ids on new lines: the first line says it)
	const size_t newline = detail.find_first_of("\r\n");
	return newline == std::string::npos ? detail : detail.substr(0, newline);
}

/// "2026-12-02T05:21:12.6017321Z" in milliseconds since 1970 (0 when it does not read).
int64_t ParseIsoTime(const std::string &text)
{
	std::tm parts{};
	if(sscanf_s(text.c_str(), "%d-%d-%dT%d:%d:%d", &parts.tm_year, &parts.tm_mon, &parts.tm_mday, &parts.tm_hour, &parts.tm_min, &parts.tm_sec) != 6)
		return 0;
	parts.tm_year -= 1900;
	parts.tm_mon -= 1;
	const time_t seconds = _mkgmtime(&parts);
	return seconds < 0 ? 0 : static_cast<int64_t>(seconds) * 1000;
}

/// What Xbox Live says when an account cannot use it (XSTS "XErr"), for the user.
std::string XstsRefusal(const HttpsResponse &response)
{
	const json body = json::parse(response.body, nullptr, false);
	const int64_t code = JsonValue<int64_t>(body, "XErr", 0);
	switch(code)
	{
		case 2148916233:
			return Tr("Ce compte Microsoft n'a pas encore de profil Xbox : ouvre-le une fois sur xbox.com ou sur la console.",
					"This Microsoft account has no Xbox profile yet: open it once on xbox.com or on the console.");
		case 2148916235:
			return Tr("Xbox Live n'est pas disponible dans le pays de ce compte.", "Xbox Live is not available in this account's country.");
		case 2148916236:
		case 2148916237:
			return Tr("Ce compte doit d'abord vérifier son âge sur xbox.com.", "This account must first verify its age on xbox.com.");
		case 2148916238:
			return Tr("Ce compte enfant doit être ajouté à une famille Microsoft par un adulte avant de pouvoir jouer à distance.",
					"This child account must be added to a Microsoft family by an adult before it can play remotely.");
		default:
			break;
	}
	return NetworkError(response);
}

struct XstsToken
{
	std::string token;
	std::string uhs;
	std::string gamertag;
	int64_t expiresAtMs = 0;
};

bool Xsts(const std::string &userToken, const char *relyingParty, XstsToken &out, std::string &error)
{
	const json body = { { "Properties", { { "SandboxId", "RETAIL" }, { "UserTokens", json::array({ userToken }) } } },
		{ "RelyingParty", relyingParty },
		{ "TokenType", "JWT" } };
	const HttpsResponse response = PostJson(kXstsUrl, body, { { "x-xbl-contract-version", "1" }, { "Origin", "https://www.xbox.com" }, { "Referer", "https://www.xbox.com/" } });
	if(!response.Ok())
	{
		error = response.status == 401 ? XstsRefusal(response) : NetworkError(response);
		return false;
	}
	const json answer = json::parse(response.body, nullptr, false);
	out.token = JsonString(answer, "Token");
	out.expiresAtMs = ParseIsoTime(JsonString(answer, "NotAfter"));
	if(answer.contains("DisplayClaims") && answer["DisplayClaims"].contains("xui") && answer["DisplayClaims"]["xui"].is_array()
			&& !answer["DisplayClaims"]["xui"].empty())
	{
		const json &claims = answer["DisplayClaims"]["xui"][0];
		out.uhs = JsonString(claims, "uhs");
		out.gamertag = JsonString(claims, "gtg");
	}
	if(out.token.empty() || out.uhs.empty())
	{
		error = "unexpected answer from Xbox Live";
		return false;
	}
	return true;
}

} // namespace

const std::string &XboxAuthorization::BaseUri() const
{
	static const std::string none;
	return baseUris.empty() ? none : baseUris.front();
}

// ------------------------------------------------------------------ storage

void XboxAccount::Load(const std::filesystem::path &file)
{
	file_ = file;
	std::string text;
	if(!ReadFileText(file_, text))
		return;
	const json document = json::parse(text, nullptr, false);
	if(!document.is_object())
		return;
	gamertag_ = JsonString(document, "gamertag");
	const std::string sealed = JsonString(document, "refresh");
	if(sealed.empty())
		return;
	std::vector<uint8_t> raw;
	if(UnprotectFromBase64(sealed, raw))
		refreshToken_.assign(raw.begin(), raw.end());
	else
		LogWarn("xbox", "The saved Microsoft sign-in cannot be read on this Windows account; sign in again");
}

void XboxAccount::UseTestServer(const std::string &baseUri)
{
	test_ = true;
	refreshToken_ = "test";
	gamertag_ = "Testeur";
	XboxAuthorization authorization;
	authorization.gsToken = "test";
	authorization.gsExpiresAtMs = EpochMs() + 24LL * 3600 * 1000;
	authorization.webExpiresAtMs = authorization.gsExpiresAtMs;
	authorization.baseUris = { baseUri };
	authorization.gamertag = gamertag_;
	current_ = authorization;
}

void XboxAccount::Save()
{
	if(file_.empty() || test_)
		return;
	json document = { { "version", 1 } };
	if(!refreshToken_.empty())
	{
		const std::string sealed = ProtectToBase64(reinterpret_cast<const uint8_t *>(refreshToken_.data()), refreshToken_.size());
		// Windows could not protect it just now: the file is left as it is rather
		// than written without the sign-in.
		if(sealed.empty())
		{
			LogWarn("xbox", "The Microsoft sign-in could not be protected; the account file is not saved this time");
			return;
		}
		document["refresh"] = sealed;
		document["gamertag"] = gamertag_;
	}
	if(!WriteFileAtomic(file_, document.dump(2)))
		LogError("xbox", "Cannot save the Xbox account file");
}

const XboxAuthorization *XboxAccount::Current(int64_t nowMs) const
{
	return current_ && current_->Valid(nowMs) ? &*current_ : nullptr;
}

void XboxAccount::Apply(const XboxAuthorization &authorization)
{
	current_ = authorization;
	if(!authorization.refreshToken.empty())
		refreshToken_ = authorization.refreshToken;
	if(!authorization.gamertag.empty())
		gamertag_ = authorization.gamertag;
	Save();
}

void XboxAccount::SignOut()
{
	refreshToken_.clear();
	gamertag_.clear();
	current_.reset();
	Save();
}

json XboxAccount::ToJson() const
{
	return { { "signedIn", SignedIn() }, { "gamertag", gamertag_ } };
}

// ------------------------------------------------------------------ network

bool XboxAccount::RequestDeviceCode(XboxDeviceCode &out, std::string &error)
{
	const HttpsResponse response = PostForm(kDeviceCodeUrl, { { "client_id", kClientId }, { "scope", kScope } });
	if(!response.Ok())
	{
		error = NetworkError(response);
		return false;
	}
	const json body = json::parse(response.body, nullptr, false);
	out.deviceCode = JsonString(body, "device_code");
	out.userCode = JsonString(body, "user_code");
	out.verificationUri = JsonString(body, "verification_uri");
	out.intervalSec = std::max(1, JsonValue<int>(body, "interval", 5));
	out.expiresAtMs = EpochMs() + JsonValue<int64_t>(body, "expires_in", 900) * 1000;
	if(out.deviceCode.empty() || out.userCode.empty() || !StartsWith(out.verificationUri, "https://"))
	{
		error = "unexpected answer from the sign-in server";
		return false;
	}
	return true;
}

XboxAccount::Poll XboxAccount::PollDeviceCode(const std::string &deviceCode, std::string &refreshToken, std::string &accessToken, std::string &error)
{
	const HttpsResponse response = PostForm(kTokenUrl,
			{ { "grant_type", "urn:ietf:params:oauth:grant-type:device_code" }, { "client_id", kClientId }, { "device_code", deviceCode } });
	if(!response.error.empty())
	{
		// A network hiccup is not the user's refusal: ask again at the next turn.
		error = response.error;
		return Poll::Pending;
	}
	const json body = json::parse(response.body, nullptr, false);
	if(response.status == 200)
	{
		refreshToken = JsonString(body, "refresh_token");
		accessToken = JsonString(body, "access_token");
		if(refreshToken.empty() || accessToken.empty())
		{
			error = "unexpected answer from the sign-in server";
			return Poll::Failed;
		}
		return Poll::Done;
	}
	const std::string code = JsonString(body, "error");
	if(code == "authorization_pending")
		return Poll::Pending;
	if(code == "slow_down")
		return Poll::SlowDown;
	if(code == "expired_token" || code == "code_expired")
		return Poll::Expired;
	if(code == "authorization_declined" || code == "access_denied")
		return Poll::Declined;
	error = NetworkError(response);
	return Poll::Failed;
}

bool XboxAccount::Authorize(const std::string &refreshToken, const std::string &freshAccessToken, XboxAuthorization &out, std::string &error)
{
	out = XboxAuthorization{};
	std::string accessToken = freshAccessToken;
	out.refreshToken = refreshToken;
	if(accessToken.empty())
	{
		const HttpsResponse response = PostForm(kTokenUrl,
				{ { "client_id", kClientId }, { "grant_type", "refresh_token" }, { "refresh_token", refreshToken }, { "scope", kScope } });
		if(!response.Ok())
		{
			// 400 here: the sign-in is no longer valid (revoked, expired, password changed).
			error = response.status == 400 ? Tr("La connexion au compte Microsoft a expiré : reconnecte-toi.", "The Microsoft sign-in has expired: sign in again.")
										   : NetworkError(response);
			return false;
		}
		const json body = json::parse(response.body, nullptr, false);
		accessToken = JsonString(body, "access_token");
		const std::string renewed = JsonString(body, "refresh_token");
		if(!renewed.empty())
			out.refreshToken = renewed;
		if(accessToken.empty())
		{
			error = "unexpected answer from the sign-in server";
			return false;
		}
	}

	// Xbox Live user token, from the Microsoft account's ("d=": Azure AD v2 token).
	const json userBody = { { "Properties", { { "AuthMethod", "RPS" }, { "RpsTicket", "d=" + accessToken }, { "SiteName", "user.auth.xboxlive.com" } } },
		{ "RelyingParty", "http://auth.xboxlive.com" },
		{ "TokenType", "JWT" } };
	const HttpsResponse user = PostJson(kUserAuthUrl, userBody, { { "x-xbl-contract-version", "1" }, { "Origin", "https://www.xbox.com" }, { "Referer", "https://www.xbox.com/" } });
	if(!user.Ok())
	{
		error = NetworkError(user);
		return false;
	}
	const std::string userToken = JsonString(json::parse(user.body, nullptr, false), "Token");
	if(userToken.empty())
	{
		error = "unexpected answer from Xbox Live";
		return false;
	}

	// One token for the streaming servers, one for Xbox Live itself (consoles list, wake).
	XstsToken gssv;
	XstsToken web;
	if(!Xsts(userToken, "http://gssv.xboxlive.com/", gssv, error) || !Xsts(userToken, "http://xboxlive.com", web, error))
		return false;
	out.webToken = "XBL3.0 x=" + web.uhs + ";" + web.token;
	out.webExpiresAtMs = web.expiresAtMs > 0 ? web.expiresAtMs : EpochMs() + 3600 * 1000;
	out.gamertag = web.gamertag;

	// The remote play ("xhome") offering: its token and its regions.
	const HttpsResponse login = PostJson(kXhomeLoginUrl, { { "token", gssv.token }, { "offeringId", "xhome" } }, { { "x-gssv-client", "XboxComBrowser" } });
	if(!login.Ok())
	{
		error = login.status == 403 || login.status == 401
					? Tr("Ce compte ne peut pas utiliser la lecture à distance Xbox.", "This account cannot use Xbox remote play.")
					: NetworkError(login);
		return false;
	}
	const json offering = json::parse(login.body, nullptr, false);
	out.gsToken = JsonString(offering, "gsToken");
	out.gsExpiresAtMs = EpochMs() + JsonValue<int64_t>(offering, "durationInSeconds", 3600) * 1000;
	if(offering.contains("offeringSettings") && offering["offeringSettings"].contains("regions") && offering["offeringSettings"]["regions"].is_array())
	{
		for(const json &region : offering["offeringSettings"]["regions"])
		{
			const std::string uri = JsonString(region, "baseUri");
			if(!StartsWith(uri, "https://"))
				continue;
			if(JsonValue<bool>(region, "isDefault", false))
				out.baseUris.insert(out.baseUris.begin(), uri);
			else
				out.baseUris.push_back(uri);
		}
	}
	if(out.gsToken.empty() || out.baseUris.empty())
	{
		error = "unexpected answer from the Xbox streaming servers";
		return false;
	}
	return true;
}

bool XboxAccount::TransferToken(const std::string &refreshToken, std::string &token, std::string &error)
{
	const HttpsResponse response = PostForm(kTransferUrl,
			{ { "client_id", kClientId },
					{ "scope", "service::http://Passport.NET/purpose::PURPOSE_XBOX_CLOUD_CONSOLE_TRANSFER_TOKEN" },
					{ "grant_type", "refresh_token" },
					{ "refresh_token", refreshToken } });
	if(!response.Ok())
	{
		error = NetworkError(response);
		return false;
	}
	token = JsonString(json::parse(response.body, nullptr, false), "access_token");
	if(token.empty())
	{
		error = "unexpected answer from the sign-in server";
		return false;
	}
	return true;
}

} // namespace psr
