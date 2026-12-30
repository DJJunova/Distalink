#pragma once

#include "render/Backdrop.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace psr {

/// Reads a picture file (JPEG, PNG, BMP, WebP, AVIF, GIF: whatever Windows reads), upright, and
/// brought down when it is larger than this. nullptr: it is not one, or cannot be read. Any
/// thread, COM started or not.
std::shared_ptr<StillPicture> LoadPicture(const std::filesystem::path &file, int maxWidth, int maxHeight);
std::shared_ptr<StillPicture> LoadPicture(const std::vector<uint8_t> &bytes, int maxWidth, int maxHeight);

/// The same picture, smaller: each of its pixels is the mean of what it covers.
StillPicture Reduced(const StillPicture &picture, int width, int height);

/// Writes it as a JPEG file, whole or not at all: another file of that name stays until this
/// one is complete.
bool SavePicture(const std::filesystem::path &file, const StillPicture &picture, int quality);

} // namespace psr
