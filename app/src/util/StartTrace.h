#pragma once

#include "util/Log.h"

#include <windows.h>

#include <cstdint>
#include <cstdlib>

namespace psr {

/// Development aid (DISTALINK_START=1): the start of the application step by step, each with the
/// time since Windows created the process. Any thread; costs nothing when it is not asked for.
inline bool StartTraceOn()
{
	static const bool on = [] {
		char text[8];
		size_t length = 0;
		return getenv_s(&length, text, sizeof(text), "DISTALINK_START") == 0 && length > 0 && text[0] == '1';
	}();
	return on;
}

/// The same for a step whose time is known (milliseconds since 1970).
inline void StartTraceAt(double epochMs, const char *step)
{
	if(!StartTraceOn())
		return;
	FILETIME created{}, ended{}, kernel{}, user{};
	GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user);
	const int64_t ticks = (static_cast<int64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
	LogInfo("start", "{:7.1f} ms  {}", epochMs - static_cast<double>(ticks - 116444736000000000) / 10000.0, step);
}

inline void StartTrace(const char *step)
{
	if(!StartTraceOn())
		return;
	FILETIME now{};
	GetSystemTimePreciseAsFileTime(&now);
	const int64_t ticks = (static_cast<int64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
	StartTraceAt(static_cast<double>(ticks - 116444736000000000) / 10000.0, step);
}

} // namespace psr
