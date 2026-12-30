#pragma once

#include "capture/CaptureDevices.h"
#include "capture/CaptureFormats.h"
#include "capture/CapturePicture.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct IMFMediaSource;
struct IBaseFilter;

namespace psr {

/// Why a card gives nothing.
enum class CaptureProblem
{
	None,
	Gone,      // unplugged
	InUse,     // another program has it
	Refused,   // Windows' privacy settings keep desktop applications away from cameras
	NoFormat,  // nothing in what it offers can be shown
	NoSystem,  // the media part of Windows is missing (the N editions)
	Silent,    // it is there, and no picture comes
	Failed,
};

/// The pictures of one card (and its sound, when they come together), through one of the two
/// ways Windows has: Media Foundation, or DirectShow for the cards that only know that one.
///
/// Open, Start, Poll and Close: one thread, the same for all four, with COM initialised. The
/// calls of Taker come from the card's own threads, one at a time for the pictures; none comes
/// any more once Close has returned.
class CaptureVideo
{
public:
	struct Taker
	{
		/// What the pictures that follow are (before the first one, and if it ever changes).
		std::function<void(const CaptureFormat &format, const CaptureColours &colours)> format;
		/// stride: see CapturePicture::Convert. timeUs: the card's own time, below 0 without one.
		std::function<void(const uint8_t *data, size_t size, ptrdiff_t stride, int64_t timeUs)> picture;
		/// The sound that comes with the pictures (see HasSound): 16 bits, interleaved.
		std::function<void(uint32_t channels, uint32_t rate)> soundFormat;
		std::function<void(const int16_t *pcm, size_t frames)> sound;
		/// The card stopped by itself: nothing more comes.
		std::function<void(CaptureProblem why)> lost;
	};

	virtual ~CaptureVideo() = default;

	/// Takes hold of the card and learns what it offers. It does not capture yet.
	virtual CaptureProblem Open(const CaptureDevice &device) = 0;
	const std::vector<CaptureFormat> &Formats() const { return formats_; }
	/// The card's sound comes with its pictures (rather than as a sound input of Windows).
	virtual bool HasSound() const { return false; }
	virtual CaptureProblem Start(const CaptureFormat &format, bool sound, Taker taker) = 0;
	/// A few times per second: what the card says to whoever listens on this thread.
	virtual void Poll() {}
	virtual void Close() = 0;
	/// "Media Foundation" or "DirectShow", for the log.
	virtual const char *Way() const = 0;

protected:
	std::vector<CaptureFormat> formats_;
};

/// The way that suits this card, already open: Media Foundation when it has something to show
/// that way, else DirectShow. older: only DirectShow (the other one was tried, and gave nothing).
/// nullptr: neither works, and why.
std::unique_ptr<CaptureVideo> OpenCaptureCard(const CaptureDevice &device, bool older, CaptureProblem &problem);

/// given: what it reads instead of the device, for the checks.
std::unique_ptr<CaptureVideo> MakeMediaFoundationCapture(IMFMediaSource *given = nullptr);
std::unique_ptr<CaptureVideo> MakeDirectShowCapture();

} // namespace psr
