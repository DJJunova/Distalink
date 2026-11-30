#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace psr {

bool ReadFileText(const std::filesystem::path &file, std::string &out);

enum class FileRead { Ok, Missing, Failed };
/// ReadFileText that tells a file that is not there from one that is there and
/// cannot be read (held by another program, a disk error). The latter is tried a
/// few times over a second before giving up: what cannot be read must never be
/// taken for "nothing saved yet" and written over.
FileRead ReadFileTextChecked(const std::filesystem::path &file, std::string &out);

/// Writes to a temporary file then swaps it in, so a crash or a power cut never
/// leaves a half-written settings file.
bool WriteFileAtomic(const std::filesystem::path &file, std::string_view content);

/// Encrypts with the current Windows user's key (DPAPI). Used for the pairing
/// keys and the PSN tokens: they are useless when copied to another account.
std::string ProtectToBase64(const uint8_t *data, size_t size);
bool UnprotectFromBase64(std::string_view text, std::vector<uint8_t> &out);

} // namespace psr
