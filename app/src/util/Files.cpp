#include "util/Files.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <windows.h>
#include <wincrypt.h>

#include <algorithm>
#include <cstdio>

namespace psr {

bool ReadFileText(const std::filesystem::path &file, std::string &out)
{
	out.clear();
	FILE *handle = _wfsopen(file.c_str(), L"rb", _SH_DENYNO);
	if(!handle)
		return false;
	char buffer[16384];
	size_t read;
	while((read = std::fread(buffer, 1, sizeof(buffer), handle)) > 0)
		out.append(buffer, read);
	const bool failed = std::ferror(handle) != 0;
	std::fclose(handle);
	if(failed)
	{
		// Half a file is not the file.
		out.clear();
		return false;
	}
	// Tolerate a UTF-8 byte order mark written by an editor.
	if(out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF && static_cast<unsigned char>(out[1]) == 0xBB
			&& static_cast<unsigned char>(out[2]) == 0xBF)
		out.erase(0, 3);
	return true;
}

FileRead ReadFileTextChecked(const std::filesystem::path &file, std::string &out)
{
	for(int attempt = 0; attempt < 6; attempt++)
	{
		if(attempt > 0)
			Sleep(180);
		if(ReadFileText(file, out))
			return FileRead::Ok;
		if(GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			const DWORD error = GetLastError();
			if(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
				return FileRead::Missing;
		}
	}
	return FileRead::Failed;
}

bool WriteFileAtomic(const std::filesystem::path &file, std::string_view content)
{
	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);

	std::filesystem::path temporary = file;
	temporary += L".tmp";
	HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if(handle == INVALID_HANDLE_VALUE)
	{
		LogError("files", "Cannot create {}: {}", Narrow(temporary.wstring()), GetLastError());
		return false;
	}
	bool ok = true;
	size_t offset = 0;
	while(ok && offset < content.size())
	{
		DWORD written = 0;
		const DWORD chunk = static_cast<DWORD>(std::min<size_t>(content.size() - offset, 1u << 20));
		ok = WriteFile(handle, content.data() + offset, chunk, &written, nullptr) && written == chunk;
		offset += written;
	}
	if(ok)
		ok = FlushFileBuffers(handle) != FALSE;
	CloseHandle(handle);
	if(!ok)
	{
		DeleteFileW(temporary.c_str());
		return false;
	}
	if(!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
	{
		LogError("files", "Cannot replace {}: {}", Narrow(file.wstring()), GetLastError());
		DeleteFileW(temporary.c_str());
		return false;
	}
	return true;
}

std::string ProtectToBase64(const uint8_t *data, size_t size)
{
	DATA_BLOB input{ static_cast<DWORD>(size), const_cast<BYTE *>(data) };
	DATA_BLOB output{};
	if(!CryptProtectData(&input, L"Distalink", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
		return {};
	std::string text = Base64Encode(output.pbData, output.cbData);
	LocalFree(output.pbData);
	return text;
}

bool UnprotectFromBase64(std::string_view text, std::vector<uint8_t> &out)
{
	out.clear();
	std::vector<uint8_t> encrypted;
	if(!Base64Decode(text, encrypted) || encrypted.empty())
		return false;
	DATA_BLOB input{ static_cast<DWORD>(encrypted.size()), encrypted.data() };
	DATA_BLOB output{};
	if(!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
		return false;
	out.assign(output.pbData, output.pbData + output.cbData);
	SecureZeroMemory(output.pbData, output.cbData);
	LocalFree(output.pbData);
	return true;
}

} // namespace psr
