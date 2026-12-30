#include "app/PicturePreview.h"

#include "render/Renderer.h"
#include "util/Log.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
}

#include <algorithm>
#include <chrono>

namespace psr {

namespace {

/// The picture coded as a console sends it (4:2:0, BT.709, studio range): it then goes through
/// everything a stream does.
AVFrame *Coded(const StillPicture &picture)
{
	const int width = picture.width & ~1, height = picture.height & ~1;
	if(!picture.Usable() || width < 16 || height < 16)
		return nullptr;
	AVFrame *frame = av_frame_alloc();
	if(!frame)
		return nullptr;
	frame->format = AV_PIX_FMT_NV12;
	frame->width = width;
	frame->height = height;
	frame->color_range = AVCOL_RANGE_MPEG;
	frame->colorspace = AVCOL_SPC_BT709;
	frame->color_primaries = AVCOL_PRI_BT709;
	frame->color_trc = AVCOL_TRC_BT709;
	frame->chroma_location = AVCHROMA_LOC_LEFT;
	frame->pts = -1;
	if(av_frame_get_buffer(frame, 32) < 0)
	{
		av_frame_free(&frame);
		return nullptr;
	}
	// (whole numbers, sixteen bits after the point)
	const auto row = [&](int y) { return picture.pixels.data() + static_cast<size_t>(y) * picture.width * 4; };
	for(int y = 0; y < height; y++)
	{
		const uint8_t *in = row(y);
		uint8_t *out = frame->data[0] + static_cast<ptrdiff_t>(y) * frame->linesize[0];
		for(int x = 0; x < width; x++, in += 4)
			out[x] = static_cast<uint8_t>((in[2] * 11966 + in[1] * 40254 + in[0] * 4064 + (16 << 16) + 32768) >> 16);
	}
	for(int y = 0; y < height / 2; y++)
	{
		const uint8_t *above = row(y * 2), *below = row(y * 2 + 1);
		uint8_t *out = frame->data[1] + static_cast<ptrdiff_t>(y) * frame->linesize[1];
		for(int x = 0; x < width / 2; x++, above += 8, below += 8)
		{
			// (the chroma of each pair of rows sits on its left column)
			const int left = x > 0 ? -4 : 0;
			const auto mean = [&](int c) {
				return (above[c + left] + 2 * above[c] + above[c + 4] + below[c + left] + 2 * below[c] + below[c + 4] + 4) >> 3;
			};
			const int b = mean(0), g = mean(1), r = mean(2);
			out[x * 2] = static_cast<uint8_t>(std::clamp((-6596 * r - 22189 * g + 28784 * b + (128 << 16) + 32768) >> 16, 0, 255));
			out[x * 2 + 1] = static_cast<uint8_t>(std::clamp((28784 * r - 26145 * g - 2639 * b + (128 << 16) + 32768) >> 16, 0, 255));
		}
	}
	return frame;
}

} // namespace

PicturePreview::~PicturePreview()
{
	Stop();
}

bool PicturePreview::Start(const StillPicture &picture)
{
	Stop();
	frame_ = Coded(picture);
	if(!frame_)
		return false;
	renderer_->SetStillLight(LightOf(picture));
	renderer_->SetStreaming(true, true);
	running_ = true;
	left_ = 0;
	thread_ = std::thread([this] { Run(); });
	LogDebug("app", "The settings of the picture are shown on a {}x{} picture", frame_->width, frame_->height);
	return true;
}

void PicturePreview::Stop()
{
	if(!thread_.joinable())
		return;
	{
		std::lock_guard lock(mutex_);
		running_ = false;
	}
	wake_.notify_all();
	thread_.join();
	renderer_->SetStreaming(false);
	av_frame_free(&frame_);
}

double PicturePreview::Shape() const
{
	return frame_ && frame_->height > 0 ? static_cast<double>(frame_->width) / frame_->height : 16.0 / 9.0;
}

void PicturePreview::Again(int times)
{
	{
		std::lock_guard lock(mutex_);
		left_ = std::max(left_, times);
	}
	wake_.notify_all();
}

void PicturePreview::Run()
{
	SetThreadDescription(GetCurrentThread(), L"Distalink picture preview");
	std::unique_lock lock(mutex_);
	while(running_)
	{
		wake_.wait(lock, [this] { return !running_ || left_ > 0; });
		if(!running_)
			break;
		left_--;
		lock.unlock();
		if(AVFrame *copy = av_frame_clone(frame_))
			renderer_->SubmitFrame(copy);
		lock.lock();
		// (at the pace of a stream, for what measures time from one picture to the next)
		wake_.wait_for(lock, std::chrono::milliseconds(16), [this] { return !running_; });
	}
}

} // namespace psr
