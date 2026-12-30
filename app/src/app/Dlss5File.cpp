#include "app/Dlss5File.h"

#include <windows.h>

#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <cctype>
#include <format>
#include <string_view>
#include <system_error>
#include <vector>

namespace psr {

namespace {

/// What the library says it is.
constexpr const wchar_t *kProduct = L"NVIDIA DLSSNR";
/// The first one games were released with (what went round before was a trial version, twice as
/// slow, that NVIDIA never meant to give).
constexpr Dlss5Version kOldest = { 310, 9, 0, 0 };

/// The file is signed, as it is now, by a certificate Windows trusts in NVIDIA's name.
bool SignedByNvidia(const std::filesystem::path &file)
{
	WINTRUST_FILE_INFO info{};
	info.cbStruct = sizeof(info);
	info.pcwszFilePath = file.c_str();
	GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
	WINTRUST_DATA data{};
	data.cbStruct = sizeof(data);
	data.dwUIChoice = WTD_UI_NONE;
	// (nothing is asked of the network: a PC without the internet can use the file too)
	data.fdwRevocationChecks = WTD_REVOKE_NONE;
	data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
	data.dwUnionChoice = WTD_CHOICE_FILE;
	data.pFile = &info;
	data.dwStateAction = WTD_STATEACTION_VERIFY;
	const LONG result = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
	bool nvidia = false;
	if(result == ERROR_SUCCESS)
	{
		CRYPT_PROVIDER_DATA *provider = WTHelperProvDataFromStateData(data.hWVTStateData);
		CRYPT_PROVIDER_SGNR *signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
		CRYPT_PROVIDER_CERT *certificate = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
		if(certificate && certificate->pCert)
		{
			char organisation[] = szOID_ORGANIZATION_NAME;
			wchar_t name[128] = {};
			CertGetNameStringW(certificate->pCert, CERT_NAME_ATTR_TYPE, 0, organisation, name, static_cast<DWORD>(std::size(name)));
			nvidia = std::wstring_view(name) == L"NVIDIA Corporation";
		}
	}
	data.dwStateAction = WTD_STATEACTION_CLOSE;
	WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
	return nvidia;
}

/// What a library says of itself: its product's name and its version.
bool ReadIdentity(const std::filesystem::path &file, std::wstring &product, Dlss5Version &version)
{
	DWORD ignored = 0;
	const DWORD size = GetFileVersionInfoSizeW(file.c_str(), &ignored);
	if(size == 0)
		return false;
	std::vector<uint8_t> data(size);
	if(!GetFileVersionInfoW(file.c_str(), 0, size, data.data()))
		return false;
	VS_FIXEDFILEINFO *fixed = nullptr;
	UINT length = 0;
	if(!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void **>(&fixed), &length) || !fixed || length < sizeof(*fixed))
		return false;
	version = { HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS), HIWORD(fixed->dwFileVersionLS), LOWORD(fixed->dwFileVersionLS) };
	struct Language
	{
		WORD language;
		WORD codePage;
	};
	Language *languages = nullptr;
	if(!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void **>(&languages), &length))
		return false;
	for(UINT i = 0; i < length / sizeof(Language); i++)
	{
		const std::wstring name = std::format(L"\\StringFileInfo\\{:04x}{:04x}\\ProductName", languages[i].language, languages[i].codePage);
		wchar_t *text = nullptr;
		UINT characters = 0;
		if(VerQueryValueW(data.data(), name.c_str(), reinterpret_cast<void **>(&text), &characters) && text && characters > 0)
		{
			product.assign(text);
			return true;
		}
	}
	return false;
}

} // namespace

Dlss5Version ParseDlss5Version(const std::string &text)
{
	Dlss5Version version{};
	size_t at = 0;
	for(size_t part = 0; part < version.size(); part++)
	{
		int number = 0, digits = 0;
		while(at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])) && digits < 6)
		{
			number = number * 10 + (text[at++] - '0');
			digits++;
		}
		const bool last = part + 1 == version.size();
		if(digits == 0 || (last ? at != text.size() : at >= text.size() || text[at++] != '.'))
			return {};
		version[part] = number;
	}
	return version;
}

std::string Dlss5VersionText(const Dlss5Version &version)
{
	return std::format("{}.{}.{}.{}", version[0], version[1], version[2], version[3]);
}

bool Dlss5RunsOn(const std::string &cardName)
{
	if(cardName.find("Blackwell") != std::string::npos)
		return true; // "RTX PRO 6000 Blackwell"
	const size_t rtx = cardName.find("RTX");
	if(cardName.find("GeForce") == std::string::npos || rtx == std::string::npos)
		return false;
	// "GeForce RTX 5080", "GeForce RTX 5070 Ti Laptop GPU": the series is the number's thousands.
	size_t at = rtx + 3;
	while(at < cardName.size() && !std::isdigit(static_cast<unsigned char>(cardName[at])))
		at++;
	int number = 0, digits = 0;
	while(at < cardName.size() && std::isdigit(static_cast<unsigned char>(cardName[at])) && digits < 6)
	{
		number = number * 10 + (cardName[at++] - '0');
		digits++;
	}
	return digits == 4 && number >= 5000;
}

Dlss5File CheckDlss5File(const std::filesystem::path &file)
{
	Dlss5File found;
	std::error_code ec;
	if(!std::filesystem::is_regular_file(file, ec))
	{
		found.error = "missing";
		return found;
	}
	// (what it says of itself first: it costs nothing, and says more about the wrong file)
	std::wstring product;
	if(!ReadIdentity(file, product, found.version) || product != kProduct)
		found.error = "other";
	else if(!SignedByNvidia(file))
		found.error = "signature";
	else if(found.version < kOldest)
		found.error = "old";
	return found;
}

} // namespace psr
