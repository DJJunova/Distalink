#include "capture/CapturePicture.h"

#include "util/Log.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cstring>

namespace psr {

namespace {

double NowMs()
{
	using namespace std::chrono;
	return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

void CopyLines(const uint8_t *in, ptrdiff_t inStride, uint8_t *out, ptrdiff_t outStride, size_t bytes, int lines)
{
	if(inStride == outStride && static_cast<size_t>(inStride) == bytes)
	{
		std::memcpy(out, in, bytes * static_cast<size_t>(lines));
		return;
	}
	for(int y = 0; y < lines; y++)
		std::memcpy(out + y * outStride, in + y * inStride, bytes);
}

} // namespace

CapturePicture::~CapturePicture()
{
	Close();
}

void CapturePicture::Close()
{
	if(pool_)
		av_buffer_pool_uninit(&pool_); // (gone once the last picture is freed)
	poolBytes_ = 0;
	if(decoder_)
		avcodec_free_context(&decoder_);
	if(packet_)
		av_packet_free(&packet_);
	if(decoded_)
		av_frame_free(&decoded_);
	if(scaler_)
		sws_freeContext(scaler_);
	scaler_ = nullptr;
}

bool CapturePicture::Open(const CaptureFormat &format, const CaptureColours &said)
{
	Close();
	format_ = format;
	said_ = said;
	averageMs_ = 0.0;
	if(format.width < 16 || format.height < 16 || (format.width & 1) || (format.height & 1))
		return false;
	if(format.pixels != CapturePixels::Mjpeg)
		return format.pixels != CapturePixels::Unknown;

	// Each picture stands on its own: no thread is worth the picture of delay it would add.
	const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
	decoder_ = codec ? avcodec_alloc_context3(codec) : nullptr;
	packet_ = av_packet_alloc();
	decoded_ = av_frame_alloc();
	if(!decoder_ || !packet_ || !decoded_)
		return false;
	decoder_->thread_count = 1;
	decoder_->flags |= AV_CODEC_FLAG_LOW_DELAY;
	return avcodec_open2(decoder_, codec, nullptr) >= 0;
}

void CapturePicture::SetColours(const std::string &range, const std::string &matrix)
{
	std::lock_guard lock(wordMutex_);
	word_.range = range == "limited" ? CaptureColours::Range::Limited : range == "full" ? CaptureColours::Range::Full : CaptureColours::Range::Unknown;
	word_.matrix = matrix == "601" ? CaptureColours::Matrix::Bt601
			: matrix == "709"      ? CaptureColours::Matrix::Bt709
			: matrix == "2020"     ? CaptureColours::Matrix::Bt2020
								   : CaptureColours::Matrix::Unknown;
}

AVFrame *CapturePicture::NewFrame(int width, int height, bool deep)
{
	// (lines on 64 bytes, for the fastest copies)
	const int stride = (width * (deep ? 2 : 1) + 63) & ~63;
	const size_t bytes = static_cast<size_t>(stride) * height * 3 / 2 + 64;
	if(!pool_ || poolBytes_ != bytes)
	{
		if(pool_)
			av_buffer_pool_uninit(&pool_);
		pool_ = av_buffer_pool_init(bytes, nullptr);
		poolBytes_ = bytes;
	}
	AVFrame *frame = av_frame_alloc();
	if(!frame || !pool_)
	{
		av_frame_free(&frame);
		return nullptr;
	}
	frame->buf[0] = av_buffer_pool_get(pool_);
	if(!frame->buf[0])
	{
		av_frame_free(&frame);
		return nullptr;
	}
	frame->width = width;
	frame->height = height;
	frame->format = deep ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
	frame->data[0] = frame->buf[0]->data;
	frame->linesize[0] = stride;
	frame->data[1] = frame->data[0] + static_cast<size_t>(stride) * height;
	frame->linesize[1] = stride;
	return frame;
}

void CapturePicture::Describe(AVFrame *frame, bool compressed) const
{
	CaptureColours word;
	{
		std::lock_guard lock(wordMutex_);
		word = word_;
	}
	// A USB device that says nothing of its colours is given by Windows the values of the USB
	// standard: BT.601, 16 to 235. They are only believed where they can be true: an HD picture
	// from a console is in BT.709, and a JPEG has all its levels.
	CaptureColours said = said_;
	if(said.matrix == CaptureColours::Matrix::Bt601 && !compressed && frame->height >= 720)
		said.matrix = CaptureColours::Matrix::Unknown;
	if(said.range == CaptureColours::Range::Limited && compressed)
		said.range = CaptureColours::Range::Unknown;
	const bool deep = frame->format == AV_PIX_FMT_P010LE;
	const bool rgb = format_.pixels == CapturePixels::Rgb24 || format_.pixels == CapturePixels::Bgra;

	// The levels: 16 to 235 is what HDMI and nearly every card use; a JPEG has all of them.
	CaptureColours::Range range = word.range != CaptureColours::Range::Unknown ? word.range : said.range;
	if(rgb)
		range = CaptureColours::Range::Limited; // (as Scale makes it)
	else if(range == CaptureColours::Range::Unknown)
		range = compressed ? CaptureColours::Range::Full : CaptureColours::Range::Limited;
	frame->color_range = range == CaptureColours::Range::Full ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;

	CaptureColours::Matrix matrix = word.matrix != CaptureColours::Matrix::Unknown ? word.matrix : said.matrix;
	if(rgb)
		matrix = CaptureColours::Matrix::Bt709;
	else if(matrix == CaptureColours::Matrix::Unknown)
		matrix = compressed ? CaptureColours::Matrix::Bt601 : frame->height >= 720 ? CaptureColours::Matrix::Bt709 : CaptureColours::Matrix::Bt601;

	// 10 bits: what a console sends in HDR, unless the card says otherwise or the user chose
	// the colours of an SDR picture.
	const bool hdr = deep && said.light != CaptureColours::Light::Sdr && word.matrix != CaptureColours::Matrix::Bt709 && word.matrix != CaptureColours::Matrix::Bt601;
	if(hdr)
	{
		frame->color_trc = AVCOL_TRC_SMPTE2084;
		frame->color_primaries = AVCOL_PRI_BT2020;
		frame->colorspace = AVCOL_SPC_BT2020_NCL;
		return;
	}
	frame->color_trc = AVCOL_TRC_BT709;
	frame->color_primaries = AVCOL_PRI_BT709;
	frame->colorspace = matrix == CaptureColours::Matrix::Bt2020 ? AVCOL_SPC_BT2020_NCL : matrix == CaptureColours::Matrix::Bt601 ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_BT709;
}

AVFrame *CapturePicture::Convert(const uint8_t *data, size_t size, ptrdiff_t stride)
{
	if(!data || size == 0)
		return nullptr;
	const double start = NowMs();
	const bool compressed = format_.pixels == CapturePixels::Mjpeg;
	AVFrame *frame = compressed ? Decompress(data, size) : Unpack(data, size, stride);
	if(!frame)
		return nullptr;
	Describe(frame, compressed);
	const double took = NowMs() - start;
	const double before = averageMs_.load();
	averageMs_ = before <= 0.0 ? took : before * 0.95 + took * 0.05;
	return frame;
}

AVFrame *CapturePicture::Unpack(const uint8_t *data, size_t size, ptrdiff_t stride)
{
	const int width = format_.width;
	const int height = format_.height;
	const CapturePixels pixels = format_.pixels;
	const size_t least = pixels == CapturePixels::P010 || pixels == CapturePixels::Yuy2 || pixels == CapturePixels::Uyvy ? static_cast<size_t>(width) * 2
			: pixels == CapturePixels::Bgra                                                                              ? static_cast<size_t>(width) * 4
			: pixels == CapturePixels::Rgb24                                                                             ? static_cast<size_t>(width) * 3
																														 : static_cast<size_t>(width);
	if(stride == 0)
		stride = static_cast<ptrdiff_t>(pixels == CapturePixels::Rgb24 ? (least + 3) & ~static_cast<size_t>(3) : least);
	const size_t line = static_cast<size_t>(stride < 0 ? -stride : stride);
	if(line < least)
		return nullptr;
	// What the picture takes: a card in trouble sends less, and nothing is read past it.
	const bool planar = pixels == CapturePixels::Nv12 || pixels == CapturePixels::P010 || pixels == CapturePixels::I420 || pixels == CapturePixels::Yv12;
	const size_t lines = planar ? static_cast<size_t>(height) * 3 / 2 : static_cast<size_t>(height);
	if(size < line * (lines - 1) + (pixels == CapturePixels::I420 || pixels == CapturePixels::Yv12 ? line : least))
		return nullptr;
	if(planar && stride < 0)
		return nullptr;
	// (some drivers write 1088 lines where 1080 are seen: the colours then come after all of them)
	ptrdiff_t rows = height;
	if(planar && size > line * lines && size % (line * 3 / 2) == 0)
	{
		const ptrdiff_t written = static_cast<ptrdiff_t>(size / (line * 3 / 2));
		if(written <= height + 16 && written % 16 == 0)
			rows = written;
	}

	AVFrame *frame = NewFrame(width, height, pixels == CapturePixels::P010);
	if(!frame)
		return nullptr;
	switch(pixels)
	{
		case CapturePixels::Nv12:
		case CapturePixels::P010:
			CopyLines(data, stride, frame->data[0], frame->linesize[0], least, height);
			CopyLines(data + stride * rows, stride, frame->data[1], frame->linesize[1], least, height / 2);
			return frame;
		case CapturePixels::I420:
		case CapturePixels::Yv12:
		{
			CopyLines(data, stride, frame->data[0], frame->linesize[0], least, height);
			const uint8_t *first = data + stride * rows;
			const uint8_t *second = first + (stride / 2) * (rows / 2);
			const bool blueFirst = pixels == CapturePixels::I420;
			WeaveChroma(blueFirst ? first : second, blueFirst ? second : first, stride / 2, frame->data[1], frame->linesize[1], width, height, 1);
			return frame;
		}
		case CapturePixels::Yuy2:
		case CapturePixels::Uyvy:
			if(stride < 0)
				data += line * static_cast<size_t>(height - 1);
			PackedToNv12(data, stride, frame->data[0], frame->linesize[0], frame->data[1], frame->linesize[1], width, height, pixels == CapturePixels::Uyvy);
			return frame;
		default:
		{
			if(stride < 0)
				data += line * static_cast<size_t>(height - 1);
			// (the converter reads past the end of a line: it is given lines that have room)
			const size_t roomy = (least + 127) & ~static_cast<size_t>(63);
			rgb_.resize(roomy * static_cast<size_t>(height));
			for(int y = 0; y < height; y++)
				std::memcpy(rgb_.data() + static_cast<size_t>(y) * roomy, data + y * stride, least);
			const uint8_t *planes[4] = { rgb_.data(), nullptr, nullptr, nullptr };
			const int strides[4] = { static_cast<int>(roomy), 0, 0, 0 };
			bool limited; // (its levels are 16 to 235 already, the user says: they are kept as they are)
			{
				std::lock_guard lock(wordMutex_);
				limited = word_.range == CaptureColours::Range::Limited;
			}
			if(!Scale(planes, strides, pixels == CapturePixels::Rgb24 ? AV_PIX_FMT_BGR24 : AV_PIX_FMT_BGR0, !limited, frame))
				av_frame_free(&frame);
			return frame;
		}
	}
}

AVFrame *CapturePicture::Decompress(const uint8_t *data, size_t size)
{
	if(!decoder_ || size < 4 || data[0] != 0xFF || data[1] != 0xD8)
		return nullptr;
	// (the decoder reads a little past the end: the picture is copied into a packet that has room)
	if(av_new_packet(packet_, static_cast<int>(size)) < 0)
		return nullptr;
	std::memcpy(packet_->data, data, size);
	const int sent = avcodec_send_packet(decoder_, packet_);
	av_packet_unref(packet_);
	if(sent < 0 || avcodec_receive_frame(decoder_, decoded_) < 0)
		return nullptr;

	const int width = decoded_->width & ~1;
	const int height = decoded_->height & ~1;
	// (one the USB port cut short is not shown, the next one is)
	const bool whole = (decoded_->flags & AV_FRAME_FLAG_CORRUPT) == 0 && decoded_->decode_error_flags == 0;
	AVFrame *frame = whole && width >= 16 && height >= 16 ? NewFrame(width, height, false) : nullptr;
	if(frame)
	{
		const auto kind = static_cast<AVPixelFormat>(decoded_->format);
		const bool half = kind == AV_PIX_FMT_YUVJ420P || kind == AV_PIX_FMT_YUV420P;
		const bool full = kind == AV_PIX_FMT_YUVJ422P || kind == AV_PIX_FMT_YUV422P;
		if(half || full)
		{
			CopyLines(decoded_->data[0], decoded_->linesize[0], frame->data[0], frame->linesize[0], static_cast<size_t>(width), height);
			WeaveChroma(decoded_->data[1], decoded_->data[2], decoded_->linesize[1], frame->data[1], frame->linesize[1], width, height, half ? 1 : 2);
		}
		else if(!Scale(decoded_->data, decoded_->linesize, kind, false, frame))
			av_frame_free(&frame);
	}
	av_frame_unref(decoded_);
	return frame;
}

/// narrow: the levels, all of them so far, become 16 to 235.
bool CapturePicture::Scale(const uint8_t *const *planes, const int *strides, int from, bool narrow, AVFrame *to)
{
	scaler_ = sws_getCachedContext(scaler_, to->width, to->height, static_cast<AVPixelFormat>(from), to->width, to->height, AV_PIX_FMT_NV12, SWS_BILINEAR,
			nullptr, nullptr, nullptr);
	if(!scaler_)
	{
		LogError("capture", "No converter from {}", av_get_pix_fmt_name(static_cast<AVPixelFormat>(from)) ? av_get_pix_fmt_name(static_cast<AVPixelFormat>(from)) : "?");
		return false;
	}
	// RGB becomes what an HD picture is as a rule (BT.709, 16 to 235); anything else keeps its levels.
	const int *table = sws_getCoefficients(SWS_CS_ITU709);
	sws_setColorspaceDetails(scaler_, table, 1, table, narrow ? 0 : 1, 0, 1 << 16, 1 << 16);
	return sws_scale(scaler_, planes, strides, 0, to->height, to->data, to->linesize) == to->height;
}

} // namespace psr
