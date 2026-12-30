#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace psr {

/// How a capture card hands its pictures over.
enum class CapturePixels { Unknown, Nv12, P010, I420, Yv12, Yuy2, Uyvy, Rgb24, Bgra, Mjpeg };

/// "NV12", "MJPEG"... as the application writes them (settings, HUD).
const char *CapturePixelsName(CapturePixels pixels);
CapturePixels CapturePixelsFrom(std::string_view name);

/// One of the formats a capture card offers.
struct CaptureFormat
{
	int width = 0;
	int height = 0;
	/// Pictures per second, as a fraction (60000 / 1001).
	int rate = 0;
	int per = 1;
	CapturePixels pixels = CapturePixels::Unknown;

	double Fps() const { return per > 0 ? static_cast<double>(rate) / per : 0.0; }
	/// 59.94 is called 60, 119.88 is called 120.
	int RoundFps() const;
	/// "3840x2160@60:NV12", what the settings keep.
	std::string Id() const;
	bool Compressed() const { return pixels == CapturePixels::Mjpeg; }
	bool operator==(const CaptureFormat &) const = default;
};

std::optional<CaptureFormat> ParseCaptureFormat(std::string_view id);

/// The formats worth offering, the largest and fastest first: pictures the application can
/// read, of a size and at a rate one can play with, each once (60 stands for 59.94 as well
/// when the card has both).
std::vector<CaptureFormat> OfferedCaptureFormats(const std::vector<CaptureFormat> &formats);

/// The one taken when the user leaves the choice to the application: smooth first (60 pictures
/// per second), then the largest in 16:9, uncompressed rather than compressed, and never a
/// 10-bit one by itself (what a card sends in it is HDR when the console does).
std::optional<CaptureFormat> BestCaptureFormat(const std::vector<CaptureFormat> &formats);

/// The format the user chose (its Id), or what comes closest when the card does not have it any
/// more; the best one when nothing was chosen.
std::optional<CaptureFormat> ChooseCaptureFormat(const std::vector<CaptureFormat> &formats, std::string_view id);

/// Is it a capture card, rather than a webcam? From what Windows calls it and from the maker's
/// number in its address (a USB one). Only decides which are shown first: a guess.
bool LooksLikeCaptureCard(std::string_view name, std::string_view path);

/// Do a video input and a sound input have the name of one card ("Game Capture 4K60 Pro" and
/// "Game Capture 4K60 Pro Audio")? Words that any device may have do not count.
bool SameCaptureName(std::string_view video, std::string_view sound);

/// What makes it the same device on another USB port: its maker and model ("vid_0fd9&pid_0082&mi_00").
std::string CaptureModel(std::string_view path);

/// The place of each picture in what the card sends, from the time it gives them: a picture
/// that never came leaves a hole, which the rest of the application counts.
class CapturePlaces
{
public:
	void Start(double fps);
	/// timeUs: the picture's own time; below 0, none was given.
	int64_t Next(int64_t timeUs);
	uint64_t Missing() const { return missing_; }

private:
	double everyUs_ = 0;
	int64_t lastUs_ = -1;
	int64_t place_ = -1;
	uint64_t missing_ = 0;
};

/// 4:2:2 pictures (one line of colour per line of the picture) made 4:2:0, the colour of
/// two lines averaged. `colourFirst`: UYVY rather than YUY2.
void PackedToNv12(const uint8_t *in, ptrdiff_t inStride, uint8_t *luma, ptrdiff_t lumaStride, uint8_t *chroma, ptrdiff_t chromaStride, int width,
		int height, bool colourFirst);
/// Two planes of colour woven into one. `lines`: how many lines of colour of the source make
/// one of the result (1 for 4:2:0, 2 for 4:2:2).
void WeaveChroma(const uint8_t *u, const uint8_t *v, ptrdiff_t inStride, uint8_t *chroma, ptrdiff_t chromaStride, int width, int height, int lines);

} // namespace psr
