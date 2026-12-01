#include "audio/AudioOutput.h"

#include "util/Log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

namespace psr {

AudioOutput::~AudioOutput()
{
	Close();
}

std::vector<AudioDeviceInfo> AudioOutput::PlaybackDevices()
{
	std::vector<AudioDeviceInfo> result;
	int count = 0;
	SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
	if(!devices)
		return result;
	for(int i = 0; i < count; i++)
	{
		const char *name = SDL_GetAudioDeviceName(devices[i]);
		if(name && *name)
			result.push_back(AudioDeviceInfo{ name });
	}
	SDL_free(devices);
	return result;
}

bool AudioOutput::Open(uint32_t channels, uint32_t rate)
{
	std::lock_guard lock(mutex_);
	if(stream_)
	{
		SDL_DestroyAudioStream(stream_);
		stream_ = nullptr;
	}
	channels_ = channels ? channels : 2;
	rate_ = rate ? rate : 48000;
	ratio_ = 1.0;
	smoothedQueueMs_ = 0.0;
	primed_ = false;

	onNamedDevice_ = false;
	SDL_AudioDeviceID device = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
	if(!deviceName_.empty())
	{
		int count = 0;
		SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
		bool found = false;
		for(int i = 0; devices && i < count; i++)
		{
			const char *name = SDL_GetAudioDeviceName(devices[i]);
			if(name && deviceName_ == name)
			{
				device = devices[i];
				found = true;
				break;
			}
		}
		if(devices)
			SDL_free(devices);
		if(!found)
			LogWarn("audio", "Output device '{}' is not present; using the default one", deviceName_);
	}

	SDL_AudioSpec spec{};
	spec.format = SDL_AUDIO_S16;
	spec.channels = static_cast<int>(channels_);
	spec.freq = static_cast<int>(rate_);
	stream_ = SDL_OpenAudioDeviceStream(device, &spec, nullptr, nullptr);
	if(stream_)
		onNamedDevice_ = device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
	if(!stream_ && device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
	{
		LogWarn("audio", "Cannot open '{}': {}; using the default device", deviceName_, SDL_GetError());
		stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
	}
	if(!stream_)
	{
		LogError("audio", "Cannot open an audio output: {}", SDL_GetError());
		return false;
	}
	ApplyGainLocked();
	// The device stays paused (as SDL opens it) until the queue holds the target:
	// see Push.
	filling_ = true;
	fillingSinceMs_ = 0;
	LogInfo("audio", "Audio output open: {} channels at {} Hz", channels_, rate_);
	return true;
}

void AudioOutput::DevicesChanged()
{
	uint32_t channels = 0, rate = 0;
	{
		std::lock_guard lock(mutex_);
		if(!stream_ || deviceName_.empty())
			return;
		bool present = false;
		int count = 0;
		SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
		for(int i = 0; devices && i < count && !present; i++)
		{
			const char *name = SDL_GetAudioDeviceName(devices[i]);
			present = name && deviceName_ == name;
		}
		if(devices)
			SDL_free(devices);
		if(present == onNamedDevice_)
			return;
		LogInfo("audio", "Output device '{}' {}", deviceName_, present ? "is back: returning to it" : "went away: moving to the default one");
		channels = channels_;
		rate = rate_;
	}
	Open(channels, rate);
}

void AudioOutput::Close()
{
	std::lock_guard lock(mutex_);
	if(stream_)
	{
		SDL_DestroyAudioStream(stream_);
		stream_ = nullptr;
	}
	queuedMs_ = 0.0;
}

void AudioOutput::ApplyGainLocked()
{
	if(!stream_)
		return;
	const float gain = muted_.load() ? 0.0f : static_cast<float>(volume_.load()) / 100.0f;
	SDL_SetAudioStreamGain(stream_, gain);
}

void AudioOutput::SetDevice(const std::string &name)
{
	bool reopen = false;
	uint32_t channels = 0, rate = 0;
	{
		std::lock_guard lock(mutex_);
		if(deviceName_ == name)
			return;
		deviceName_ = name;
		reopen = stream_ != nullptr;
		channels = channels_;
		rate = rate_;
	}
	if(reopen)
		Open(channels, rate);
}

void AudioOutput::SetVolume(int percent)
{
	volume_ = std::clamp(percent, 0, 150);
	std::lock_guard lock(mutex_);
	ApplyGainLocked();
}

void AudioOutput::SetMuted(bool muted)
{
	muted_ = muted;
	std::lock_guard lock(mutex_);
	ApplyGainLocked();
}

void AudioOutput::SetBufferMs(int milliseconds)
{
	bufferMs_ = std::clamp(milliseconds, 20, 200);
}

void AudioOutput::Push(const int16_t *pcm, size_t frames)
{
	if(!pcm || !frames)
		return;
	std::lock_guard lock(mutex_);
	if(measuring_.load(std::memory_order_relaxed))
	{
		// How loud the console is, whatever the volume here (and even muted).
		const size_t count = frames * channels_;
		int loudest = 0;
		for(size_t i = 0; i < count; i++)
			loudest = std::max(loudest, std::abs(static_cast<int>(pcm[i])));
		const float peak = static_cast<float>(loudest) / 32768.0f;
		float seen = peak_.load(std::memory_order_relaxed);
		while(peak > seen && !peak_.compare_exchange_weak(seen, peak, std::memory_order_relaxed))
		{
		}
	}
	if(!stream_)
		return;

	const double bytesPerMs = static_cast<double>(rate_) * channels_ * sizeof(int16_t) / 1000.0;
	const double target = static_cast<double>(bufferMs_.load());
	const double queued = static_cast<double>(SDL_GetAudioStreamQueued(stream_)) / bytesPerMs;

	if(queued > target * 3.0 + 40.0)
	{
		// The network delivered a burst after a stall: playing it would leave the
		// sound permanently late. Start again from the newest audio.
		SDL_ClearAudioStream(stream_);
		resyncs_++;
		smoothedQueueMs_ = 0.0;
		primed_ = false;
		ratio_ = 1.0;
		SDL_SetAudioStreamFrequencyRatio(stream_, 1.0f);
		// Start again as at the beginning: the queue fills first.
		SDL_PauseAudioStreamDevice(stream_);
		filling_ = true;
		fillingSinceMs_ = 0;
	}
	else if(filling_)
	{
		// Nothing is played yet, nothing to follow.
	}
	else
	{
		// Follow the console's clock: play very slightly faster when the queue is
		// above the target, slower when below. Far too small to be heard.
		smoothedQueueMs_ = primed_ ? smoothedQueueMs_ * 0.98 + queued * 0.02 : queued;
		primed_ = true;
		const double error = (smoothedQueueMs_ - target) / target;
		const double wanted = std::clamp(1.0 + error * 0.01, 0.995, 1.005);
		if(std::fabs(wanted - ratio_) > 0.0002)
		{
			ratio_ = wanted;
			SDL_SetAudioStreamFrequencyRatio(stream_, static_cast<float>(ratio_));
		}
	}

	SDL_PutAudioStreamData(stream_, pcm, static_cast<int>(frames * channels_ * sizeof(int16_t)));
	queuedMs_ = queued;

	if(filling_)
	{
		// Playing starts once the queue holds the target. (Or after a second of
		// waiting, whatever it holds: sound that comes in crumbs is still sound.)
		const uint64_t now = SDL_GetTicks();
		if(fillingSinceMs_ == 0)
			fillingSinceMs_ = now;
		const double held = static_cast<double>(SDL_GetAudioStreamQueued(stream_)) / bytesPerMs;
		if(held >= target || now - fillingSinceMs_ > 1000)
		{
			filling_ = false;
			SDL_ResumeAudioStreamDevice(stream_);
		}
	}
}

} // namespace psr
