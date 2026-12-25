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

// Until version 0.2 the program was called PSRemote and kept its folders under
// that name. The first start under the new name takes them over, so settings,
// paired consoles, the PSN sign-in and captures survive the rename. A move is
// tried first (same drive, instant); if a file is in use, the content is copied
// and the old folder stays where it was.
void TakeOverOldFolder(const std::filesystem::path &parent, const wchar_t *oldName, const wchar_t *newName)
{
	if(parent.empty())
		return;
	std::error_code ec;
	const std::filesystem::path oldDir = parent / oldName;
	const std::filesystem::path newDir = parent / newName;
	if(!std::filesystem::is_directory(oldDir, ec) || std::filesystem::exists(newDir, ec))
		return;
	std::filesystem::rename(oldDir, newDir, ec);
	if(ec)
		std::filesystem::copy(oldDir, newDir, std::filesystem::copy_options::recursive, ec);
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
	// DISTALINK_DATA_DIR: everything in one folder of the caller's choice (tests).
	const std::wstring dataOverride = EnvVar(L"DISTALINK_DATA_DIR");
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
		TakeOverOldFolder(KnownFolder(FOLDERID_RoamingAppData), L"PSRemote", L"Distalink");
		TakeOverOldFolder(KnownFolder(FOLDERID_LocalAppData), L"PSRemote", L"Distalink");
		TakeOverOldFolder(KnownFolder(FOLDERID_Pictures), L"PSRemote", L"Distalink");
		state.configDir = KnownFolder(FOLDERID_RoamingAppData) / L"Distalink";
		state.localDir = KnownFolder(FOLDERID_LocalAppData) / L"Distalink";
	}
	std::filesystem::create_directories(state.configDir, ec);
	std::filesystem::create_directories(state.localDir, ec);

	std::wstring override = EnvVar(L"DISTALINK_UI_DIR");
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
	// (a test run keeps its captures with the rest of its data, out of the user's pictures)
	if(DataOverridden())
		return State().localDir / L"captures";
	std::filesystem::path pictures = KnownFolder(FOLDERID_Pictures);
	if(pictures.empty())
		pictures = State().configDir;
	return pictures / L"Distalink";
}

bool Paths::Portable()
{
	return State().portable;
}

bool Paths::DataOverridden()
{
	return !EnvVar(L"DISTALINK_DATA_DIR").empty();
}

} // namespace psr
