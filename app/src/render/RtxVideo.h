#pragma once

#include <windows.h>

#include <d3d11.h>

#include <string>

struct PsrNvContext;
struct PsrNvidiaApi;

namespace psr {

/// Distalink's optional NVIDIA module, loaded the first time it is asked for (it
/// then stays for the run); nullptr when it is not installed or was made for
/// another version. Loading it starts nothing of NVIDIA's: see RtxVideo::Init.
const PsrNvidiaApi *NvidiaModule();

/// Before NGX is shut down: its networks' libraries stay loaded until the program ends (each
/// time one is unloaded, it leaves some of what it had allocated behind).
void KeepNetworksLoaded();

/// One picture handed to DLSS.
struct DlssFrame
{
	ID3D11Texture2D *color = nullptr;  // SDR RGB picture (8 or 10 bits per colour), inWidth x inHeight
	ID3D11Texture2D *motion = nullptr; // RG16F, pixels of the input, current -> previous
	ID3D11Texture2D *depth = nullptr;  // one channel, same size as the input
	ID3D11Texture2D *output = nullptr; // outWidth x outHeight, created with unordered access
	int inWidth = 0;
	int inHeight = 0;
	int outWidth = 0;
	int outHeight = 0;
	/// 'K' (DLSS 4), 'M' or 'L' (DLSS 4.5); 0: the model NVIDIA recommends for
	/// this enlargement in a game (K below x2, which suits a video badly).
	char model = 0;
	/// Forget the previous pictures (first one, change of scene).
	bool reset = false;
	/// Time since the previous picture, 0 when unknown.
	float frameMs = 0;
	/// What a vector of `motion` is multiplied by to give pixels of the input.
	float motionScaleX = 1;
	float motionScaleY = 1;
};

/// NVIDIA's AI upscalers -- RTX Video Super Resolution driven directly, RTX
/// Video HDR and DLSS Super Resolution -- through Distalink's optional NVIDIA
/// module (nvidia/include/psr_nvidia.h).
///
/// Distalink itself contains no NVIDIA code: the module, distalink_nvidia.dll in
/// the "nvidia" folder next to the program, holds it. It is there in builds made
/// with NVIDIA's SDKs, or once it has been installed separately; without it,
/// every feature here reports "not available" and the driver's super resolution
/// and Distalink's own filters remain.
/// All calls: render thread, with the Direct3D device lock held.
class RtxVideo
{
public:
	RtxVideo() = default;
	~RtxVideo();
	RtxVideo(const RtxVideo &) = delete;
	RtxVideo &operator=(const RtxVideo &) = delete;

	/// Whether the module file is there (nothing is loaded by this).
	static bool ModuleInstalled();
	/// "missing", "installed", or "incompatible" (there, but not made for this
	/// version of Distalink, or it could not be loaded).
	static const char *ModuleState();

	/// Loads the module (once per run) and starts NVIDIA NGX on this device.
	/// dataDir: writable folder for NGX's own files. Returns true when NGX
	/// started; ask VsrAvailable / HdrAvailable / DlssAvailable for each feature.
	bool Init(ID3D11Device *device, ID3D11DeviceContext *context, const std::wstring &dataDir);
	void Shutdown();
	/// Shutdown between two streams: Init is to be called again for the next one.
	void GiveBack();
	bool Ready() const { return context_ != nullptr; }

	bool VsrAvailable() const { return vsrAvailable_; }
	/// Loads the network now (it takes a moment) so the first picture is not delayed.
	bool PrepareVsr();
	void ReleaseVsr();

	/// input: an SDR picture, 8 or 10 bits per colour. output: a texture of the
	/// same precision created with unordered access. quality: 1 (light) to 4 (ultra).
	bool Upscale(ID3D11Texture2D *input, const RECT &inputRect, ID3D11Texture2D *output, const RECT &outputRect, int quality);

	/// RTX Video HDR: an SDR picture turned into an HDR one.
	bool HdrAvailable() const { return hdrAvailable_; }
	/// input: an SDR picture (8 or 10 bits). output: same size, 10 bits per colour,
	/// created with unordered access; it receives HDR10 values (PQ, BT.2020).
	/// contrast, saturation: 0..200 (100 = neutral); middleGray: 10..100;
	/// peakNits: what the display can show, 400..2000.
	bool ToHdr(ID3D11Texture2D *input, ID3D11Texture2D *output, int width, int height, int contrast, int saturation, int middleGray,
			int peakNits);
	/// Frees the HDR network (the option was switched off).
	void ReleaseHdr();

	bool DlssAvailable() const { return dlssAvailable_; }
	/// Creates (or re-creates, when a size or the model changed) the network and
	/// runs it. false: DLSS cannot be used with these sizes; the caller falls
	/// back on another method and may try again with other sizes.
	bool Dlss(const DlssFrame &frame);
	/// The model the current network was created with: 'K', 'L' or 'M'.
	char DlssModel() const;
	/// Frees the network and its video memory (the method is no longer in use).
	void ReleaseDlss();

private:
	const PsrNvidiaApi *api_ = nullptr;
	PsrNvContext *context_ = nullptr;
	bool vsrAvailable_ = false;
	bool hdrAvailable_ = false;
	bool dlssAvailable_ = false;
};

} // namespace psr
