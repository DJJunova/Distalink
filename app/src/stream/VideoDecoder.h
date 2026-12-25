#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct AVCodecContext;
struct AVFrame;
struct AVBufferRef;
struct AVPacket;

namespace psr {

class D3DDevice;

struct VideoStreamInfo
{
	int width = 0;
	int height = 0;
	bool hevc = false;
	bool tenBit = false;
	bool hdr = false;
	bool hardware = false;
};

/// Decodes the console's H.264 / HEVC stream with FFmpeg. In hardware mode the
/// pictures stay on the GPU (D3D11VA) on the renderer's own device, so nothing
/// is copied through system memory between decoding and display.
class VideoDecoder
{
public:
	/// Receives ownership of each decoded frame (free it with av_frame_free).
	using FrameSink = std::function<void(AVFrame *frame)>;

	VideoDecoder();
	~VideoDecoder();
	VideoDecoder(const VideoDecoder &) = delete;
	VideoDecoder &operator=(const VideoDecoder &) = delete;

	bool Open(bool hevc, bool preferHardware, D3DDevice *device, FrameSink sink);
	void Close();
	/// The session was asked for with the HDR codec: its 10-bit pictures are
	/// HDR10 even if the stream leaves its colour description out.
	void SetHdrExpected(bool expected) { hdrExpected_ = expected; }

	/// One access unit. Called on the network thread; returns false when the
	/// unit could not be decoded (the console then sends a recovery frame).
	/// lost: pictures of the stream that never came since the last one submitted.
	bool Submit(const uint8_t *data, size_t size, int lost = 0);

	/// Set when the decoder had to restart and needs a keyframe to resume.
	bool TakeKeyframeRequest() { return needKeyframe_.exchange(false); }

	VideoStreamInfo Info() const;
	double AverageDecodeMs() const { return decodeMs_.load(); }
	uint64_t DecodedFrames() const { return decoded_.load(); }
	uint64_t Errors() const { return errors_.load(); }

	static void InstallFfmpegLogging();

private:
	bool OpenLocked(bool hardware);
	void CloseLocked();
	bool SendLocked(const uint8_t *data, size_t size);
	void DrainLocked();

	mutable std::mutex mutex_;
	D3DDevice *device_ = nullptr;
	FrameSink sink_;
	AVCodecContext *context_ = nullptr;
	AVBufferRef *hwDevice_ = nullptr;
	AVPacket *packet_ = nullptr;
	bool hevc_ = false;
	bool hardware_ = false;
	int consecutiveErrors_ = 0;
	/// Time spent handing pictures over during the current Submit (not decoding).
	double handoverMs_ = 0.0;
	int64_t pts_ = -1; // the last picture's place in the stream, those that never came counted
	std::vector<uint8_t> header_;
	/// The stream's own description of its pictures, as last logged.
	std::string describedFormat_;
	/// Guards info_ alone (taken inside mutex_, never the other way round): Info() is
	/// asked by the window's thread on every tick, and mutex_ is held for the whole
	/// decoding of a picture, which can take a good part of its 16 ms on the CPU.
	mutable std::mutex infoMutex_;
	VideoStreamInfo info_;
	std::atomic<bool> needKeyframe_{ false };
	std::atomic<bool> hdrExpected_{ false };
	std::atomic<double> decodeMs_{ 0.0 };
	std::atomic<uint64_t> decoded_{ 0 };
	std::atomic<uint64_t> errors_{ 0 };
};

} // namespace psr
