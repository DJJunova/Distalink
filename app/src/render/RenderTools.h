#pragma once

#include <windows.h>

#include <dxgiformat.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

/// What the files of the renderer share: its clock, its two picture formats, and the
/// environment variables of test runs.
namespace psr {

/// The picture's two precisions, both 32 bits per pixel: 8 bits per colour, or
/// 10 (four times finer steps, what an HDR10 picture needs and what spares an
/// SDR one a rounding after each stage).
constexpr DXGI_FORMAT kNarrowFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr DXGI_FORMAT kWideFormat = DXGI_FORMAT_R10G10B10A2_UNORM;

/// A reading of the system's performance counter, in microseconds.
inline int64_t CounterToUs(int64_t counter)
{
	static LARGE_INTEGER frequency = [] {
		LARGE_INTEGER value;
		QueryPerformanceFrequency(&value);
		return value;
	}();
	return (counter / frequency.QuadPart) * 1000000 + (counter % frequency.QuadPart) * 1000000 / frequency.QuadPart;
}

inline int64_t NowUs()
{
	LARGE_INTEGER counter;
	QueryPerformanceCounter(&counter);
	return CounterToUs(counter.QuadPart);
}

/// The same reading with its fraction of a microsecond (the refreshes of a display
/// are told apart over hundreds of them).
inline double CounterToExactUs(int64_t counter)
{
	static const double perTick = [] {
		LARGE_INTEGER value;
		QueryPerformanceFrequency(&value);
		return 1.0e6 / static_cast<double>(value.QuadPart);
	}();
	return static_cast<double>(counter) * perTick;
}

/// Development aid (DISTALINK_CADENCE=log): the display thread says in the log
/// what it takes each picture for, and which presentations held it for long.
inline bool TraceOn()
{
	static const bool on = [] {
		char text[16];
		size_t length = 0;
		return getenv_s(&length, text, sizeof(text), "DISTALINK_CADENCE") == 0 && length > 0 && std::string_view(text) == "log";
	}();
	return on;
}

/// Development aid (DISTALINK_PACE="name=value;name=value"): another tuning of the
/// display pacing for a test run.
inline double PaceOption(std::string_view name, double fallback)
{
	static const std::string text = [] {
		char buffer[256];
		size_t length = 0;
		if(getenv_s(&length, buffer, sizeof(buffer), "DISTALINK_PACE") != 0 || length == 0)
			return std::string();
		return std::string(buffer);
	}();
	size_t at = 0;
	while(at < text.size())
	{
		size_t end = text.find(';', at);
		if(end == std::string::npos)
			end = text.size();
		const std::string_view item(text.data() + at, end - at);
		const size_t equals = item.find('=');
		if(equals != std::string_view::npos && item.substr(0, equals) == name)
			return std::atof(std::string(item.substr(equals + 1)).c_str());
		at = end + 1;
	}
	return fallback;
}

} // namespace psr
