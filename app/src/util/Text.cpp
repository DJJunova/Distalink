#include "util/Text.h"

#include <atomic>
#include <chrono>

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

} // namespace psr
