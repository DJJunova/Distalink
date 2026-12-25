#pragma once

#include "psr_nvidia.h"

#include <windows.h>

#include <d3d11.h>

#include <atomic>
#include <deque>
#include <string>
#include <thread>

namespace psr {

/// NVIDIA Video Frame Generation: the pictures between two pictures of the stream made by a
/// neural network of NVIDIA's rather than by Distalink's own generator (see FrameGenerator),
/// through the optional NVIDIA module (nvidia/include/psr_nvidia.h). GeForce RTX 40 series and
/// later. The libraries it runs on are not Distalink's: they are fetched from NVIDIA when the
/// user asks for them (see app/VfgKit), and found in the folder given here.
///
/// A network is made for pictures of one size and precision, which takes from a third of a
/// second to a second or two: on a thread of its own, while the pictures go on being made by
/// Distalink's generator.
///
/// All calls: render thread, with the Direct3D device lock held.
class VideoFrameGen
{
public:
	enum class State
	{
		Off,     // not asked for
		Loading, // the network is on its way
		Ready,
		Failed   // it cannot run here: not tried again until something else is asked for
	};

	/// What the network is wanted for.
	struct Wanted
	{
		std::wstring folder;
		int width = 0;
		int height = 0;
		bool tenBit = false;
		int mode = PSR_NV_FRAMEGEN_MEDIUM;

		bool operator==(const Wanted &) const = default;
	};

	VideoFrameGen() = default;
	~VideoFrameGen();
	VideoFrameGen(const VideoFrameGen &) = delete;
	VideoFrameGen &operator=(const VideoFrameGen &) = delete;

	/// Asked once per picture: where the network for these pictures stands. Something else
	/// than what is there has it made anew (once the same thing has been wanted for a moment:
	/// a window being resized goes through many sizes).
	State Want(ID3D11Device *device, const Wanted &wanted);
	/// Gives everything back. A network that is still being loaded is not waited for (that
	/// takes up to a second or two, during which the device would be kept from the decoder,
	/// and the sound of the stream with it): it is given back by the first call after it is there.
	void Release();
	/// Waits for a network that is being loaded, and gives it back. Without the device's lock.
	void Finish();
	bool Ready() const { return generator_ != nullptr; }
	/// A network is on its way, wanted or not.
	bool Loading() const { return loader_.joinable(); }
	const Wanted &InUse() const { return inUse_; }

	/// The two pictures the next ones go between; follows: `previous` is what `current` was
	/// the time before.
	bool Pair(ID3D11Texture2D *previous, ID3D11Texture2D *current, bool follows);
	/// The picture at instant t (0 < t < 1) into a texture of the same size and format.
	bool Picture(float t, ID3D11Texture2D *output);
	/// What one of them takes, the usual one of the last fifteen (0: not known yet). Direct3D's own
	/// timers see nothing of the network's work; the caller is held for as long as it takes.
	double PictureMs() const;
	/// ...measured anew: what it took a while ago says nothing any more.
	void ForgetTime()
	{
		took_.clear();
		made_ = 0;
	}

private:
	/// Takes in the network whose loading is over, if there is one: `wanted` keeps it when it
	/// is that one; any other goes back at once.
	void Collect(const Wanted *wanted);
	void Drop();

	const PsrNvidiaApi *api_ = nullptr;
	PsrNvFrameGen *generator_ = nullptr;
	Wanted inUse_;
	Wanted asked_;         // what was last wanted, and since when
	int64_t askedMs_ = 0;
	bool failed_ = false;  // that very thing could not be made
	std::thread loader_;
	std::atomic<bool> loading_{ false };
	std::atomic<PsrNvFrameGen *> loaded_{ nullptr };
	Wanted loadingFor_;
	std::deque<double> took_;
	int made_ = 0;
};

} // namespace psr
