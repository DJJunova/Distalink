#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace psr {

/// Language of the messages the host writes itself (errors, notifications).
/// The interface has its own translations; both follow the same setting.
void SetLanguage(std::string_view language);
std::string Language();
bool French();

/// Picks the text for the current language.
inline const char *Tr(const char *french, const char *english)
{
	return French() ? french : english;
}

/// Milliseconds from a clock that never jumps: for durations and timeouts.
int64_t SteadyMs();
/// Milliseconds since the Unix epoch: for dates shown to the user.
int64_t EpochMs();
/// "2026-12-02T05:21:12.6017321Z" in milliseconds since the Unix epoch (0 when it does not read).
int64_t ParseIsoTime(const std::string &text);

} // namespace psr
