#pragma once

#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace psr {

enum class LogLevel { Error = 0, Warning = 1, Info = 2, Debug = 3 };

struct LogLine
{
	int64_t timeMs = 0; // Unix epoch, milliseconds
	LogLevel level = LogLevel::Info;
	std::string source;
	std::string message;
};

/// Process-wide log: a file in the data folder plus a ring of recent lines for
/// the interface. Safe to call from any thread.
class Log
{
public:
	static void Init(const std::filesystem::path &directory);
	static void Shutdown();
	/// Writes what is still held in memory to the file (lines of the Debug level
	/// are kept for up to a second; every other line is on disk when Write returns).
	static void Flush();
	/// A crash (an unhandled exception, std::terminate) leaves a last line saying
	/// what happened before Windows ends the program.
	static void InstallCrashHandler();
	static void SetLevel(LogLevel level);
	static LogLevel Level();
	/// true (the default): addresses, console and account identifiers and the
	/// Windows account name are replaced in every line before it is stored.
	static void SetSanitize(bool enabled);
	/// What SetSanitize(true) makes of a line (also for texts logged elsewhere).
	static std::string Sanitized(std::string_view text);
	static void Write(LogLevel level, std::string_view source, std::string_view message);
	static std::vector<LogLine> Tail(size_t count);
	/// Called for every accepted line, on the thread that logged. Keep it cheap.
	static void SetSink(std::function<void(const LogLine &)> sink);
	static std::filesystem::path Directory();
};

const char *LogLevelName(LogLevel level);

template <typename... Args>
void LogError(std::string_view source, std::format_string<Args...> fmt, Args &&...args)
{
	Log::Write(LogLevel::Error, source, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void LogWarn(std::string_view source, std::format_string<Args...> fmt, Args &&...args)
{
	Log::Write(LogLevel::Warning, source, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void LogInfo(std::string_view source, std::format_string<Args...> fmt, Args &&...args)
{
	Log::Write(LogLevel::Info, source, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void LogDebug(std::string_view source, std::format_string<Args...> fmt, Args &&...args)
{
	if(Log::Level() >= LogLevel::Debug)
		Log::Write(LogLevel::Debug, source, std::format(fmt, std::forward<Args>(args)...));
}

/// "0x80070005 (Access is denied.)"
std::string HresultText(long hr);

} // namespace psr
