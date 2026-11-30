#include "util/Strings.h"

#include <windows.h>
#include <wincrypt.h>

#include <algorithm>
#include <cctype>

namespace psr {

std::wstring Widen(std::string_view utf8)
{
	if(utf8.empty())
		return {};
	int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
	if(size <= 0)
		return {};
	std::wstring out(static_cast<size_t>(size), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), size);
	return out;
}

std::string Narrow(std::wstring_view wide)
{
	if(wide.empty())
		return {};
	int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
	if(size <= 0)
		return {};
	std::string out(static_cast<size_t>(size), '\0');
	WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), size, nullptr, nullptr);
	return out;
}

std::string HexEncode(const uint8_t *data, size_t size)
{
	static const char digits[] = "0123456789abcdef";
	std::string out;
	out.reserve(size * 2);
	for(size_t i = 0; i < size; i++)
	{
		out.push_back(digits[data[i] >> 4]);
		out.push_back(digits[data[i] & 0xf]);
	}
	return out;
}

static int HexValue(char c)
{
	if(c >= '0' && c <= '9')
		return c - '0';
	if(c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if(c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

bool HexDecode(std::string_view text, std::vector<uint8_t> &out)
{
	out.clear();
	if(text.size() % 2 != 0)
		return false;
	out.reserve(text.size() / 2);
	for(size_t i = 0; i < text.size(); i += 2)
	{
		int hi = HexValue(text[i]);
		int lo = HexValue(text[i + 1]);
		if(hi < 0 || lo < 0)
		{
			out.clear();
			return false;
		}
		out.push_back(static_cast<uint8_t>((hi << 4) | lo));
	}
	return true;
}

std::string Base64Encode(const uint8_t *data, size_t size)
{
	if(!size)
		return {};
	DWORD chars = 0;
	const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
	if(!CryptBinaryToStringA(data, static_cast<DWORD>(size), flags, nullptr, &chars))
		return {};
	std::string out(chars, '\0');
	if(!CryptBinaryToStringA(data, static_cast<DWORD>(size), flags, out.data(), &chars))
		return {};
	out.resize(chars);
	return out;
}

bool Base64Decode(std::string_view text, std::vector<uint8_t> &out)
{
	out.clear();
	if(text.empty())
		return true;
	DWORD bytes = 0;
	if(!CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr))
		return false;
	out.resize(bytes);
	if(!CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, out.data(), &bytes, nullptr, nullptr))
	{
		out.clear();
		return false;
	}
	out.resize(bytes);
	return true;
}

std::string UrlEncode(std::string_view text)
{
	static const char digits[] = "0123456789ABCDEF";
	std::string out;
	out.reserve(text.size() * 3);
	for(unsigned char c : text)
	{
		if(std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
			out.push_back(static_cast<char>(c));
		else
		{
			out.push_back('%');
			out.push_back(digits[c >> 4]);
			out.push_back(digits[c & 0xf]);
		}
	}
	return out;
}

std::string Trim(std::string_view text)
{
	size_t begin = 0;
	size_t end = text.size();
	while(begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
		begin++;
	while(end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
		end--;
	return std::string(text.substr(begin, end - begin));
}

std::string TruncateUtf8(std::string_view text, size_t count)
{
	size_t end = 0;
	for(size_t characters = 0; end < text.size() && characters < count; characters++)
	{
		end++;
		// (bytes 10xxxxxx continue the character begun before them)
		while(end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
			end++;
	}
	return std::string(text.substr(0, end));
}

std::string ToLower(std::string_view text)
{
	std::string out(text);
	std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return out;
}

bool StartsWith(std::string_view text, std::string_view prefix)
{
	return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

} // namespace psr
