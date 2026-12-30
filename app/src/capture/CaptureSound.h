#pragma once

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace psr {

/// The sound of a capture card that Windows shows as a sound input: taken as it comes (every
/// ten milliseconds) and handed over in 16 bits.
class CaptureSound
{
public:
	struct Taker
	{
		std::function<void(uint32_t channels, uint32_t rate)> format;
		std::function<void(const int16_t *pcm, size_t frames)> sound;
	};

	CaptureSound() = default;
	~CaptureSound() { Close(); }
	CaptureSound(const CaptureSound &) = delete;
	CaptureSound &operator=(const CaptureSound &) = delete;

	struct How
	{
		/// The card says "mono, 96 kHz" of what is stereo at 48 kHz (the first MS2109 chips: one
		/// sample in two is the other side).
		bool pairs = false;
		/// For the checks: what this output of Windows plays is taken instead.
		bool played = false;
	};

	/// input: its id (see ListCaptureSounds). Returns at once; what fails is in the log, and in Failed.
	void Open(const std::string &input, Taker taker, How how);
	void Close();

	/// It could not be opened, or stopped (unplugged).
	bool Failed() const { return failed_.load(); }
	/// Windows' privacy settings keep desktop applications away from sound inputs.
	bool Refused() const { return refused_.load(); }

private:
	void Run(std::string input, Taker taker, How how);
	HRESULT Listen(const std::string &input, const Taker &taker, How how);

	std::thread thread_;
	HANDLE stop_ = nullptr;
	std::atomic<bool> failed_{ false };
	std::atomic<bool> refused_{ false };
};

} // namespace psr
