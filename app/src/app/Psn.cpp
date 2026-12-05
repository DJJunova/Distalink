#include "app/Psn.h"

#include "util/Files.h"
#include "util/Http.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/Text.h"

#include <charconv>
#include <cstring>

namespace psr {

namespace {

// Public client of Sony's own Remote Play application, as used by chiaki-ng.
constexpr char kClientId[] = "ba495a24-818c-472b-b12d-ff231c1b5745";
constexpr char kClientSecret[] = "mvaiZkRsAsI1IBkY";
constexpr char kAuthorizeUrl[] = "https://auth.api.sonyentertainmentnetwork.com/2.0/oauth/authorize";
constexpr char kTokenUrl[] = "https://auth.api.sonyentertainmentnetwork.com/2.0/oauth/token";
constexpr char kRedirectUrl[] = "https://remoteplay.dl.playstation.net/remoteplay/redirect";
constexpr char kScope[] = "psn:clientapp referenceDataService:countryConfig.read pushNotification:webSocket.desktop.connect "
						  "sessionManager:remotePlaySession.system.update";

std::string BasicAuthHeader()
{
	const std::string pair = std::string(kClientId) + ":" + kClientSecret;
	return "Authorization: Basic " + Base64Encode(reinterpret_cast<const uint8_t *>(pair.data()), pair.size());
}

std::string ErrorFromBody(const HttpResult &response)
{
	json body = json::parse(response.body, nullptr, false);
	std::string detail = JsonString(body, "error_description");
	if(detail.empty())
		detail = JsonString(body, "error");
	if(detail.empty())
		detail = "HTTP " + std::to_string(response.status);
	return detail;
}

/// previousRefresh: the refresh token sent (a renewal), kept when the answer
/// gives no new one, as OAuth allows.
bool ParseTokenResponse(const HttpResult &response, PsnTokens &out, std::string &error, const std::string &previousRefresh = {},
		bool *refused = nullptr)
{
	if(refused)
		*refused = false;
	if(!response.ok)
	{
		error = response.error.empty() ? "network error" : response.error;
		return false;
	}
	if(response.status != 200)
	{
		error = ErrorFromBody(response);
		// 400 "invalid_grant" (or a 401): the session itself was refused, not the network.
		const json body = json::parse(response.body, nullptr, false);
		const std::string code = JsonString(body, "error");
		if(refused && (response.status == 401 || code == "invalid_grant" || code == "invalid_token"))
			*refused = true;
		return false;
	}
	json body = json::parse(response.body, nullptr, false);
	out.accessToken = JsonString(body, "access_token");
	out.refreshToken = JsonString(body, "refresh_token");
	if(out.refreshToken.empty())
		out.refreshToken = previousRefresh;
	int64_t expiresIn = JsonValue<int64_t>(body, "expires_in", 3600);
	if(expiresIn <= 0)
		expiresIn = 3600;
	out.expiresAtMs = EpochMs() + expiresIn * 1000;
	if(out.accessToken.empty() || out.refreshToken.empty())
	{
		error = "unexpected answer from the sign-in server";
		return false;
	}
	// (not secret, and it settles whether Sony granted what remote play needs)
	const std::string scope = JsonString(body, "scope");
	if(!scope.empty())
		LogInfo("psn", "Session granted for: {}", scope);
	return true;
}

/// The account id consoles expect: the numeric user id as 8 little-endian bytes.
bool FetchAccountId(PsnTokens &tokens, std::string &error)
{
	const HttpResult response = HttpRequest("GET", std::string(kTokenUrl) + "/" + tokens.accessToken,
			{ BasicAuthHeader(), "Content-Type: application/json" });
	if(!response.ok || response.status != 200)
	{
		error = response.ok ? ErrorFromBody(response) : (response.error.empty() ? "network error" : response.error);
		return false;
	}
	json body = json::parse(response.body, nullptr, false);
	const std::string userId = JsonString(body, "user_id");
	uint64_t value = 0;
	const auto parsed = std::from_chars(userId.data(), userId.data() + userId.size(), value);
	if(userId.empty() || parsed.ec != std::errc() || parsed.ptr != userId.data() + userId.size())
	{
		error = "the account id is missing from the answer";
		return false;
	}
	for(size_t i = 0; i < tokens.accountId.size(); i++)
		tokens.accountId[i] = static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
	tokens.haveAccountId = true;
	return true;
}

} // namespace

void PsnAccount::Load(const std::filesystem::path &file)
{
	file_ = file;
	std::string text;
	switch(ReadFileTextChecked(file_, text))
	{
		case FileRead::Missing:
			return;
		case FileRead::Failed:
			// The session is in there: nothing is written over it this run.
			LogError("psn", "psn.json exists but cannot be read; the PSN account is not saved this time");
			readFailed_ = true;
			return;
		case FileRead::Ok:
			break;
	}
	json document = json::parse(text, nullptr, false);
	if(!document.is_object())
		return;

	std::vector<uint8_t> raw;
	if(Base64Decode(JsonString(document, "accountId"), raw) && raw.size() == accountId_.size())
	{
		std::memcpy(accountId_.data(), raw.data(), accountId_.size());
		haveAccountId_ = true;
	}

	const std::string protectedTokens = JsonString(document, "tokens");
	if(!protectedTokens.empty())
	{
		std::vector<uint8_t> secret;
		if(UnprotectFromBase64(protectedTokens, secret))
		{
			json tokens = json::parse(std::string(secret.begin(), secret.end()), nullptr, false);
			accessToken_ = JsonString(tokens, "access");
			refreshToken_ = JsonString(tokens, "refresh");
			expiresAtMs_ = JsonValue<int64_t>(tokens, "expiresAt", 0);
		}
		else
			LogWarn("psn", "The saved PSN session cannot be read on this Windows account; sign in again");
	}
}

void PsnAccount::Save()
{
	if(file_.empty() || readFailed_)
		return;
	json document = { { "version", 1 } };
	if(haveAccountId_)
		document["accountId"] = Base64Encode(accountId_.data(), accountId_.size());
	if(!refreshToken_.empty())
	{
		const std::string tokens = JsonDump({ { "access", accessToken_ }, { "refresh", refreshToken_ }, { "expiresAt", expiresAtMs_ } });
		document["tokens"] = ProtectToBase64(reinterpret_cast<const uint8_t *>(tokens.data()), tokens.size());
		// Windows could not protect them just now: the file on disk is left as it is
		// rather than written without the session.
		if(document["tokens"].get<std::string>().empty())
		{
			LogWarn("psn", "The PSN session could not be protected; the account file is not saved this time");
			return;
		}
	}
	if(!WriteFileAtomic(file_, document.dump(2)))
		LogError("psn", "Cannot save the PSN account file");
}

std::string PsnAccount::ValidAccessToken() const
{
	// A connection through PSN keeps using the token for tens of seconds (the
	// console woken, ports tried, attempts repeated): one about to expire is
	// renewed first rather than cut off in the middle.
	constexpr int64_t kMarginMs = 5 * 60 * 1000;
	if(accessToken_.empty() || EpochMs() + kMarginMs >= expiresAtMs_)
		return {};
	return accessToken_;
}

bool PsnAccount::SetAccountIdBase64(const std::string &text)
{
	std::vector<uint8_t> raw;
	if(!Base64Decode(Trim(text), raw) || raw.size() != accountId_.size())
		return false;
	std::memcpy(accountId_.data(), raw.data(), accountId_.size());
	haveAccountId_ = true;
	Save();
	return true;
}

void PsnAccount::ApplyTokens(const PsnTokens &tokens)
{
	accessToken_ = tokens.accessToken;
	refreshToken_ = tokens.refreshToken;
	expiresAtMs_ = tokens.expiresAtMs;
	if(tokens.haveAccountId)
	{
		accountId_ = tokens.accountId;
		haveAccountId_ = true;
	}
	Save();
}

void PsnAccount::DropSession()
{
	accessToken_.clear();
	refreshToken_.clear();
	expiresAtMs_ = 0;
	Save();
}

void PsnAccount::SignOut()
{
	accessToken_.clear();
	refreshToken_.clear();
	expiresAtMs_ = 0;
	accountId_ = {};
	haveAccountId_ = false;
	Save();
}

json PsnAccount::ToJson() const
{
	return { { "signedIn", SignedIn() }, { "hasAccountId", haveAccountId_ }, { "tokenExpiresAt", TokenExpiresAtMs() } };
}

std::wstring PsnAccount::LoginUrl()
{
	std::string url = kAuthorizeUrl;
	url += "?service_entity=urn:service-entity:psn&response_type=code&client_id=";
	url += kClientId;
	url += "&redirect_uri=";
	url += UrlEncode(kRedirectUrl);
	url += "&scope=";
	url += UrlEncode(kScope);
	url += "&request_locale=";
	url += French() ? "fr_FR" : "en_US";
	url += "&ui=pr&service_logo=ps&layout_type=popup&smcid=remoteplay&prompt=always&PlatformPrivacyWs1=minimal&";
	return Widen(url);
}

bool PsnAccount::ParseRedirect(const std::wstring &url, std::string &code)
{
	const std::string text = Narrow(url);
	if(!StartsWith(text, kRedirectUrl))
		return false;
	code.clear();
	const size_t query = text.find('?');
	if(query == std::string::npos)
		return true;
	size_t position = query + 1;
	while(position < text.size())
	{
		size_t end = text.find_first_of("&#", position);
		if(end == std::string::npos)
			end = text.size();
		const std::string_view pair(text.data() + position, end - position);
		if(pair.substr(0, 5) == "code=")
		{
			code = std::string(pair.substr(5));
			break;
		}
		if(end >= text.size() || text[end] == '#')
			break;
		position = end + 1;
	}
	return true;
}

bool PsnAccount::ExchangeCode(const std::string &code, PsnTokens &out, std::string &error)
{
	const std::string body = "grant_type=authorization_code&code=" + UrlEncode(code) + "&scope=" + UrlEncode(kScope)
			+ "&redirect_uri=" + UrlEncode(kRedirectUrl) + "&";
	const HttpResult response = HttpRequest("POST", kTokenUrl, { BasicAuthHeader(), "Content-Type: application/x-www-form-urlencoded" }, body);
	if(!ParseTokenResponse(response, out, error))
		return false;
	return FetchAccountId(out, error);
}

bool PsnAccount::Refresh(const std::string &refreshToken, PsnTokens &out, std::string &error, bool *refused)
{
	const std::string body = "grant_type=refresh_token&refresh_token=" + UrlEncode(refreshToken) + "&scope=" + UrlEncode(kScope)
			+ "&redirect_uri=" + UrlEncode(kRedirectUrl) + "&";
	const HttpResult response = HttpRequest("POST", kTokenUrl, { BasicAuthHeader(), "Content-Type: application/x-www-form-urlencoded" }, body);
	return ParseTokenResponse(response, out, error, refreshToken, refused);
}

} // namespace psr
