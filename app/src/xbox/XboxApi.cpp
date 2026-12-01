#include "xbox/XboxApi.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <format>

namespace psr::XboxApi {

namespace {

constexpr char kDevicesUrl[] = "https://xccs.xboxlive.com/lists/devices?queryCurrentDevice=false&includeStorageDevices=true";
constexpr char kCommandsUrl[] = "https://xccs.xboxlive.com/commands";

std::vector<std::pair<std::string, std::string>> XccsHeaders(const std::string &webToken)
{
	return { { "Authorization", webToken },
		{ "x-xbl-contract-version", "4" },
		{ "skillplatform", "RemoteManagement" },
		{ "Accept-Language", "en-US" },
		{ "Accept", "application/json" } };
}

/// A test server on this computer stands in for the streaming servers (test runs only).
bool LoopbackBase(const std::string &baseUri)
{
	return StartsWith(baseUri, "http://127.0.0.1:");
}

} // namespace

std::string ModelName(const std::string &consoleType)
{
	static const struct
	{
		const char *type;
		const char *name;
	} names[] = {
		{ "XboxSeriesX", "Xbox Series X" }, { "XboxSeriesS", "Xbox Series S" }, { "XboxOneX", "Xbox One X" },
		{ "XboxOneS", "Xbox One S" },       { "XboxOne", "Xbox One" },
	};
	for(const auto &entry : names)
		if(consoleType == entry.type)
			return entry.name;
	return consoleType.empty() ? "Xbox" : consoleType;
}

std::string NewUuid()
{
	GUID guid{};
	if(FAILED(CoCreateGuid(&guid)))
		return "00000000-0000-4000-8000-000000000000";
	return std::format("{:08x}-{:04x}-{:04x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}", guid.Data1, guid.Data2, guid.Data3, guid.Data4[0],
			guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
}

std::string DeviceInfo(const std::string &osName)
{
	// What Microsoft's own web player sends (as the reference clients copy it).
	const json info = {
		{ "appInfo",
				{ { "env",
						{ { "clientAppId", "www.xbox.com" },
								{ "clientAppType", "browser" },
								{ "clientAppVersion", "26.1.97" },
								{ "clientSdkVersion", "10.3.7" },
								{ "httpEnvironment", "prod" },
								{ "sdkInstallId", "" } } } } },
		{ "dev",
				{ { "hw", { { "make", "Microsoft" }, { "model", "unknown" }, { "sdktype", "web" } } },
						{ "os", { { "name", osName }, { "ver", "22631.2715" }, { "platform", "desktop" } } },
						{ "displayInfo",
								{ { "dimensions", { { "widthInPixels", 1920 }, { "heightInPixels", 1080 } } },
										{ "pixelDensity", { { "dpiX", 1 }, { "dpiY", 1 } } } } },
						{ "browser", { { "browserName", "chrome" }, { "browserVersion", "140.0.3485.54" } } } } },
	};
	return JsonDump(info);
}

HttpsResponse Gssv(const std::string &baseUri, const std::string &gsToken, const std::string &method, const std::string &path,
		const std::string &body, const std::string &osName, int timeoutMs)
{
	HttpsRequest request;
	request.method = method;
	request.url = baseUri + path;
	request.headers = { { "Authorization", "Bearer " + gsToken },
		{ "Content-Type", "application/json" },
		{ "Accept", "application/json" },
		{ "X-Gssv-Client", "XboxComBrowser" },
		{ "X-MS-Device-Info", DeviceInfo(osName) } };
	request.body = body;
	request.timeoutMs = timeoutMs;
	request.allowLoopbackHttp = LoopbackBase(baseUri);
	return HttpsSend(request);
}

bool ListConsoles(const XboxAuthorization &authorization, std::vector<XboxConsoleInfo> &out, std::string &error)
{
	out.clear();
	// The streaming servers list the consoles remote play can reach.
	const HttpsResponse servers = Gssv(authorization.BaseUri(), authorization.gsToken, "GET", "/v6/servers/home?mr=50", {}, "windows");
	if(servers.Ok())
	{
		const json body = json::parse(servers.body, nullptr, false);
		if(body.contains("results") && body["results"].is_array())
		{
			for(const json &item : body["results"])
			{
				XboxConsoleInfo console;
				console.serverId = JsonString(item, "serverId");
				console.name = JsonString(item, "deviceName");
				console.consoleType = JsonString(item, "consoleType");
				console.powerState = JsonString(item, "powerState", "Unknown");
				if(!console.serverId.empty())
					out.push_back(std::move(console));
			}
		}
	}
	else
		LogWarn("xbox", "The streaming servers' console list failed: {}", servers.error.empty() ? "HTTP " + std::to_string(servers.status) : servers.error);

	// Xbox Live's own list: power states, and the consoles where remote play is off.
	if(LoopbackBase(authorization.BaseUri()))
		return servers.Ok();
	HttpsRequest request;
	request.url = kDevicesUrl;
	request.headers = XccsHeaders(authorization.webToken);
	request.timeoutMs = 15000;
	const HttpsResponse devices = HttpsSend(request);
	if(!devices.Ok())
	{
		if(!servers.Ok())
		{
			error = devices.error.empty() ? "HTTP " + std::to_string(devices.status) : devices.error;
			return false;
		}
		return true;
	}
	const json body = json::parse(devices.body, nullptr, false);
	if(!body.contains("result") || !body["result"].is_array())
		return servers.Ok();
	for(const json &item : body["result"])
	{
		const std::string id = JsonString(item, "id");
		if(id.empty())
			continue;
		auto it = std::find_if(out.begin(), out.end(), [&](const XboxConsoleInfo &c) { return c.serverId == id; });
		if(it == out.end())
		{
			XboxConsoleInfo console;
			console.serverId = id;
			console.name = JsonString(item, "name");
			console.consoleType = JsonString(item, "consoleType");
			out.push_back(std::move(console));
			it = std::prev(out.end());
		}
		const std::string power = JsonString(item, "powerState");
		if(!power.empty())
			it->powerState = power;
		if(it->name.empty())
			it->name = JsonString(item, "name");
		it->streamingEnabled = JsonValue<bool>(item, "consoleStreamingEnabled", true) && JsonValue<bool>(item, "remoteManagementEnabled", true);
	}
	return true;
}

bool Command(const std::string &webToken, const std::string &serverId, const char *type, const char *command, std::string &error)
{
	HttpsRequest request;
	request.method = "POST";
	request.url = kCommandsUrl;
	request.headers = XccsHeaders(webToken);
	request.headers.emplace_back("Content-Type", "application/json");
	request.headers.emplace_back("x-xbl-client-name", "XboxApp");
	request.headers.emplace_back("x-xbl-client-type", "UWA");
	request.headers.emplace_back("x-xbl-client-version", "39.39.22001.0");
	request.body = JsonDump({ { "destination", "Xbox" },
			{ "type", type },
			{ "command", command },
			{ "sessionId", NewUuid() },
			{ "sourceId", "com.microsoft.smartglass" },
			{ "parameters", json::array() },
			{ "linkedXboxId", serverId } });
	request.timeoutMs = 15000;
	const HttpsResponse response = HttpsSend(request);
	if(!response.Ok())
	{
		error = response.error.empty() ? "HTTP " + std::to_string(response.status) : response.error;
		return false;
	}
	return true;
}

} // namespace psr::XboxApi
