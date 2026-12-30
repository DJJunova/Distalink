#pragma once

#include "render/Backdrop.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

struct AVFrame;

namespace psr {

class Renderer;

/// One still picture shown through the path of a stream, enlarging and adjustments included:
/// the settings of the picture, seen on the last picture of the game. The picture goes
/// through again when something changes, and nothing is drawn the rest of the time.
class PicturePreview
{
public:
	explicit PicturePreview(Renderer *renderer) : renderer_(renderer) {}
	~PicturePreview();
	PicturePreview(const PicturePreview &) = delete;
	PicturePreview &operator=(const PicturePreview &) = delete;

	bool Start(const StillPicture &picture);
	void Stop();
	bool Running() const { return thread_.joinable(); }
	/// How many times wider than high the picture is (while it runs).
	double Shape() const;
	/// The picture goes through that many times more (once is enough for a filter; what gathers
	/// pictures over time takes some thirty to settle).
	void Again(int times);

private:
	void Run();

	Renderer *renderer_;
	AVFrame *frame_ = nullptr;
	std::thread thread_;
	std::mutex mutex_;
	std::condition_variable wake_;
	int left_ = 0;
	bool running_ = false;
};

} // namespace psr
