#include "util/Text.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>

namespace psr {

namespace {
std::atomic<bool> g_french{ true };
}

void SetLanguage(std::string_view language)
{
	g_french = language != "en";
}

std::string Language()
{
	return g_french ? "fr" : "en";
}

bool French()
{
	return g_french;
}

int64_t SteadyMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

int64_t EpochMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

int64_t ParseIsoTime(const std::string &text)
{
	std::tm parts{};
	if(sscanf_s(text.c_str(), "%d-%d-%dT%d:%d:%d", &parts.tm_year, &parts.tm_mon, &parts.tm_mday, &parts.tm_hour, &parts.tm_min, &parts.tm_sec) != 6)
		return 0;
	parts.tm_year -= 1900;
	parts.tm_mon -= 1;
	const time_t seconds = _mkgmtime(&parts);
	return seconds < 0 ? 0 : static_cast<int64_t>(seconds) * 1000;
}

} // namespace psr
