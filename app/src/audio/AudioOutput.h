#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct SDL_AudioStream;

namespace psr {

struct AudioDeviceInfo
{
	std::string name;
};

/// Plays the console's audio through SDL. The queue is kept close to a target
/// length: playing only starts once it holds that much, playback speed is then
/// nudged by a fraction of a percent to follow the console's clock, and a backlog
/// left by a network stall is dropped instead of being played late.
class AudioOutput
{
public:
	AudioOutput() = default;
	~AudioOutput();

	/// Opens (or reopens) the device. Called when the console announces the format.
	bool Open(uint32_t channels, uint32_t rate);
	void Close();
	/// Interleaved signed 16-bit samples. Any thread.
	void Push(const int16_t *pcm, size_t frames);

	void SetDevice(const std::string &name);
	void SetVolume(int percent);
	void SetMuted(bool muted);
	void SetBufferMs(int milliseconds);
	/// An output device appeared or went away: when the one chosen by name left,
	/// the sound moves to the default one; when it comes back, it returns to it.
	/// (The default device is followed by SDL itself.)
	void DevicesChanged();

	bool Muted() const { return muted_.load(); }
	int Volume() const { return volume_.load(); }
	double QueuedMs() const { return queuedMs_.load(); }
	uint64_t Resyncs() const { return resyncs_.load(); }

	/// While on, the loudness of what the console sends is measured (before the
	/// volume and the mute of this application).
	void SetMeasuring(bool measuring)
	{
		measuring_ = measuring;
		peak_ = 0.0f;
	}
	/// The loudest sample since the last call, 0 to 1.
	float TakePeak() { return peak_.exchange(0.0f); }

	/// The SDL audio subsystem must already be initialised (see InputHub).
	static std::vector<AudioDeviceInfo> PlaybackDevices();

private:
	void ApplyGainLocked();

	std::mutex mutex_;
	SDL_AudioStream *stream_ = nullptr;
	std::string deviceName_;
	uint32_t channels_ = 2;
	uint32_t rate_ = 48000;
	std::atomic<int> volume_{ 100 };
	std::atomic<bool> muted_{ false };
	std::atomic<int> bufferMs_{ 20 };
	std::atomic<double> queuedMs_{ 0.0 };
	std::atomic<uint64_t> resyncs_{ 0 };
	std::atomic<bool> measuring_{ false };
	std::atomic<float> peak_{ 0.0f };
	double ratio_ = 1.0;
	double smoothedQueueMs_ = 0.0;
	bool primed_ = false;
	/// The device is paused until the queue holds the target (start, new start
	/// after a backlog): started on an empty queue, it would run dry at the first
	/// packet that comes a little late.
	bool filling_ = false;
	uint64_t fillingSinceMs_ = 0;
	/// The stream plays on the device chosen by name (not on the default one).
	bool onNamedDevice_ = false;
};

} // namespace psr
