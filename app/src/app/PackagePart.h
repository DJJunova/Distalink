#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace psr {

/// One file inside a package (a zip archive) that its owner publishes: where its compressed
/// bytes are in it, and what they must give once inflated. Only these bytes are downloaded, not
/// the package.
struct PackagePart
{
	const wchar_t *file;
	int64_t offset;
	int64_t packed;
	int64_t size;
	const char *sha256;
};

struct PackageAnswer
{
	bool ok = false;
	std::string error;   // "network", "disk", "verify", "cancelled", "later" (see mayAsk)
	std::string message; // for the log
};

/// It is in that folder, whole and right (reads all of it: worker threads only).
bool HasPackagePart(const PackagePart &part, const std::filesystem::path &folder);

/// The name of what has been received of it so far.
std::wstring UnfinishedName(const PackagePart &part);

/// Has it in that folder: the very file described, or none at all. A download that is cut short
/// goes on from where it was, at once when the server lets go, the next time when it was called
/// off. progress: how many of its compressed bytes are there. mayAsk: before each request; false
/// leaves it at that. Blocking (worker threads only); two calls must not be about the same file
/// at the same time.
PackageAnswer FetchPackagePart(const std::string &package, const PackagePart &part, const std::filesystem::path &folder, const std::atomic<bool> &cancel,
		const std::function<void(int64_t)> &progress, const std::function<bool()> &mayAsk = {});

} // namespace psr
