#pragma once

#include <array>
#include <filesystem>
#include <string>

namespace psr {

using Dlss5Version = std::array<int, 4>;

/// "310.9.16.0"; all zeroes for anything else.
Dlss5Version ParseDlss5Version(const std::string &text);
std::string Dlss5VersionText(const Dlss5Version &version);

/// A graphics card DLSS 5 runs on (GeForce RTX 50 series and later, and the professional cards
/// of that generation), by its name.
bool Dlss5RunsOn(const std::string &cardName);

/// What a file given as DLSS 5's library is.
struct Dlss5File
{
	/// Why it is not taken: "missing", "other" (not that library), "signature" (not signed by
	/// NVIDIA, or changed since), "old" (from before games were released with it); empty: it is right.
	std::string error;
	Dlss5Version version{};
};
/// Reads the whole file (some 270 MB): not on the main thread.
Dlss5File CheckDlss5File(const std::filesystem::path &file);

} // namespace psr
