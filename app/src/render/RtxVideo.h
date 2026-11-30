#pragma once

#include <windows.h>

#include <d3d11.h>

#include <string>

struct NVSDK_NGX_Parameter;
struct NVSDK_NGX_Handle;

namespace psr {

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
};

/// NVIDIA's AI upscalers, driven directly through NGX:
///
///  - RTX Video Super Resolution (RTX Video SDK), made for compressed video:
///    the quality level is chosen here and the result does not depend on a
///    switch in the NVIDIA app;
///  - DLSS Super Resolution (DLSS SDK), made for games that hand it motion
///    vectors: used here with motion estimated from the video itself.
///
/// Each one is built only when its SDK is present in third_party/nvidia
/// (PSR_HAVE_RTX_VIDEO, PSR_HAVE_DLSS); otherwise it reports "not available".
/// All calls: render thread, with the Direct3D device lock held.
class RtxVideo
{
public:
	RtxVideo() = default;
	~RtxVideo();
	RtxVideo(const RtxVideo &) = delete;
	RtxVideo &operator=(const RtxVideo &) = delete;

	/// dataDir: writable folder for NGX's own files.
	/// Returns true when NGX started; ask VsrAvailable / DlssAvailable for each feature.
	bool Init(ID3D11Device *device, ID3D11DeviceContext *context, const std::wstring &dataDir);
	void Shutdown();

	bool VsrAvailable() const { return vsrAvailable_; }
	/// Loads the network now (it takes a moment) so the first picture is not delayed.
	bool PrepareVsr() { return EnsureVsrFeature(); }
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
	char DlssModel() const { return dlssModelInUse_; }
	/// Frees the network and its video memory (the method is no longer in use).
	void ReleaseDlss();

	/// False when the application was built without the corresponding SDK.
	static bool Compiled();
	static bool DlssCompiled();

private:
	bool EnsureVsrFeature();
	bool EnsureHdrFeature();
	bool EnsureDlssFeature(const DlssFrame &frame);

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	NVSDK_NGX_Parameter *parameters_ = nullptr;
	NVSDK_NGX_Handle *vsr_ = nullptr;
	bool initialised_ = false;
	bool vsrAvailable_ = false;
	bool vsrCreateFailed_ = false;
	int reportedFailures_ = 0;

	NVSDK_NGX_Handle *hdr_ = nullptr;
	bool hdrAvailable_ = false;
	bool hdrCreateFailed_ = false;
	int hdrReportedFailures_ = 0;

	// DLSS keeps its own parameter list: both features write under the same names.
	NVSDK_NGX_Parameter *dlssParameters_ = nullptr;
	NVSDK_NGX_Handle *dlss_ = nullptr;
	bool dlssAvailable_ = false;
	int dlssInWidth_ = 0, dlssInHeight_ = 0, dlssOutWidth_ = 0, dlssOutHeight_ = 0;
	char dlssModel_ = 0;
	char dlssModelInUse_ = 0;
	bool dlssFresh_ = false;
	// The last combination that could not be created: not tried again on every frame.
	int dlssFailedIn_[2] = { 0, 0 };
	int dlssFailedOut_[2] = { 0, 0 };
	char dlssFailedModel_ = 0;
	bool dlssFailedSet_ = false;
	int dlssReportedFailures_ = 0;
};

} // namespace psr
