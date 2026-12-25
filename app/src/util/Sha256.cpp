#include "util/Sha256.h"

#include "util/Strings.h"
#include "util/Text.h"

#include <array>
#include <fstream>
#include <vector>

namespace psr {

Sha256::Sha256()
{
	if(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
		BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0);
}

Sha256::~Sha256()
{
	if(hash_)
		BCryptDestroyHash(hash_);
	if(algorithm_)
		BCryptCloseAlgorithmProvider(algorithm_, 0);
}

void Sha256::Add(const uint8_t *data, size_t size)
{
	if(hash_)
		BCryptHashData(hash_, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0);
}

std::string Sha256::Hex()
{
	std::array<uint8_t, 32> digest{};
	if(!hash_ || BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0)
		return {};
	return HexEncode(digest.data(), digest.size());
}

std::string FileSha256(const std::filesystem::path &file)
{
	std::ifstream in(file, std::ios::binary);
	Sha256 hash;
	if(!in || !hash.Ok())
		return {};
	std::vector<char> buffer(1024 * 1024);
	while(in)
	{
		in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
		const std::streamsize got = in.gcount();
		if(got > 0)
			hash.Add(reinterpret_cast<const uint8_t *>(buffer.data()), static_cast<size_t>(got));
	}
	return hash.Hex();
}

} // namespace psr
