#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace psr {

std::wstring Widen(std::string_view utf8);
std::string Narrow(std::wstring_view wide);

std::string HexEncode(const uint8_t *data, size_t size);
bool HexDecode(std::string_view text, std::vector<uint8_t> &out);

std::string Base64Encode(const uint8_t *data, size_t size);
bool Base64Decode(std::string_view text, std::vector<uint8_t> &out);

/// Percent-encodes everything except unreserved characters (RFC 3986).
std::string UrlEncode(std::string_view text);

std::string Trim(std::string_view text);
/// At most `count` characters of a UTF-8 text, never cut in the middle of one.
std::string TruncateUtf8(std::string_view text, size_t count);
std::string ToLower(std::string_view text);
bool StartsWith(std::string_view text, std::string_view prefix);

} // namespace psr
