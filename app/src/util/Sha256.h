#pragma once

#include <windows.h>

#include <bcrypt.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace psr {

/// SHA-256 as data comes in, by the system's own library.
class Sha256
{
public:
	Sha256();
	~Sha256();
	Sha256(const Sha256 &) = delete;
	Sha256 &operator=(const Sha256 &) = delete;

	bool Ok() const { return hash_ != nullptr; }
	void Add(const uint8_t *data, size_t size);
	/// The digest of what was added, in lower-case hexadecimal (empty: it failed). Once.
	std::string Hex();

private:
	BCRYPT_ALG_HANDLE algorithm_ = nullptr;
	BCRYPT_HASH_HANDLE hash_ = nullptr;
};

/// SHA-256 of a whole file, in lower-case hexadecimal (empty when it cannot be read).
std::string FileSha256(const std::filesystem::path &file);

} // namespace psr
