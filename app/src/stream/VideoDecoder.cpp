#include "stream/VideoDecoder.h"

#include "render/D3DDevice.h"
#include "util/Log.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <thread>

namespace psr {

namespace {

constexpr int kErrorsBeforeSoftwareFallback = 8;
constexpr int kExtraHardwareFrames = 6;

double NowMs()
{
	using namespace std::chrono;
	return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

std::string AvError(int code)
{
	char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
	av_strerror(code, buffer, sizeof(buffer));
	return buffer;
}

void LockD3D(void *context)
{
	static_cast<D3DDevice *>(context)->Lock().lock();
}

void UnlockD3D(void *context)
{
	static_cast<D3DDevice *>(context)->Lock().unlock();
}

AVPixelFormat ChooseFormat(AVCodecContext *context, const AVPixelFormat *formats)
{
	for(const AVPixelFormat *format = formats; *format != AV_PIX_FMT_NONE; format++)
	{
		if(*format == AV_PIX_FMT_D3D11)
			return *format;
	}
	// The stream is not supported by the GPU decoder: FFmpeg continues in software.
	LogWarn("decoder", "The GPU decoder does not accept this stream; decoding on the CPU");
	return avcodec_default_get_format(context, formats);
}

/// True when the buffer starts with a parameter-set NAL unit (the stream header).
bool StartsWithParameterSets(const uint8_t *data, size_t size, bool hevc)
{
	size_t offset = 0;
	if(size >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1)
		offset = 4;
	else if(size >= 3 && data[0] == 0 && data[1] == 0 && data[2] == 1)
		offset = 3;
	else
		return false;
	if(offset >= size)
		return false;
	if(hevc)
	{
		const int type = (data[offset] >> 1) & 0x3f;
		return type == 32 || type == 33 || type == 34; // VPS, SPS, PPS
	}
	const int type = data[offset] & 0x1f;
	return type == 7 || type == 8; // SPS, PPS
}

void FfmpegLog(void *, int level, const char *format, va_list arguments)
{
	if(level > AV_LOG_WARNING)
		return;
	// Packet loss can make FFmpeg complain on every frame: keep the log readable.
	static std::atomic<int> budget{ 40 };
	static std::atomic<int64_t> windowStart{ 0 };
	const int64_t now = static_cast<int64_t>(NowMs());
	if(now - windowStart.load() > 5000)
	{
		windowStart.store(now);
		budget.store(40);
	}
	if(budget.fetch_sub(1) <= 0)
		return;

	char buffer[1024];
	va_list copy;
	va_copy(copy, arguments);
	std::vsnprintf(buffer, sizeof(buffer), format, copy);
	va_end(copy);
	if(level <= AV_LOG_ERROR)
		LogError("ffmpeg", "{}", buffer);
	else
		LogWarn("ffmpeg", "{}", buffer);
}

} // namespace

void VideoDecoder::InstallFfmpegLogging()
{
	av_log_set_level(AV_LOG_WARNING);
	av_log_set_callback(FfmpegLog);
}

VideoDecoder::VideoDecoder() = default;

VideoDecoder::~VideoDecoder()
{
	Close();
}

bool VideoDecoder::Open(bool hevc, bool preferHardware, D3DDevice *device, FrameSink sink)
{
	std::lock_guard lock(mutex_);
	CloseLocked();
	device_ = device;
	sink_ = std::move(sink);
	hevc_ = hevc;
	header_.clear();
	describedFormat_.clear();
	pts_ = -1; // (the first picture is number 0)
	consecutiveErrors_ = 0;
	needKeyframe_ = false;
	decoded_ = 0;
	errors_ = 0;
	{
		std::lock_guard infoLock(infoMutex_);
		info_ = {};
		info_.hevc = hevc;
	}

	const bool canUseGpu = device_ && (hevc ? device_->CanDecodeHevc() : device_->CanDecodeH264());
	if(preferHardware && canUseGpu && OpenLocked(true))
		return true;
	if(preferHardware && !canUseGpu)
		LogWarn("decoder", "This graphics card cannot decode {} in hardware; decoding on the CPU", hevc ? "HEVC" : "H.264");
	return OpenLocked(false);
}

bool VideoDecoder::OpenLocked(bool hardware)
{
	const AVCodec *codec = avcodec_find_decoder(hevc_ ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264);
	if(!codec)
	{
		LogError("decoder", "No {} decoder in this FFmpeg build", hevc_ ? "HEVC" : "H.264");
		return false;
	}
	context_ = avcodec_alloc_context3(codec);
	packet_ = av_packet_alloc();
	if(!context_ || !packet_)
	{
		CloseLocked();
		return false;
	}

	// The console sends no B-frames: output every picture as soon as it is decoded.
	context_->flags |= AV_CODEC_FLAG_LOW_DELAY;
	context_->pkt_timebase = AVRational{ 1, 1000000 };
	context_->time_base = AVRational{ 1, 1000000 };

	if(hardware)
	{
		hwDevice_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
		if(!hwDevice_)
		{
			CloseLocked();
			return false;
		}
		auto *deviceContext = reinterpret_cast<AVHWDeviceContext *>(hwDevice_->data);
		auto *d3d = static_cast<AVD3D11VADeviceContext *>(deviceContext->hwctx);
		d3d->device = device_->Device();
		d3d->device->AddRef();
		d3d->lock = LockD3D;
		d3d->unlock = UnlockD3D;
		d3d->lock_ctx = device_;
		int result = av_hwdevice_ctx_init(hwDevice_);
		if(result < 0)
		{
			LogWarn("decoder", "Cannot initialise the GPU decoder: {}", AvError(result));
			CloseLocked();
			return false;
		}
		context_->hw_device_ctx = av_buffer_ref(hwDevice_);
		context_->get_format = ChooseFormat;
		context_->extra_hw_frames = kExtraHardwareFrames;
		context_->thread_count = 1;
	}
	else
	{
		// Slice threads add no delay (frame threads would add one frame each).
		unsigned threads = std::thread::hardware_concurrency();
		context_->thread_count = static_cast<int>(threads > 8 ? 8 : (threads ? threads : 1));
		context_->thread_type = FF_THREAD_SLICE;
	}

	int result = avcodec_open2(context_, codec, nullptr);
	if(result < 0)
	{
		LogError("decoder", "Cannot open the {} decoder: {}", hardware ? "GPU" : "CPU", AvError(result));
		CloseLocked();
		return false;
	}
	hardware_ = hardware;
	{
		std::lock_guard infoLock(infoMutex_);
		info_.hardware = hardware;
	}
	consecutiveErrors_ = 0;
	LogInfo("decoder", "{} decoder ready ({})", hevc_ ? "HEVC" : "H.264", hardware ? "GPU, D3D11VA" : "CPU");
	return true;
}

void VideoDecoder::Close()
{
	std::lock_guard lock(mutex_);
	CloseLocked();
	sink_ = nullptr;
}

void VideoDecoder::CloseLocked()
{
	if(context_)
		avcodec_free_context(&context_);
	if(hwDevice_)
		av_buffer_unref(&hwDevice_);
	if(packet_)
		av_packet_free(&packet_);
	hardware_ = false;
}

VideoStreamInfo VideoDecoder::Info() const
{
	// (not mutex_: that one is held through the decoding of a whole picture)
	std::lock_guard lock(infoMutex_);
	return info_;
}

void VideoDecoder::DrainLocked()
{
	for(;;)
	{
		AVFrame *frame = av_frame_alloc();
		if(!frame)
			return;
		const int result = avcodec_receive_frame(context_, frame);
		if(result < 0)
		{
			av_frame_free(&frame);
			return;
		}

		AVPixelFormat format = static_cast<AVPixelFormat>(frame->format);
		if(format == AV_PIX_FMT_D3D11 && frame->hw_frames_ctx)
			format = reinterpret_cast<AVHWFramesContext *>(frame->hw_frames_ctx->data)->sw_format;
		const AVPixFmtDescriptor *descriptor = av_pix_fmt_desc_get(format);
		const bool tenBit = descriptor && descriptor->comp[0].depth > 8;
		{
			// What the console really sends, as the stream describes it (before any
			// completion below): once, and again whenever it changes.
			const auto name = [](const char *text) { return std::string(text ? text : "unknown"); };
			const std::string profile = name(avcodec_profile_name(context_->codec_id, context_->profile));
			const std::string pixels = name(descriptor ? descriptor->name : nullptr);
			const std::string range = name(av_color_range_name(frame->color_range));
			const std::string matrix = name(av_color_space_name(frame->colorspace));
			const std::string primaries = name(av_color_primaries_name(frame->color_primaries));
			const std::string transfer = name(av_color_transfer_name(frame->color_trc));
			const std::string described = profile + "|" + pixels + "|" + range + "|" + matrix + "|" + primaries + "|" + transfer;
			if(described != describedFormat_)
			{
				describedFormat_ = described;
				LogInfo("decoder", "Stream format: {} profile, {} ({}-bit), range {}, matrix {}, primaries {}, transfer {}", profile, pixels,
						descriptor ? descriptor->comp[0].depth : 0, range, matrix, primaries, transfer);
			}
		}
		// A session asked for with the HDR codec carries HDR10 pictures. Should
		// the stream leave its colour description out, it is completed here: a
		// 10-bit HDR picture taken for an SDR one would be shown washed out.
		if(hdrExpected_ && tenBit && frame->color_trc == AVCOL_TRC_UNSPECIFIED)
		{
			frame->color_trc = AVCOL_TRC_SMPTE2084;
			if(frame->colorspace == AVCOL_SPC_UNSPECIFIED)
				frame->colorspace = AVCOL_SPC_BT2020_NCL;
			if(frame->color_primaries == AVCOL_PRI_UNSPECIFIED)
				frame->color_primaries = AVCOL_PRI_BT2020;
		}
		{
			std::lock_guard infoLock(infoMutex_);
			info_.width = frame->width;
			info_.height = frame->height;
			info_.tenBit = tenBit;
			info_.hdr = frame->color_trc == AVCOL_TRC_SMPTE2084 || frame->color_trc == AVCOL_TRC_ARIB_STD_B67;
			info_.hardware = frame->format == AV_PIX_FMT_D3D11;
		}

		decoded_++;
		// (handing the picture over is not decoding: its time is taken off the figure)
		const double handover = NowMs();
		if(sink_)
			sink_(frame);
		else
			av_frame_free(&frame);
		handoverMs_ += NowMs() - handover;
	}
}

bool VideoDecoder::SendLocked(const uint8_t *data, size_t size)
{
	packet_->data = const_cast<uint8_t *>(data);
	packet_->size = static_cast<int>(size);
	packet_->pts = pts_;
	packet_->dts = pts_;

	int result = avcodec_send_packet(context_, packet_);
	if(result == AVERROR(EAGAIN))
	{
		// The decoder is holding pictures: hand them over, then try once more.
		DrainLocked();
		result = avcodec_send_packet(context_, packet_);
	}
	if(result < 0)
	{
		errors_++;
		consecutiveErrors_++;
		if(consecutiveErrors_ <= 3)
			LogWarn("decoder", "Cannot decode a frame: {}", AvError(result));
		return false;
	}
	consecutiveErrors_ = 0;
	DrainLocked();
	return true;
}

bool VideoDecoder::Submit(const uint8_t *data, size_t size, int lost)
{
	if(!data || !size)
		return false;
	std::lock_guard lock(mutex_);
	if(!context_)
		return false;
	// (a picture's number is its place in the stream, those that never came included)
	pts_ += 1 + std::clamp(lost, 0, 600);

	if(StartsWithParameterSets(data, size, hevc_))
	{
		// Kept so the stream can be resumed after a decoder restart.
		header_.assign(data, data + size);
	}

	const double start = NowMs();
	handoverMs_ = 0.0;
	bool ok = SendLocked(data, size);
	const double elapsed = std::max(0.0, NowMs() - start - handoverMs_);
	const double previous = decodeMs_.load();
	decodeMs_.store(previous <= 0.0 ? elapsed : previous * 0.9 + elapsed * 0.1);

	if(!ok && hardware_ && consecutiveErrors_ >= kErrorsBeforeSoftwareFallback)
	{
		// The GPU decoder keeps refusing the stream: continue on the CPU rather
		// than showing nothing. A keyframe is needed to resynchronise.
		LogWarn("decoder", "The GPU decoder failed {} times in a row; switching to the CPU decoder", consecutiveErrors_);
		CloseLocked();
		if(OpenLocked(false))
		{
			if(!header_.empty())
			{
				std::vector<uint8_t> padded(header_);
				padded.resize(header_.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
				SendLocked(padded.data(), header_.size());
			}
			needKeyframe_ = true;
		}
	}
	return ok;
}

} // namespace psr
