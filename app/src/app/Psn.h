#pragma once

#include "util/Json.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace psr {

struct PsnTokens
{
	std::string accessToken;
	std::string refreshToken;
	int64_t expiresAtMs = 0;
	std::array<uint8_t, 8> accountId{};
	bool haveAccountId = false;
};

/// The PlayStation Network account used to pair consoles (its numeric id) and,
/// later, to reach them from outside the home network (its tokens).
///
/// The password never goes through this program: the user signs in on Sony's
/// own page, which hands back a one-time code; only the resulting tokens are
/// kept, encrypted for the current Windows user. Main thread only, except the
/// static network functions.
class PsnAccount
{
public:
	void Load(const std::filesystem::path &file);

	bool SignedIn() const { return !refreshToken_.empty(); }
	bool HasAccountId() const { return haveAccountId_; }
	const std::array<uint8_t, 8> &AccountId() const { return accountId_; }
	int64_t TokenExpiresAtMs() const { return SignedIn() ? expiresAtMs_ : 0; }
	const std::string &RefreshToken() const { return refreshToken_; }
	/// Empty when there is none or when it is about to expire.
	std::string ValidAccessToken() const;

	/// The base64 form other Remote Play tools show (8 bytes).
	bool SetAccountIdBase64(const std::string &text);
	void ApplyTokens(const PsnTokens &tokens);
	void SignOut();
	json ToJson() const;

	// ---- Sony's sign-in flow (the same public client the reference tools use)
	static std::wstring LoginUrl();
	/// True when url is the page Sony redirects to after signing in; extracts its code.
	static bool ParseRedirect(const std::wstring &url, std::string &code);
	/// Blocking network calls: worker thread.
	static bool ExchangeCode(const std::string &code, PsnTokens &out, std::string &error);
	/// refused (optional): Sony turned the saved session down for good (expired,
	/// revoked, password changed): only signing in again helps, retrying does not.
	static bool Refresh(const std::string &refreshToken, PsnTokens &out, std::string &error, bool *refused = nullptr);
	/// The saved session no longer works: the tokens go, the account id (pairing)
	/// stays, and SignedIn() turns false until the user signs in again.
	void DropSession();

private:
	void Save();

	std::filesystem::path file_;
	std::string accessToken_;
	std::string refreshToken_;
	int64_t expiresAtMs_ = 0;
	std::array<uint8_t, 8> accountId_{};
	bool haveAccountId_ = false;
	/// psn.json is there and could not be read: it is not written over this run.
	bool readFailed_ = false;
};

} // namespace psr
