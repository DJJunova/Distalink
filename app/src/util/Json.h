#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

namespace psr {

using json = nlohmann::json;

/// Typed read with a fallback: never throws on a missing key or a wrong type.
template <typename T>
T JsonValue(const json &object, std::string_view key, T fallback)
{
	if(!object.is_object())
		return fallback;
	auto it = object.find(key);
	if(it == object.end() || it->is_null())
		return fallback;
	try
	{
		return it->get<T>();
	}
	catch(const json::exception &)
	{
		return fallback;
	}
}

inline std::string JsonString(const json &object, std::string_view key, std::string fallback = {})
{
	return JsonValue<std::string>(object, key, std::move(fallback));
}

/// Compact text that is always valid UTF-8 (invalid bytes are replaced).
inline std::string JsonDump(const json &value)
{
	return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

} // namespace psr
