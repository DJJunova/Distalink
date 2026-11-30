#pragma once

#include <string>
#include <vector>

namespace psr {

struct HttpResult
{
	/// A response was received (whatever its status).
	bool ok = false;
	long status = 0;
	std::string body;
	std::string error;
};

/// Blocking HTTPS request through the protocol library's client (system
/// certificate store). Call it from a worker thread. headers are complete
/// "Name: value" lines.
HttpResult HttpRequest(const std::string &method, const std::string &url, const std::vector<std::string> &headers,
		const std::string &body = {}, int timeoutMs = 15000);

} // namespace psr
