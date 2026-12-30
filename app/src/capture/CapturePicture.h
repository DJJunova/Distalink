#pragma once

#include "capture/CaptureFormats.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct AVBufferPool;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

namespace psr {

/// What a card says of the colours of its pictures, when it says something.
struct CaptureColours
{
	enum class Range { Unknown, Limited, Full };
	enum class Matrix { Unknown, Bt601, Bt709, Bt2020 };
	enum class Light { Unknown, Sdr, Pq };

	Range range = Range::Unknown;
	Matrix matrix = Matrix::Unknown;
	Light light = Light::Unknown;
	bool operator==(const CaptureColours &) const = default;
};

/// Makes the pictures of a capture card into what the renderer takes (NV12, P010): copied out
/// of the card's own memory, unpacked or decompressed. Open and Convert belong to the thread
/// the card calls; SetColours may be called from any.
class CapturePicture
{
public:
	CapturePicture() = default;
	~CapturePicture();
	CapturePicture(const CapturePicture &) = delete;
	CapturePicture &operator=(const CapturePicture &) = delete;

	bool Open(const CaptureFormat &format, const CaptureColours &said);
	void Close();
	/// The user's own word on the colours: "auto" (what the card says), "limited", "full";
	/// "auto", "601", "709", "2020".
	void SetColours(const std::string &range, const std::string &matrix);

	/// One picture as the card gives it. stride: bytes from one line to the next (0: none
	/// between them; negative: the lines go up from the bottom). nullptr: not a picture (cut
	/// short, or damaged). The frame is the caller's.
	AVFrame *Convert(const uint8_t *data, size_t size, ptrdiff_t stride);

	/// Time it takes, in milliseconds, on average.
	double AverageMs() const { return averageMs_.load(); }

private:
	AVFrame *NewFrame(int width, int height, bool deep);
	AVFrame *Unpack(const uint8_t *data, size_t size, ptrdiff_t stride);
	AVFrame *Decompress(const uint8_t *data, size_t size);
	/// Anything else, by the general converter (slower).
	bool Scale(const uint8_t *const *planes, const int *strides, int from, bool narrow, AVFrame *to);
	void Describe(AVFrame *frame, bool compressed) const;

	CaptureFormat format_;
	CaptureColours said_;
	mutable std::mutex wordMutex_;
	CaptureColours word_; // (the user's; Unknown: the card's)

	AVBufferPool *pool_ = nullptr;
	size_t poolBytes_ = 0;
	AVCodecContext *decoder_ = nullptr;
	AVPacket *packet_ = nullptr;
	AVFrame *decoded_ = nullptr;
	SwsContext *scaler_ = nullptr;
	std::vector<uint8_t> rgb_;
	std::atomic<double> averageMs_{ 0.0 };
};

} // namespace psr
