#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace psr {

/// A colour table read from a .cube file (Adobe / DaVinci Resolve): what every colour becomes.
/// Made for ordinary pictures (SDR, gamma-coded values from 0 to 1).
struct ColorTable
{
	int size = 0;               // points along each side
	std::vector<float> values;  // red, green, blue, 1 for each point, red going fastest

	/// nullptr when the file cannot be read or is not such a table; `why` then says it (for the log).
	static std::shared_ptr<const ColorTable> Load(const std::filesystem::path &file, std::string &why);
	/// The same from the file's text (the tests).
	static std::shared_ptr<const ColorTable> Parse(const std::string &text, std::string &why);
};

} // namespace psr
