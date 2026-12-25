#pragma once

#include "stream/VideoDecoder.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

namespace psr {

class D3DDevice;
class Renderer;

/// Development aid: plays an H.264 / HEVC elementary stream file (Annex B, as
/// written by "ffmpeg -f h264" or "-f hevc") through the real decoder and
/// renderer, in a loop, at the pace a console would send it. Lets the whole
/// display path be checked without a console.
class DevPlayback
{
public:
	DevPlayback(D3DDevice *device, Renderer *renderer);
	~DevPlayback();

	/// Before Start: hook runs on the playback thread just before the picture
	/// with this number (counted from the start, across loops) is decoded.
	void SetPictureHook(uint64_t picture, std::function<void()> hook);
	/// Before Start: one picture in `every` is handed over `ms` milliseconds late,
	/// the following ones at their time (what a network does to a stream).
	void SetLate(int ms, int every)
	{
		lateMs_ = ms;
		lateEvery_ = every;
	}
	/// Before Start: one picture in `every` never comes (it is decoded, the ones after it stay whole).
	void SetLost(int every) { lostEvery_ = every; }
	/// Before Start: the pictures are handed over at their exact time (to a tenth of
	/// a millisecond, not to the system timer's millisecond), each one late by
	/// something between nothing and `ms`: the irregularity of a network, chosen.
	/// Negative (the default): the system timer's own, about a millisecond.
	void SetJitter(double ms) { jitterMs_ = ms; }
	/// fps: pictures per second, a fraction allowed (59.94: what a console sends).
	bool Start(const std::filesystem::path &file, bool hardware, double fps = 60.0);
	void Stop();
	VideoStreamInfo Info() const { return decoder_.Info(); }
	double DecodeMs() const { return decoder_.AverageDecodeMs(); }

private:
	void Run(double fps);

	D3DDevice *device_;
	Renderer *renderer_;
	VideoDecoder decoder_;
	std::vector<uint8_t> data_;
	/// offset and size of each access unit in data_
	std::vector<std::pair<size_t, size_t>> units_;
	std::thread thread_;
	std::atomic<bool> running_{ false };
	uint64_t hookPicture_ = 0;
	std::function<void()> hook_;
	int lateMs_ = 0;
	int lateEvery_ = 0;
	int lostEvery_ = 0;
	double jitterMs_ = -1.0;
};

} // namespace psr
