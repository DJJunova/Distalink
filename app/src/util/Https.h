#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace psr {

/// One HTTPS exchange, blocking (worker threads only). WinHTTP: the system's proxy
/// and certificate store, TLS 1.2 or later, redirections followed but never towards
/// plain HTTP.
struct HttpsRequest
{
	std::string method = "GET";
	std::string url;
	std::vector<std::pair<std::string, std::string>> headers;
	std::string body;
	int timeoutMs = 30000;
	/// The body is kept up to this size (larger: the exchange fails).
	size_t maxBody = 8u * 1024u * 1024u;
	/// Set from another thread to stop a transfer between two reads.
	const std::atomic<bool> *cancel = nullptr;
	/// When set, the body goes there as it arrives instead of being kept (false stops it).
	std::function<bool(const uint8_t *data, size_t size)> sink;
	/// The only status whose body the sink takes (0: any success).
	int sinkStatus = 0;
	/// Plain HTTP to this computer (127.0.0.1) is accepted: test servers only.
	bool allowLoopbackHttp = false;
};

struct HttpsResponse
{
	/// What went wrong with the exchange itself; empty when an answer came (whatever its status).
	std::string error;
	int status = 0;
	std::string body;
	int64_t contentLength = -1;
	bool Ok() const { return error.empty() && status >= 200 && status < 300; }
};

HttpsResponse HttpsSend(const HttpsRequest &request);

/// "a=1&b=x%20y" from pairs (form bodies).
std::string FormEncode(const std::vector<std::pair<std::string, std::string>> &fields);

} // namespace psr
