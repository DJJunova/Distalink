#pragma once

#include <filesystem>

namespace psr {

/// Where the application keeps its files. Call Init once at startup.
///
/// Normal install: settings in %APPDATA%\Distalink, logs and caches in
/// %LOCALAPPDATA%\Distalink. Portable mode (a file named "portable.txt" next to
/// the executable): everything in <exe folder>\data.
class Paths
{
public:
	static void Init();

	static const std::filesystem::path &ExeDir();
	/// settings.json, consoles.json, profiles.json
	static const std::filesystem::path &ConfigDir();
	/// logs, WebView2 profile, crash dumps
	static const std::filesystem::path &LocalDir();
	/// The web interface (index.html). Overridable with DISTALINK_UI_DIR.
	static const std::filesystem::path &UiDir();
	/// Default folder for screenshots and recordings: Pictures\Distalink.
	static std::filesystem::path DefaultCapturesDir();
	static bool Portable();
	/// DISTALINK_DATA_DIR is set: a test run with data of its own.
	static bool DataOverridden();
};

} // namespace psr
