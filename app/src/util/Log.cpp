#include "util/Log.h"

#include "util/Strings.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>

namespace psr {

namespace {

constexpr size_t kRingCapacity = 4000;
constexpr uintmax_t kMaxFileBytes = 8u * 1024u * 1024u;

struct LogState
{
	std::mutex mutex;
	std::filesystem::path directory;
	FILE *file = nullptr;
	std::deque<LogLine> ring;
	std::function<void(const LogLine &)> sink;
};

LogState &State()
{
	static LogState state;
	return state;
}

std::atomic<int> g_level{ static_cast<int>(LogLevel::Info) };
// On until the settings say otherwise: what is written before they are read is covered too.
std::atomic<bool> g_sanitize{ true };

int64_t NowMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// ---- what a log line must not give away
//
// The same idea as the reference client's "sanitize logs": addresses, console
// and account identifiers are replaced before a line is stored anywhere, so a
// log can be shared as it is. Written by hand rather than with regular
// expressions: this runs for every line, on whatever thread logs.

bool IsDigit(char c)
{
	return c >= '0' && c <= '9';
}

bool IsHex(char c)
{
	return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool IsAlnum(char c)
{
	return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

char At(std::string_view text, size_t index)
{
	return index < text.size() ? text[index] : '\0';
}

/// "192.168.1.20": four numbers up to 255. Returns the length matched, or 0.
size_t MatchIpv4(std::string_view text, size_t start)
{
	size_t i = start;
	for(int group = 0; group < 4; group++)
	{
		int value = 0;
		size_t digits = 0;
		while(IsDigit(At(text, i)) && digits < 4)
		{
			value = value * 10 + (text[i] - '0');
			i++;
			digits++;
		}
		if(digits == 0 || digits > 3 || value > 255)
			return 0;
		if(group < 3)
		{
			if(At(text, i) != '.')
				return 0;
			i++;
		}
	}
	// Not the beginning of something longer ("1.2.3.4.5", "1.2.3.4x").
	if(IsAlnum(At(text, i)) || (At(text, i) == '.' && IsDigit(At(text, i + 1))))
		return 0;
	return i - start;
}

/// "aa:bb:cc:dd:ee:ff" or "aa-bb-cc-dd-ee-ff".
size_t MatchMac(std::string_view text, size_t start)
{
	const char separator = At(text, start + 2);
	if(separator != ':' && separator != '-')
		return 0;
	size_t i = start;
	for(int group = 0; group < 6; group++)
	{
		if(!IsHex(At(text, i)) || !IsHex(At(text, i + 1)))
			return 0;
		i += 2;
		if(group < 5)
		{
			if(At(text, i) != separator)
				return 0;
			i++;
		}
	}
	return IsAlnum(At(text, i)) ? 0 : i - start;
}

/// "123e4567-e89b-12d3-a456-426614174000"
size_t MatchUuid(std::string_view text, size_t start)
{
	static const int groups[] = { 8, 4, 4, 4, 12 };
	size_t i = start;
	for(size_t group = 0; group < std::size(groups); group++)
	{
		for(int k = 0; k < groups[group]; k++, i++)
		{
			if(!IsHex(At(text, i)))
				return 0;
		}
		if(group + 1 < std::size(groups))
		{
			if(At(text, i) != '-')
				return 0;
			i++;
		}
	}
	return IsAlnum(At(text, i)) ? 0 : i - start;
}

/// An IPv6 address: groups of up to four hex digits between colons, either
/// complete (at least six groups) or shortened with "::". A time of day
/// ("12:34:56") is neither.
size_t MatchIpv6(std::string_view text, size_t start)
{
	size_t i = start;
	size_t group = start; // where the group being read began
	int colons = 0;
	int run = 0;
	bool shortened = false;
	bool anyHex = false;
	while(i < text.size())
	{
		const char c = text[i];
		if(IsHex(c))
		{
			if(++run > 4)
				return 0;
			anyHex = true;
		}
		else if(c == ':')
		{
			if(At(text, i + 1) == ':')
				shortened = true;
			colons++;
			run = 0;
			group = i + 1;
		}
		else
			break;
		i++;
	}
	// "::ffff:192.168.1.20": the last group is the beginning of a dotted address,
	// which belongs to this one.
	if(At(text, i) == '.' && colons >= 2 && group < i)
	{
		const size_t dotted = MatchIpv4(text, group);
		if(dotted != 0 && (shortened || colons >= 6))
			return group + dotted - start;
	}
	if(IsAlnum(At(text, i)) || !anyHex)
		return 0;
	// Without the last colon when it only ends a sentence ("... at fe80::1:").
	if(text[i - 1] == ':' && !(i >= 2 && text[i - 2] == ':'))
	{
		i--;
		colons--;
	}
	if(!((shortened && colons >= 2) || colons >= 5))
		return 0;
	return i - start;
}

/// A long run of hex digits: a console id (its MAC address), a device or session id.
size_t MatchLongHex(std::string_view text, size_t start)
{
	size_t i = start;
	bool letter = false;
	while(IsHex(At(text, i)))
	{
		letter = letter || !IsDigit(text[i]);
		i++;
	}
	// Plain numbers (sizes, timestamps) are not identifiers.
	if(i - start < 12 || !letter || IsAlnum(At(text, i)))
		return 0;
	return i - start;
}

std::string LowerAscii(std::string_view text)
{
	std::string out(text);
	for(char &c : out)
	{
		if(c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	}
	return out;
}

/// "account id: xyz", "duid=xyz"...: the value after such a label goes.
/// lower: the same text in lower case, kept in step.
void RedactLabelled(std::string &text, std::string &lower)
{
	static const char *const labels[] = { "account id", "account_id", "accountid", "online id", "online_id", "onlineid", "duid",
		"session id", "session_id", "sessionid", "regist key", "regist_key", "registkey", "rp-auth", "npsso", "authorization",
		"token" };
	for(const char *label : labels)
	{
		const size_t length = std::strlen(label);
		size_t from = 0;
		for(;;)
		{
			const size_t found = lower.find(label, from);
			if(found == std::string::npos)
				break;
			from = found + length;
			// (also as the end of a longer name: "psnAccountId", "access_token")
			size_t i = found + length;
			// The label can be a quoted key ("accountId":"...").
			if(At(text, i) == '"' || At(text, i) == '\'')
				i++;
			while(At(text, i) == ' ')
				i++;
			if(At(text, i) != ':' && At(text, i) != '=')
				continue;
			i++;
			while(At(text, i) == ' ')
				i++;
			size_t end = i;
			if(At(text, i) == '"' || At(text, i) == '\'')
			{
				// A quoted value: all of it, up to the closing quote.
				const char quote = text[i];
				i++;
				end = i;
				while(end < text.size() && text[end] != quote)
					end++;
			}
			else
			{
				const auto ends = [&text](size_t at) {
					const char c = text[at];
					return c == ' ' || c == ',' || c == ';' || c == '\t' || c == '&' || c == '}' || c == ']' || c == '"' || c == '\'';
				};
				while(end < text.size() && !ends(end))
					end++;
				// "Authorization: Bearer xyz": the word after the scheme is the secret.
				const std::string word = lower.substr(i, end - i);
				if((word == "bearer" || word == "basic") && At(text, end) == ' ')
				{
					end++;
					while(end < text.size() && !ends(end))
						end++;
				}
			}
			if(end == i || text.compare(i, end - i, "<redacted>") == 0)
				continue;
			text.replace(i, end - i, "<redacted>");
			lower = LowerAscii(text);
			from = i;
		}
	}
}

std::string SanitizeLine(std::string_view text)
{
	std::string out;
	out.reserve(text.size());
	size_t i = 0;
	while(i < text.size())
	{
		const char c = text[i];
		const char previous = i > 0 ? text[i - 1] : '\0';
		// Only at the start of a word or number, never inside one.
		const bool start = !IsAlnum(previous) && previous != '.';
		size_t length = 0;
		const char *replacement = nullptr;
		if(start && IsHex(c))
		{
			if(IsDigit(c) && (length = MatchIpv4(text, i)) != 0)
				replacement = "<ip>";
			else if((length = MatchMac(text, i)) != 0)
				replacement = "<mac>";
			else if((length = MatchUuid(text, i)) != 0)
				replacement = "<uuid>";
			else if((length = MatchIpv6(text, i)) != 0)
				replacement = "<ip>";
			else if((length = MatchLongHex(text, i)) != 0)
				replacement = "<id>";
		}
		else if(start && previous != ':' && c == ':' && At(text, i + 1) == ':' && (length = MatchIpv6(text, i)) != 0)
			replacement = "<ip>";
		if(replacement)
		{
			out += replacement;
			i += length;
			continue;
		}
		out.push_back(c);
		i++;
	}

	// The Windows account name inside a path.
	std::string lower = LowerAscii(out);
	for(size_t from = 0;;)
	{
		const size_t found = lower.find("\\users\\", from);
		if(found == std::string::npos)
			break;
		const size_t name = found + 7;
		size_t end = name;
		while(end < out.size() && out[end] != '\\' && out[end] != '/' && out[end] != '"')
			end++;
		from = name;
		if(end > name && end < out.size() && out[end] == '\\' && out.compare(name, end - name, "<user>") != 0)
		{
			out.replace(name, end - name, "<user>");
			lower = LowerAscii(out);
		}
	}

	RedactLabelled(out, lower);
	return out;
}

} // namespace

const char *LogLevelName(LogLevel level)
{
	switch(level)
	{
		case LogLevel::Error:
			return "error";
		case LogLevel::Warning:
			return "warning";
		case LogLevel::Info:
			return "info";
		default:
			return "debug";
	}
}

void Log::Init(const std::filesystem::path &directory)
{
	LogState &state = State();
	std::lock_guard lock(state.mutex);
	state.directory = directory;
	std::error_code ec;
	std::filesystem::create_directories(directory, ec);

	const auto path = directory / L"distalink.log";
	// Keep one previous file so a crash right after start does not erase the evidence.
	if(std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > kMaxFileBytes)
	{
		const auto previous = directory / L"distalink.previous.log";
		std::filesystem::remove(previous, ec);
		std::filesystem::rename(path, previous, ec);
	}
	if(state.file)
		fclose(state.file);
	state.file = _wfsopen(path.c_str(), L"ab", _SH_DENYWR);
}

void Log::Shutdown()
{
	LogState &state = State();
	std::lock_guard lock(state.mutex);
	state.sink = nullptr;
	if(state.file)
	{
		fclose(state.file);
		state.file = nullptr;
	}
}

void Log::SetLevel(LogLevel level)
{
	g_level.store(static_cast<int>(level));
}

LogLevel Log::Level()
{
	return static_cast<LogLevel>(g_level.load());
}

void Log::SetSanitize(bool enabled)
{
	g_sanitize.store(enabled);
}

std::string Log::Sanitized(std::string_view text)
{
	return SanitizeLine(text);
}

void Log::Write(LogLevel level, std::string_view source, std::string_view message)
{
	if(static_cast<int>(level) > g_level.load())
		return;

	LogLine line;
	line.timeMs = NowMs();
	line.level = level;
	line.source.assign(source);
	if(g_sanitize.load(std::memory_order_relaxed))
		line.message = SanitizeLine(message);
	else
		line.message.assign(message);
	while(!line.message.empty() && (line.message.back() == '\n' || line.message.back() == '\r'))
		line.message.pop_back();

	SYSTEMTIME st;
	GetLocalTime(&st);
	char prefix[64];
	std::snprintf(prefix, sizeof(prefix), "%04u-%02u-%02u %02u:%02u:%02u.%03u %c ", st.wYear, st.wMonth, st.wDay, st.wHour,
			st.wMinute, st.wSecond, st.wMilliseconds, "EWID"[static_cast<int>(level)]);

	std::function<void(const LogLine &)> sink;
	{
		LogState &state = State();
		std::lock_guard lock(state.mutex);
		if(state.file)
		{
			std::fputs(prefix, state.file);
			std::fwrite(line.source.data(), 1, line.source.size(), state.file);
			std::fputs(": ", state.file);
			std::fwrite(line.message.data(), 1, line.message.size(), state.file);
			std::fputc('\n', state.file);
			// Errors and warnings must survive a crash.
			if(level <= LogLevel::Warning)
				std::fflush(state.file);
		}
		state.ring.push_back(line);
		if(state.ring.size() > kRingCapacity)
			state.ring.pop_front();
		sink = state.sink;
	}

#ifdef _DEBUG
	OutputDebugStringW(Widen(std::string(prefix) + line.source + ": " + line.message + "\n").c_str());
#endif

	if(sink)
		sink(line);
}

std::vector<LogLine> Log::Tail(size_t count)
{
	LogState &state = State();
	std::lock_guard lock(state.mutex);
	if(state.file)
		std::fflush(state.file);
	const size_t n = count < state.ring.size() ? count : state.ring.size();
	return std::vector<LogLine>(state.ring.end() - static_cast<std::ptrdiff_t>(n), state.ring.end());
}

void Log::SetSink(std::function<void(const LogLine &)> sink)
{
	LogState &state = State();
	std::lock_guard lock(state.mutex);
	state.sink = std::move(sink);
}

std::filesystem::path Log::Directory()
{
	LogState &state = State();
	std::lock_guard lock(state.mutex);
	return state.directory;
}

std::string HresultText(long hr)
{
	wchar_t *buffer = nullptr;
	DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
			static_cast<DWORD>(hr), MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), reinterpret_cast<wchar_t *>(&buffer), 0, nullptr);
	std::string text = std::format("0x{:08X}", static_cast<unsigned long>(hr));
	if(length && buffer)
	{
		std::wstring message(buffer, length);
		while(!message.empty() && (message.back() == L'\n' || message.back() == L'\r' || message.back() == L' '))
			message.pop_back();
		text += " (" + Narrow(message) + ")";
	}
	if(buffer)
		LocalFree(buffer);
	return text;
}

} // namespace psr
