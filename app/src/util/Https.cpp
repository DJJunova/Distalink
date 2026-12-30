#include "util/Https.h"

#include "util/Strings.h"

#include <windows.h>
#include <winhttp.h>

#include <array>
#include <format>

namespace psr {

namespace {

class InternetHandle
{
public:
	explicit InternetHandle(HINTERNET handle = nullptr) : handle_(handle) {}
	~InternetHandle()
	{
		if(handle_)
			WinHttpCloseHandle(handle_);
	}
	InternetHandle(const InternetHandle &) = delete;
	InternetHandle &operator=(const InternetHandle &) = delete;
	HINTERNET Get() const { return handle_; }
	explicit operator bool() const { return handle_ != nullptr; }

private:
	HINTERNET handle_;
};

std::string WinError(const char *what)
{
	return std::format("{} failed ({})", what, GetLastError());
}

} // namespace

HttpsResponse HttpsSend(const HttpsRequest &request)
{
	HttpsResponse response;
	const std::wstring url = Widen(request.url);
	std::array<wchar_t, 256> host{};
	std::array<wchar_t, 8192> path{};
	std::array<wchar_t, 8192> extra{};
	URL_COMPONENTS parts{};
	parts.dwStructSize = sizeof(parts);
	parts.lpszHostName = host.data();
	parts.dwHostNameLength = static_cast<DWORD>(host.size());
	parts.lpszUrlPath = path.data();
	parts.dwUrlPathLength = static_cast<DWORD>(path.size());
	parts.lpszExtraInfo = extra.data();
	parts.dwExtraInfoLength = static_cast<DWORD>(extra.size());
	if(!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
	{
		response.error = "bad address";
		return response;
	}
	const std::wstring hostName(host.data(), parts.dwHostNameLength);
	const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
	if(!secure && !(request.allowLoopbackHttp && hostName == L"127.0.0.1"))
	{
		response.error = "not an https address";
		return response;
	}
	const std::wstring target = std::wstring(path.data(), parts.dwUrlPathLength) + std::wstring(extra.data(), parts.dwExtraInfoLength);

	InternetHandle session(WinHttpOpen(L"Distalink", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
	if(!session)
	{
		response.error = WinError("WinHttpOpen");
		return response;
	}
	const int timeout = request.timeoutMs > 0 ? request.timeoutMs : 30000;
	WinHttpSetTimeouts(session.Get(), std::min(timeout, 15000), std::min(timeout, 15000), timeout, timeout);
	DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
	DWORD withTls13 = protocols | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
	if(!WinHttpSetOption(session.Get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &withTls13, sizeof(withTls13)))
#endif
		WinHttpSetOption(session.Get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));

	InternetHandle connection(WinHttpConnect(session.Get(), hostName.c_str(), parts.nPort, 0));
	if(!connection)
	{
		response.error = WinError("WinHttpConnect");
		return response;
	}
	InternetHandle handle(WinHttpOpenRequest(connection.Get(), Widen(request.method).c_str(), target.c_str(), nullptr, WINHTTP_NO_REFERER,
			WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0));
	if(!handle)
	{
		response.error = WinError("WinHttpOpenRequest");
		return response;
	}
	DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
	WinHttpSetOption(handle.Get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));

	std::wstring headers;
	for(const auto &[name, value] : request.headers)
		headers += Widen(name) + L": " + Widen(value) + L"\r\n";
	const wchar_t *headerText = headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str();
	const DWORD headerLength = headers.empty() ? 0 : static_cast<DWORD>(-1L);
	void *body = request.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(request.body.data());
	const DWORD bodySize = static_cast<DWORD>(request.body.size());
	if(!WinHttpSendRequest(handle.Get(), headerText, headerLength, body, bodySize, bodySize, 0))
	{
		response.error = WinError("WinHttpSendRequest");
		return response;
	}
	if(!WinHttpReceiveResponse(handle.Get(), nullptr))
	{
		response.error = WinError("WinHttpReceiveResponse");
		return response;
	}
	DWORD code = 0;
	DWORD size = sizeof(code);
	WinHttpQueryHeaders(handle.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size,
			WINHTTP_NO_HEADER_INDEX);
	response.status = static_cast<int>(code);
	std::array<wchar_t, 32> lengthText{};
	DWORD lengthSize = static_cast<DWORD>(lengthText.size() * sizeof(wchar_t));
	if(WinHttpQueryHeaders(handle.Get(), WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lengthText.data(), &lengthSize,
			   WINHTTP_NO_HEADER_INDEX))
		response.contentLength = _wtoi64(lengthText.data());

	// A streamed body is only wanted from a successful answer; an error's body is kept.
	const bool streamed = request.sink && (request.sinkStatus != 0 ? response.status == request.sinkStatus : response.status >= 200 && response.status < 300);
	std::vector<uint8_t> buffer(64 * 1024);
	for(;;)
	{
		if(request.cancel && request.cancel->load())
		{
			response.error = "cancelled";
			return response;
		}
		DWORD read = 0;
		if(!WinHttpReadData(handle.Get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read))
		{
			response.error = WinError("WinHttpReadData");
			return response;
		}
		if(read == 0)
			return response;
		if(streamed)
		{
			if(!request.sink(buffer.data(), read))
			{
				response.error = "the data could not be written";
				return response;
			}
		}
		else
		{
			if(response.body.size() + read > request.maxBody)
			{
				response.error = "answer too large";
				return response;
			}
			response.body.append(reinterpret_cast<const char *>(buffer.data()), read);
		}
	}
}

std::string FormEncode(const std::vector<std::pair<std::string, std::string>> &fields)
{
	std::string out;
	for(const auto &[name, value] : fields)
	{
		if(!out.empty())
			out += '&';
		out += UrlEncode(name) + '=' + UrlEncode(value);
	}
	return out;
}

} // namespace psr
