#pragma once

#include "util/Https.h"
#include "xbox/XboxAccount.h"

#include <string>
#include <vector>

namespace psr {

/// One console of the account, as Xbox Live describes it.
struct XboxConsoleInfo
{
	/// The console's id, used to start a session ("serverId").
	std::string serverId;
	std::string name;
	/// "XboxSeriesX", "XboxSeriesS", "XboxOne", "XboxOneS", "XboxOneX".
	std::string consoleType;
	/// "On", "ConnectedStandby", "Off" or "Unknown".
	std::string powerState;
	/// Remote play is allowed in the console's settings.
	bool streamingEnabled = true;
};

/// The REST side of Xbox remote play ("xHome"): Xbox Live's console list and
/// commands, and the streaming servers' session calls. Blocking: worker threads.
namespace XboxApi {

/// "Xbox Series X" for "XboxSeriesX".
std::string ModelName(const std::string &consoleType);

/// The account's consoles that remote play can reach (streaming servers' list,
/// with Xbox Live's power states when it answers).
bool ListConsoles(const XboxAuthorization &authorization, std::vector<XboxConsoleInfo> &out, std::string &error);

/// A command to the console through Xbox Live ("Power" / "WakeUp" turns it on
/// from its standby, "Power" / "TurnOff" puts it back). webToken: "XBL3.0 x=...".
bool Command(const std::string &webToken, const std::string &serverId, const char *type, const char *command, std::string &error);

/// What the streaming servers are told about this client. osName chooses the
/// resolution they send: "windows" 1080p, "android" 720p.
std::string DeviceInfo(const std::string &osName);

/// One call to the streaming servers. path starts with "/". allowLoopbackHttp:
/// the base URI may be a test server on this computer.
HttpsResponse Gssv(const std::string &baseUri, const std::string &gsToken, const std::string &method, const std::string &path,
		const std::string &body, const std::string &osName, int timeoutMs = 15000);

/// A random identifier ("8-4-4-4-12" lower-case hexadecimal).
std::string NewUuid();

} // namespace XboxApi

} // namespace psr
