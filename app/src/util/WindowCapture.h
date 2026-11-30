#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <vector>

namespace psr {

/// Saves top-down 32-bit BGRA pixels as a PNG, JPEG or BMP file (chosen by the extension).
bool SaveBgraImage(const std::filesystem::path &file, const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t stride,
		int jpegQuality = 92);

} // namespace psr
