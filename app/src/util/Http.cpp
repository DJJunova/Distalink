#include "util/Http.h"

#include "psr_core.h"

namespace psr {

HttpResult HttpRequest(const std::string &method, const std::string &url, const std::vector<std::string> &headers, const std::string &body,
		int timeoutMs)
{
	std::vector<const char *> lines;
	lines.reserve(headers.size());
	for(const auto &header : headers)
		lines.push_back(header.c_str());

	HttpResult result;
	psr_http_response response{};
	const int code = psr_http_request(method.c_str(), url.c_str(), lines.empty() ? nullptr : lines.data(), lines.size(),
			body.empty() ? nullptr : body.data(), body.size(), timeoutMs, &response);
	result.ok = code == 0;
	result.status = response.status;
	if(response.body && response.body_size > 0)
		result.body.assign(response.body, response.body_size);
	response.error[sizeof(response.error) - 1] = '\0';
	result.error = response.error;
	psr_http_response_free(&response);
	return result;
}

} // namespace psr
