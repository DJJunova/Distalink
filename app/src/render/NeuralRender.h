#pragma once

#include <windows.h>

#include <d3d11.h>

#include <atomic>
#include <string>
#include <thread>

struct PsrNvidiaApi;
struct PsrNvNeural;

namespace psr {

/// DLSS 5 (3D-Guided Neural Rendering): the light, the shadows and the materials of the stream's
/// picture drawn again by a neural network of NVIDIA's, through the optional NVIDIA module
/// (nvidia/include/psr_nvidia.h). GeForce RTX 50 series and later. The library it runs on is not
/// Distalink's: NVIDIA only gives it with the games that use it, and the user hands theirs over
/// (see app/Dlss5Kit); it is found in the folder given here.
///
/// It is made for games, which know their own motion and depth. Here the motion is the one
/// estimated from the pictures, and the depth a plane.
///
/// Starting it takes two or three seconds, nearly all of them NVIDIA NGX's own (it loads every
/// network it knows of): on a thread of its own. Nothing else is to be asked of NGX meanwhile
/// (RTX Video, DLSS): it would wait.
///
/// All calls: render thread, with the Direct3D device lock held.
class NeuralRender
{
public:
	/// One picture handed to it. All three textures have that size.
	struct Frame
	{
		ID3D11Texture2D *color = nullptr;  // SDR RGB picture, 8 or 10 bits per colour
		ID3D11Texture2D *motion = nullptr; // RG16F, pixels, current -> previous
		ID3D11Texture2D *output = nullptr; // same format as the picture
		int width = 0;
		int height = 0;
		float intensity = 1.0f; // 0..1
		int style = 0;          // 0..2
		bool reset = false;     // forget the previous pictures (first one, change of scene)
	};

	NeuralRender() = default;
	~NeuralRender();
	NeuralRender(const NeuralRender &) = delete;
	NeuralRender &operator=(const NeuralRender &) = delete;

	enum class State
	{
		Loading, // it is not there yet
		Ready,
		Failed   // it cannot run here with that library: not tried again until Stop
	};

	/// Where it stands with the library in `folder`.
	State Where(const std::wstring &folder);
	/// The same thing without the device's lock: it is settled, one way or the other.
	bool Settled(const std::wstring &folder) const { return (neural_ || failed_) && folder_ == folder; }
	/// Has it start with the library in `folder` (another one is given back first). dataDir: a
	/// writable folder for NGX's own files. width, height: of the pictures to come, as far as is
	/// known. done: set when it has started, or could not.
	void Start(ID3D11Device *device, ID3D11DeviceContext *context, const std::wstring &folder, const std::wstring &dataDir, int width, int height, HANDLE done);
	/// The one being started is the one wanted after all (Stop said it was not).
	void StillWanted(const std::wstring &folder) { wanted_ = pending_ && loadingFor_ == folder; }
	/// It is being started, wanted or not: nothing is to be asked of NGX.
	bool Loading() const { return loading_; }
	/// Waits until it is no longer. Without the device's lock.
	void Wait();
	/// There is something to give back.
	bool Started() const { return neural_ != nullptr || pending_; }
	/// Runs it on a picture. false: it cannot; it is then to be stopped.
	bool Render(const Frame &frame);
	/// Gives everything back. One that is still being started is not waited for: it is given
	/// back by the first call after it is there.
	void Stop();
	/// Waits for one that is being started, and gives it back. Without the device's lock.
	void Finish();

private:
	/// Takes in the one whose start is over, or gives it back when it is no longer wanted.
	void Collect();
	void Drop(PsrNvNeural *neural);

	const PsrNvidiaApi *api_ = nullptr;
	PsrNvNeural *neural_ = nullptr;
	std::wstring folder_; // what neural_ was started with, or could not be (failed_)
	bool failed_ = false;
	std::thread loader_;
	bool pending_ = false; // one was asked for, and has not been taken in
	bool wanted_ = false;  // ...and still is wanted
	std::atomic<bool> loading_{ false };
	std::atomic<PsrNvNeural *> loaded_{ nullptr };
	std::wstring loadingFor_;
};

} // namespace psr
