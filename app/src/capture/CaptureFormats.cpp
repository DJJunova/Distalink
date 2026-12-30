#include "capture/CaptureFormats.h"

#include "util/Strings.h"

#include <emmintrin.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <initializer_list>
#include <tuple>
#include <utility>

namespace psr {

namespace {

struct PixelsName
{
	CapturePixels pixels;
	const char *name;
};

constexpr PixelsName kNames[] = {
	{ CapturePixels::Nv12, "NV12" },
	{ CapturePixels::P010, "P010" },
	{ CapturePixels::I420, "I420" },
	{ CapturePixels::Yv12, "YV12" },
	{ CapturePixels::Yuy2, "YUY2" },
	{ CapturePixels::Uyvy, "UYVY" },
	{ CapturePixels::Rgb24, "RGB24" },
	{ CapturePixels::Bgra, "RGB32" },
	{ CapturePixels::Mjpeg, "MJPEG" },
};

/// The lower, the sooner chosen among pictures of the same size and rate: the least to move
/// and to work on, compressed last. (All of them are shown in 4:2:0.)
int PixelsOrder(CapturePixels pixels)
{
	switch(pixels)
	{
		case CapturePixels::Nv12:
			return 0;
		case CapturePixels::I420:
		case CapturePixels::Yv12:
			return 1;
		case CapturePixels::Yuy2:
		case CapturePixels::Uyvy:
			return 2;
		case CapturePixels::Rgb24:
		case CapturePixels::Bgra:
			return 3;
		case CapturePixels::Mjpeg:
			return 4;
		case CapturePixels::P010:
			return 5;
		default:
			return 9;
	}
}

bool Wide(const CaptureFormat &format)
{
	return std::abs(static_cast<double>(format.width) / format.height - 16.0 / 9.0) < 0.02;
}

bool Number(std::string_view text, int &out)
{
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
	return error == std::errc() && end == text.data() + text.size();
}

} // namespace

const char *CapturePixelsName(CapturePixels pixels)
{
	for(const PixelsName &entry : kNames)
	{
		if(entry.pixels == pixels)
			return entry.name;
	}
	return "?";
}

CapturePixels CapturePixelsFrom(std::string_view name)
{
	for(const PixelsName &entry : kNames)
	{
		if(name == entry.name)
			return entry.pixels;
	}
	return CapturePixels::Unknown;
}

int CaptureFormat::RoundFps() const
{
	return static_cast<int>(std::lround(Fps()));
}

std::string CaptureFormat::Id() const
{
	return std::format("{}x{}@{}:{}", width, height, RoundFps(), CapturePixelsName(pixels));
}

std::optional<CaptureFormat> ParseCaptureFormat(std::string_view id)
{
	const size_t by = id.find('x');
	const size_t at = id.find('@');
	const size_t colon = id.find(':');
	if(by == std::string_view::npos || at == std::string_view::npos || colon == std::string_view::npos || by > at || at > colon)
		return std::nullopt;
	CaptureFormat format;
	if(!Number(id.substr(0, by), format.width) || !Number(id.substr(by + 1, at - by - 1), format.height)
			|| !Number(id.substr(at + 1, colon - at - 1), format.rate))
		return std::nullopt;
	format.pixels = CapturePixelsFrom(id.substr(colon + 1));
	if(format.width <= 0 || format.height <= 0 || format.rate <= 0 || format.pixels == CapturePixels::Unknown)
		return std::nullopt;
	return format;
}

std::vector<CaptureFormat> OfferedCaptureFormats(const std::vector<CaptureFormat> &formats)
{
	std::vector<CaptureFormat> kept;
	for(const CaptureFormat &format : formats)
	{
		// (an odd size cannot carry one colour for two points)
		if(format.pixels == CapturePixels::Unknown || format.width < 640 || format.height < 360 || format.width > 8192 || format.height > 8192
				|| (format.width & 1) || (format.height & 1) || format.Fps() < 23.0 || format.Fps() > 500.0)
			continue;
		const auto same = std::find_if(kept.begin(), kept.end(), [&](const CaptureFormat &other) { return other.Id() == format.Id(); });
		if(same == kept.end())
			kept.push_back(format);
		else if(format.Fps() > same->Fps())
			*same = format;
	}
	std::sort(kept.begin(), kept.end(), [](const CaptureFormat &a, const CaptureFormat &b) {
		const auto key = [](const CaptureFormat &f) {
			return std::make_tuple(-static_cast<int64_t>(f.width) * f.height, -f.width, -f.RoundFps(), PixelsOrder(f.pixels), static_cast<int>(f.pixels));
		};
		return key(a) < key(b);
	});
	return kept;
}

std::optional<CaptureFormat> BestCaptureFormat(const std::vector<CaptureFormat> &formats)
{
	const std::vector<CaptureFormat> offered = OfferedCaptureFormats(formats);
	const auto worth = [](const CaptureFormat &f) {
		const double fps = f.Fps();
		const int smooth = fps >= 49.0 ? 2 : fps >= 29.0 ? 1 : 0;
		// (above 1080p, a compressed picture takes the processor longer than it is worth: it counts as 1080p)
		int64_t points = static_cast<int64_t>(f.width) * f.height;
		if(f.Compressed())
			points = std::min<int64_t>(points, 1920 * 1080);
		return std::make_tuple(f.pixels != CapturePixels::P010, smooth, Wide(f), points,
				-PixelsOrder(f.pixels), -std::abs(f.RoundFps() - 60),
				// (two compressed ones worth the same: the smaller)
				-static_cast<int64_t>(f.width) * f.height);
	};
	const auto best = std::max_element(offered.begin(), offered.end(), [&](const CaptureFormat &a, const CaptureFormat &b) { return worth(a) < worth(b); });
	if(best == offered.end())
		return std::nullopt;
	return *best;
}

std::optional<CaptureFormat> ChooseCaptureFormat(const std::vector<CaptureFormat> &formats, std::string_view id)
{
	const std::optional<CaptureFormat> wanted = ParseCaptureFormat(id);
	if(!wanted)
		return BestCaptureFormat(formats);
	const std::vector<CaptureFormat> offered = OfferedCaptureFormats(formats);
	for(const CaptureFormat &format : offered)
	{
		if(format.Id() == wanted->Id())
			return format;
	}
	// The same picture in other pixels (a card on a slower USB port has fewer), but an HDR one
	// does not stand for an SDR one, nor the other way round.
	const bool deep = wanted->pixels == CapturePixels::P010;
	for(const CaptureFormat &format : offered)
	{
		if(format.width == wanted->width && format.height == wanted->height && format.RoundFps() == wanted->rate && (format.pixels == CapturePixels::P010) == deep)
			return format;
	}
	return BestCaptureFormat(formats);
}

std::string CaptureModel(std::string_view path)
{
	// \\?\usb#vid_0fd9&pid_0082&mi_00#7&2d1ab2&0&0000#{...}\global
	const std::string lower = ToLower(path);
	const size_t first = lower.find('#');
	if(first == std::string::npos)
		return {};
	const size_t second = lower.find('#', first + 1);
	if(second == std::string::npos)
		return {};
	return lower.substr(first + 1, second - first - 1);
}

bool LooksLikeCaptureCard(std::string_view name, std::string_view path)
{
	const std::string lower = ToLower(name);
	const auto says = [&](std::initializer_list<const char *> words) {
		return std::any_of(words.begin(), words.end(), [&](const char *word) { return lower.find(word) != std::string::npos; });
	};
	// (a camera that says so first: "OBS Virtual Camera", "Elgato Facecam", "Live Streamer CAM 313")
	if(says({ "camera", "webcam", "facecam", "streamer cam", "kiyo", "virtual cam" }))
		return false;
	if(says({ "capture", "hdmi", "sdi", "elgato", "avermedia", "live gamer", "cam link", "magewell", "decklink", "intensity", "ultrastudio", "blackmagic",
			   "ripsaw", "shadowcast", "grabber", "hd60", "4k60", "ezcap" }))
		return true;
	// (what small adapters are called; "USB Video Device" is Windows' name for a webcam without one)
	if(lower == "usb video")
		return true;
	// Makers of capture cards, by their USB number.
	const std::string model = CaptureModel(path);
	for(const char *maker : {
				"vid_0fd9", // Elgato
				"vid_07ca", // AVerMedia
				"vid_2935", // Magewell
				"vid_534d", // MacroSilicon (the chip of most small HDMI adapters)
				"vid_345f", // the same, USB 3
				"vid_1164", // YUAN
				"vid_2040", // Hauppauge
				"vid_1edb", // Blackmagic Design
		})
	{
		if(model.starts_with(maker))
			return true;
	}
	return false;
}

bool SameCaptureName(std::string_view video, std::string_view sound)
{
	const auto words = [](std::string_view text) {
		std::vector<std::string> out;
		std::string word;
		for(const char c : ToLower(text) + " ")
		{
			if(static_cast<unsigned char>(c) >= 0x80 || std::isalnum(static_cast<unsigned char>(c)))
				word.push_back(c);
			else if(!word.empty())
				out.push_back(std::exchange(word, {}));
		}
		return out;
	};
	const std::vector<std::string> theirs = words(sound);
	for(const std::string &word : words(video))
	{
		// A model ("4k60", "gc573", "hd60"), or a word that is a name; not "4k", not "audio".
		const bool number = word.size() >= 4 && std::any_of(word.begin(), word.end(), [](unsigned char c) { return std::isdigit(c) != 0; })
				&& std::any_of(word.begin(), word.end(), [](unsigned char c) { return std::isalpha(c) != 0; });
		static constexpr const char *kCommon[] = { "video", "audio", "capture", "digital", "device", "input", "interface", "camera", "microphone", "virtual",
			"stream", "streaming", "media", "source", "system", "sound", "gamer", "analog", "realtek", "nvidia", "elgato", "avermedia" };
		const bool name = word.size() >= 5 && std::none_of(std::begin(kCommon), std::end(kCommon), [&](const char *common) { return word == common; });
		if((number || name) && std::find(theirs.begin(), theirs.end(), word) != theirs.end())
			return true;
	}
	return false;
}

void CapturePlaces::Start(double fps)
{
	everyUs_ = fps > 0.0 ? 1.0e6 / fps : 0.0;
	lastUs_ = -1;
	place_ = -1;
	missing_ = 0;
}

int64_t CapturePlaces::Next(int64_t timeUs)
{
	int64_t skipped = 0;
	if(lastUs_ >= 0 && timeUs > lastUs_ && everyUs_ > 0.0)
	{
		// (the times of a card are not exact: a picture is only missing when the next one is
		// clearly two places on)
		const double gap = static_cast<double>(timeUs - lastUs_) / everyUs_;
		skipped = std::clamp<int64_t>(static_cast<int64_t>(gap + 0.25) - 1, 0, 600);
	}
	if(timeUs >= 0)
		lastUs_ = timeUs;
	// (a second without any is a console that changes its picture, not pictures that were lost)
	if(static_cast<double>(skipped) * everyUs_ < 1.0e6)
		missing_ += static_cast<uint64_t>(skipped);
	place_ += 1 + skipped;
	return place_;
}

// ------------------------------------------------------------------- the pixels

void PackedToNv12(const uint8_t *in, ptrdiff_t inStride, uint8_t *luma, ptrdiff_t lumaStride, uint8_t *chroma, ptrdiff_t chromaStride, int width,
		int height, bool colourFirst)
{
	const __m128i low = _mm_set1_epi16(0x00FF);
	const int lumaAt = colourFirst ? 1 : 0;
	const int colourAt = 1 - lumaAt;
	for(int y = 0; y + 1 < height; y += 2)
	{
		const uint8_t *a = in + y * inStride;
		const uint8_t *b = a + inStride;
		uint8_t *la = luma + y * lumaStride;
		uint8_t *lb = la + lumaStride;
		uint8_t *c = chroma + (y / 2) * chromaStride;
		int x = 0;
		for(; x + 16 <= width; x += 16)
		{
			const __m128i a0 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a + x * 2));
			const __m128i a1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a + x * 2 + 16));
			const __m128i b0 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(b + x * 2));
			const __m128i b1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(b + x * 2 + 16));
			// The even bytes and the odd ones of each line.
			const __m128i aEven = _mm_packus_epi16(_mm_and_si128(a0, low), _mm_and_si128(a1, low));
			const __m128i aOdd = _mm_packus_epi16(_mm_srli_epi16(a0, 8), _mm_srli_epi16(a1, 8));
			const __m128i bEven = _mm_packus_epi16(_mm_and_si128(b0, low), _mm_and_si128(b1, low));
			const __m128i bOdd = _mm_packus_epi16(_mm_srli_epi16(b0, 8), _mm_srli_epi16(b1, 8));
			_mm_storeu_si128(reinterpret_cast<__m128i *>(la + x), colourFirst ? aOdd : aEven);
			_mm_storeu_si128(reinterpret_cast<__m128i *>(lb + x), colourFirst ? bOdd : bEven);
			_mm_storeu_si128(reinterpret_cast<__m128i *>(c + x), colourFirst ? _mm_avg_epu8(aEven, bEven) : _mm_avg_epu8(aOdd, bOdd));
		}
		for(; x < width; x++)
		{
			la[x] = a[x * 2 + lumaAt];
			lb[x] = b[x * 2 + lumaAt];
			c[x] = static_cast<uint8_t>((a[x * 2 + colourAt] + b[x * 2 + colourAt] + 1) >> 1);
		}
	}
}

