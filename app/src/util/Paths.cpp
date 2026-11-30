#include "util/Paths.h"

#include <windows.h>
#include <shlobj.h>

#include <string>

namespace psr {

namespace {

struct PathState
{
	std::filesystem::path exeDir;
	std::filesystem::path configDir;
	std::filesystem::path localDir;
	std::filesystem::path uiDir;
	bool portable = false;
};

PathState &State()
{
	static PathState state;
	return state;
}

std::filesystem::path KnownFolder(REFKNOWNFOLDERID id)
{
	PWSTR raw = nullptr;
	std::filesystem::path result;
	if(SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &raw)) && raw)
		result = raw;
	if(raw)
		CoTaskMemFree(raw);
	return result;
}

std::wstring EnvVar(const wchar_t *name)
{
	wchar_t buffer[32768];
	DWORD length = GetEnvironmentVariableW(name, buffer, static_cast<DWORD>(std::size(buffer)));
	if(length == 0 || length >= std::size(buffer))
		return {};
	return std::wstring(buffer, length);
}

} // namespace

void Paths::Init()
{
	PathState &state = State();

	wchar_t module[32768];
	DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
	state.exeDir = std::filesystem::path(std::wstring(module, length)).parent_path();

	std::error_code ec;
	state.portable = std::filesystem::exists(state.exeDir / L"portable.txt", ec);
	// PSREMOTE_DATA_DIR: everything in one folder of the caller's choice (tests).
	const std::wstring dataOverride = EnvVar(L"PSREMOTE_DATA_DIR");
	if(!dataOverride.empty())
	{
		state.configDir = std::filesystem::path(dataOverride);
		state.localDir = std::filesystem::path(dataOverride) / L"local";
	}
	else if(state.portable)
	{
		state.configDir = state.exeDir / L"data";
		state.localDir = state.exeDir / L"data" / L"local";
	}
	else
	{
		state.configDir = KnownFolder(FOLDERID_RoamingAppData) / L"PSRemote";
		state.localDir = KnownFolder(FOLDERID_LocalAppData) / L"PSRemote";
	}
	std::filesystem::create_directories(state.configDir, ec);
	std::filesystem::create_directories(state.localDir, ec);

	std::wstring override = EnvVar(L"PSREMOTE_UI_DIR");
	if(!override.empty() && std::filesystem::exists(std::filesystem::path(override) / L"index.html", ec))
		state.uiDir = override;
	else
		state.uiDir = state.exeDir / L"ui";
}

const std::filesystem::path &Paths::ExeDir()
{
	return State().exeDir;
}

const std::filesystem::path &Paths::ConfigDir()
{
	return State().configDir;
}

const std::filesystem::path &Paths::LocalDir()
{
	return State().localDir;
}

const std::filesystem::path &Paths::UiDir()
{
	return State().uiDir;
}

std::filesystem::path Paths::DefaultCapturesDir()
{
	std::filesystem::path pictures = KnownFolder(FOLDERID_Pictures);
	if(pictures.empty())
		pictures = State().configDir;
	return pictures / L"PSRemote";
}

bool Paths::Portable()
{
	return State().portable;
}

} // namespace psr