void WeaveChroma(const uint8_t *u, const uint8_t *v, ptrdiff_t inStride, uint8_t *chroma, ptrdiff_t chromaStride, int width, int height, int lines)
{
	const int half = width / 2;
	for(int y = 0; y < height / 2; y++)
	{
		const uint8_t *ua = u + y * lines * inStride;
		const uint8_t *va = v + y * lines * inStride;
		const uint8_t *ub = lines == 2 ? ua + inStride : ua;
		const uint8_t *vb = lines == 2 ? va + inStride : va;
		uint8_t *out = chroma + y * chromaStride;
		int x = 0;
		for(; x + 16 <= half; x += 16)
		{
			const __m128i mu = _mm_avg_epu8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(ua + x)), _mm_loadu_si128(reinterpret_cast<const __m128i *>(ub + x)));
			const __m128i mv = _mm_avg_epu8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(va + x)), _mm_loadu_si128(reinterpret_cast<const __m128i *>(vb + x)));
			_mm_storeu_si128(reinterpret_cast<__m128i *>(out + x * 2), _mm_unpacklo_epi8(mu, mv));
			_mm_storeu_si128(reinterpret_cast<__m128i *>(out + x * 2 + 16), _mm_unpackhi_epi8(mu, mv));
		}
		for(; x < half; x++)
		{
			out[x * 2] = static_cast<uint8_t>((ua[x] + ub[x] + 1) >> 1);
			out[x * 2 + 1] = static_cast<uint8_t>((va[x] + vb[x] + 1) >> 1);
		}
	}
}

} // namespace psr
