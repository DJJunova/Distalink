#pragma once

#include "render/FrameGen.h"
#include "render/MotionEstimator.h"
#include "render/RtxVideo.h"

#include <windows.h>

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wil/com.h>

#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct AVFrame;

namespace psr {

class D3DDevice;

/// Everything about the picture that can change while a stream is running.
struct RenderConfig
{
	std::string upscaler = "auto"; // auto, vsr_sdk, vsr_driver, dlss, sharp, lanczos, bicubic, bilinear, nearest
	int vsrQuality = 4;            // RTX Video SDK: 1 (light) .. 4 (ultra)
	std::string dlssModel = "auto"; // auto, k (DLSS 4), m, l (DLSS 4.5)
	/// With DLSS, what is shown where nothing moves or where the motion is
	/// unsure: auto (RTX VSR when possible, else Lanczos), lanczos, off (DLSS everywhere).
	std::string dlssStill = "auto";
	int sharpen = 0;               // 0..100
	std::string scaling = "fit";   // fit, fill, stretch
	int brightness = 0;            // -50..50
	int contrast = 0;
	int saturation = 0;
	int gamma = 0;
	int hue = 0;                   // degrees, -180..180
	int temperature = 0;           // -50 (cool) .. 50 (warm)
	std::string deband = "off";    // off, light, medium, strong
	int zoom = 100;                // percent of the framed size, 50..300
	/// auto: an HDR picture goes to the display as HDR when that display is in
	/// HDR mode; off: always converted to SDR.
	std::string hdrOutput = "auto";
	/// Precision of the picture from the conversion to the display: "8" bits,
	/// "10" bits, or "auto" (10 when the display shows them).
	std::string outputDepth = "8";
	/// RTX Video HDR: an SDR stream turned into HDR by the graphics card (HDR display only).
	bool rtxHdr = false;
	int rtxHdrContrast = 100;   // 0..200
	int rtxHdrSaturation = 100; // 0..200
	int rtxHdrMiddleGray = 50;  // 10..100
	int rtxHdrPeakNits = 0;     // 0: the display's own peak
	// What the display the window is on does, kept current by the owner.
	bool displayHdr = false;
	int displayBits = 8;
	int displayPeakNits = 0;     // 0: unknown
	int displaySdrWhiteNits = 0; // level Windows gives SDR white in HDR mode, 0: unknown
	std::string pacing = "latency"; // latency, balanced, smooth
	bool vsync = true;
	/// Frame generation: pictures shown for each picture of the stream, 1 (none)
	/// to 6. Never more than the display can show: see displayHz.
	int frameGen = 1;
	int displayHz = 0; // pictures per second of the display the window is on, 0: unknown
	int streamFps = 0; // pictures per second the stream was asked for, 0: unknown (measured then)
	bool compare = false;
	float compareSplit = 0.5f;
	// Development aids
	std::string debugView;    // "motion": show the estimated motion instead of the picture
	bool motionStats = false; // log figures about the estimated motion twice a second
	bool shotWindow = false;  // screenshots show the window as presented (framing, zoom, bars)
	bool forceHdr = false;    // behave as if the display were in HDR mode (to check the HDR path without one)
	/// A screenshot takes this generated picture of the interval (1 = the first
	/// after the previous picture of the stream) instead of the stream's own.
	int shotPhase = 0;
};

struct RenderStats
{
	double fps = 0;       // pictures of the stream shown per second
	/// Pictures shown per second, generated ones included (= fps without frame generation).
	double displayFps = 0;
	/// Frame generation: pictures shown per picture of the stream right now (1: none),
	/// and what it adds to the delay, in milliseconds.
	int frameGen = 1;
	double frameGenDelayMs = 0;
	/// GPU time frame generation takes per picture of the stream (the motion
	/// estimate when it is made for it, plus every generated picture).
	double frameGenGpuMs = 0;
	double renderMs = 0;  // CPU time spent submitting one frame
	double upscaleMs = 0; // GPU time of the upscaling stage
	double pacingDelayMs = 0;
	uint64_t framesPresented = 0;
	uint64_t framesDropped = 0;
	int sourceWidth = 0;
	int sourceHeight = 0;
	int outputWidth = 0;
	int outputHeight = 0;
	bool sourceHdr = false;
	std::string upscaler; // the method really in use
	std::string upscalerModel; // DLSS: the model in use ("K", "L", "M")
	std::string upscalerStill; // DLSS: the method shown where nothing moves ("vsr_sdk", "lanczos"), or empty
	/// false when an AI upscaler was asked for but the driver is not applying it.
	bool upscalerActive = true;
	/// What goes to the display: HDR10 or SDR, 8 or 10 bits per colour.
	bool outputHdr = false;
	int outputBits = 8;
	/// The HDR picture is made from an SDR stream by RTX Video HDR.
	bool rtxHdr = false;
};

/// Draws the decoded video into the main window's swap chain, underneath the
/// (transparent) web interface. Owns the render thread; every other method may
/// be called from any thread unless noted.
class Renderer
{
public:
	Renderer();
	~Renderer();
	Renderer(const Renderer &) = delete;
	Renderer &operator=(const Renderer &) = delete;

	/// rtxDataDir: writable folder for the RTX Video SDK's own files.
	bool Start(HWND window, D3DDevice *device, std::wstring rtxDataDir = {});
	/// Called on the main thread once the render thread knows what the graphics
	/// card can do (VsrSdkAvailable becomes meaningful).
	void SetCapabilitiesChanged(std::function<void()> callback) { capabilitiesChanged_ = std::move(callback); }
	/// Called on the main thread when Windows reports that the graphics device is
	/// gone (driver update or crash). Nothing more is drawn until the owner has
	/// stopped the renderer, recreated the device and started it again.
	void SetDeviceLost(std::function<void()> callback) { deviceLostCallback_ = std::move(callback); }
	bool DeviceLost() const { return deviceLost_; }
	/// Main thread: keeps dispatching window messages while the thread ends.
	void Stop();

	void Resize(int width, int height);
	void SetIdleColor(float red, float green, float blue);
	void SetConfig(const RenderConfig &config);
	/// false: forget the last picture and show the idle colour again.
	void SetStreaming(bool streaming);
	/// Takes ownership of the frame.
	void SubmitFrame(AVFrame *frame);

	RenderStats Stats() const;
	bool VsrDriverAvailable() const { return vsrDriverAvailable_; }
	/// RTX Video Super Resolution through the RTX Video SDK (direct control).
	bool VsrSdkAvailable() const { return vsrSdkAvailable_; }
	bool RtxPending() const { return rtxPending_; }
	void RequestRtxCapabilities();
	bool RequestStreamGraphics();
	/// Set once when "auto" gave up on the driver's VSR because it was not applied.
	bool TakeVsrInactiveNotice() { return vsrInactiveNotice_.exchange(false); }
	/// DLSS Super Resolution through the DLSS SDK, fed with estimated motion.
	bool DlssAvailable() const { return dlssAvailable_; }
	/// Set once when DLSS was asked for and could not run: another method took over.
	bool TakeDlssFailedNotice() { return dlssFailedNotice_.exchange(false); }
	/// RTX Video HDR (SDR to HDR) through the RTX Video SDK.
	bool RtxHdrAvailable() const { return rtxHdrAvailable_; }
	/// Set once when HDR output was wanted and the display path refused it: the
	/// picture is shown in SDR instead.
	bool TakeHdrFailedNotice() { return hdrFailedNotice_.exchange(false); }
	/// True once after frame generation was reduced because the graphics card
	/// could not produce the pictures in time.
	bool TakeFrameGenSlowNotice() { return fgSlowNotice_.exchange(false); }

	/// source: the console's own picture instead of the upscaled one.
	/// done runs on the main thread.
	void RequestScreenshot(std::filesystem::path file, bool source, std::function<void(bool, std::filesystem::path)> done);

private:
	struct QueuedFrame
	{
		AVFrame *frame = nullptr;
		int64_t arrivalUs = 0;
		int64_t dueUs = 0;
	};

	struct ShaderParams
	{
		float srcSize[4];
		float dstSize[4];
		float yuvOffset[4];
		float yuvRow0[4];
		float yuvRow1[4];
		float yuvRow2[4];
		float adjust[4];
		float misc[4];
		float dir[4];
		float extra[4];
	};

	struct Target
	{
		wil::com_ptr<ID3D11Texture2D> texture;
		wil::com_ptr<ID3D11RenderTargetView> view;
		wil::com_ptr<ID3D11ShaderResourceView> resource;
		int width = 0;
		int height = 0;
		bool unorderedAccess = false;
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	};

	void ThreadMain();
	bool CreateSwapChain();
	ID3D11RenderTargetView *WindowTarget();
	bool CreatePipeline();
	void ReleaseSizeDependent();
	void ReleasePipeline();
	void ApplyPendingResize();
	void DrawIdle();
	void DrawFrame(AVFrame *frame);
	void Present();
	/// Sleeps, then spins for the last fraction of a millisecond, until that instant.
	void WaitUntil(int64_t whenUs);
	/// The next picture of the stream is waiting and its time has come.
	bool NextPictureDue();
	DWORD FrameWaitMsLocked() const;
	AVFrame *TakeDueFrame();
	void TrimQueueLocked(size_t limit);
	void ClearQueue();

	/// format: 8 bits per colour (the default) or 10 (kWideFormat in the .cpp).
	bool EnsureTarget(Target &target, int width, int height, bool unorderedAccess = false,
			DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM);
	/// Gives the swap chain the precision and the colour space the picture needs:
	/// wide = 10 bits per colour, hdr = HDR10 (PQ, BT.2020). false: refused by
	/// the display path; the swap chain then stays as it was.
	bool EnsureOutput(bool wide, bool hdr);
	void ApplyColorSpace();
	bool EnsureSource(int width, int height, bool tenBit, bool software);
	bool UploadSoftwareFrame(AVFrame *frame, bool tenBit);
	void UpdateColorMatrix(const AVFrame *frame, bool tenBit);
	/// blend: the result is laid over what the target holds, by its alpha.
	void RunPass(ID3D11PixelShader *shader, ID3D11ShaderResourceView *tex0, ID3D11ShaderResourceView *tex1, ID3D11RenderTargetView *target,
			int targetWidth, int targetHeight, const ShaderParams &params, const D3D11_VIEWPORT *viewport = nullptr, bool blend = false);
	std::string EffectiveUpscaler(const RenderConfig &config, int sourceWidth, int sourceHeight, int outWidth, int outHeight) const;

	// RTX Video Super Resolution (or Intel VPE) through the Direct3D 11 video processor.
	bool EnsureVideoProcessor(int inWidth, int inHeight, bool tenBit, int outWidth, int outHeight);
	bool BlitVideoProcessor(ID3D11Texture2D *texture, UINT slice);
	void ReleaseVideoProcessor();

	// DLSS, with the motion between pictures estimated here.
	/// separate: leave the DLSS picture in dlssOutput_ (it will be laid over
	/// another one) instead of producing the final picture in scaled_.
	bool RunDlss(const RenderConfig &config, int width, int height, int outWidth, int outHeight, bool separate);
	bool EnsureDlssDepth(int width, int height);
	void StopDlss();

	void BeginGpuTimer();
	void EndGpuTimer();
	void PollGpuTimer();
	struct ScreenshotRequest;
	/// Saves the screenshots of the list from the copies the frame just drawn made.
	void HandleScreenshot(std::vector<ScreenshotRequest> &requests);
	/// Answers "failed" to the screenshots that no picture will come to fulfil.
	void FailScreenshots();
	/// The graphics device is gone (driver restarted, card removed): told once.
	void ReportDeviceLost(HRESULT hr);

	HWND window_ = nullptr;
	D3DDevice *device_ = nullptr;
	std::thread thread_;
	std::atomic<bool> running_{ false };
	std::atomic<bool> stopping_{ false };
	std::atomic<bool> streaming_{ false };
	HANDLE frameEvent_ = nullptr;
	HANDLE wakeEvent_ = nullptr;

	// ---- shared with other threads
	mutable std::mutex stateMutex_;
	RenderConfig config_;
	float idleColor_[4] = { 0.925f, 0.933f, 0.949f, 1.0f };
	int pendingWidth_ = 0;
	int pendingHeight_ = 0;
	bool resizePending_ = false;
	bool redrawPending_ = true;
	RenderStats stats_;
	struct ScreenshotRequest
	{
		std::filesystem::path file;
		bool source = false;
		std::function<void(bool, std::filesystem::path)> done;
	};
	std::vector<ScreenshotRequest> screenshots_;

	std::mutex queueMutex_;
	enum class Pacing { Latency, Balanced, Smooth };
	Pacing pacing_ = Pacing::Latency;
	std::deque<QueuedFrame> queue_;
	int64_t lastArrivalUs_ = 0;
	int64_t lastDueUs_ = 0;
	std::deque<int64_t> arrivals_; // when the last pictures came in, to measure their cadence
	double intervalUs_ = 16667.0;
	double jitterUs_ = 0.0;
	std::atomic<uint64_t> dropped_{ 0 };

	// ---- render thread only
	wil::com_ptr<IDXGISwapChain1> swapChain_;
	wil::com_ptr<ID3D11RenderTargetView> windowTarget_;
	HANDLE frameLatencyWaitable_ = nullptr;
	UINT swapChainFlags_ = 0;
	int backWidth_ = 0;
	int backHeight_ = 0;
	// What the swap chain currently carries (see EnsureOutput).
	bool outputWide_ = false;
	bool outputHdr_ = false;
	// Refused once by the display path: not asked again during this stream.
	bool wideRefused_ = false;
	bool hdrRefused_ = false;
	std::atomic<bool> hdrFailedNotice_{ false };
	/// The graphics card lets NVIDIA's upscalers write 10-bit pictures.
	bool wideWritable_ = false;
	/// This frame's working precision, and whether NVIDIA's upscalers can take
	/// this kind of picture (10 bits, HDR10 values).
	DXGI_FORMAT workFormat_ = DXGI_FORMAT_B8G8R8A8_UNORM;
	bool vsrUsable_ = true;
	bool dlssUsable_ = true;

	wil::com_ptr<ID3D11VertexShader> vertexShader_;
	wil::com_ptr<ID3D11PixelShader> psConvert_;
	wil::com_ptr<ID3D11PixelShader> psBilinear_;
	wil::com_ptr<ID3D11PixelShader> psNearest_;
	wil::com_ptr<ID3D11PixelShader> psBicubic_;
	wil::com_ptr<ID3D11PixelShader> psLanczos_;
	wil::com_ptr<ID3D11PixelShader> psFinal_;
	wil::com_ptr<ID3D11PixelShader> psHybrid_;
	wil::com_ptr<ID3D11SamplerState> samplerLinear_;
	wil::com_ptr<ID3D11SamplerState> samplerPoint_;
	wil::com_ptr<ID3D11RasterizerState> rasterizer_;
	wil::com_ptr<ID3D11BlendState> blend_;
	wil::com_ptr<ID3D11DepthStencilState> depth_;
	wil::com_ptr<ID3D11Buffer> paramsBuffer_;

	// The current picture as planes the shaders can read.
	wil::com_ptr<ID3D11Texture2D> sourceTexture_;
	wil::com_ptr<ID3D11ShaderResourceView> sourceLuma_;
	wil::com_ptr<ID3D11ShaderResourceView> sourceChroma_;
	int sourceWidth_ = 0;
	int sourceHeight_ = 0;
	bool sourceTenBit_ = false;
	bool sourceSoftware_ = false;
	std::vector<uint8_t> uploadScratch_;

	Target rgb_;    // stream resolution
	Target temp_;   // output width x stream height (Lanczos first pass)
	Target scaled_; // output resolution
	Target hdr_;    // output resolution, HDR10: what RTX Video HDR makes of scaled_
	Target shot_;   // the picture as displayed, drawn only when a screenshot is asked for
	Target shotSource_; // the stream's own picture as an ordinary 8-bit image, for a "source" screenshot
	bool shotReady_ = false;
	bool shotSourceReady_ = false;
	std::atomic<bool> rtxHdrAvailable_{ false };
	bool rtxHdrFailed_ = false;
	bool haveScaled_ = false;
	RECT lastDestRect_{};

	float yuvOffset_[4] = {};
	float yuvRows_[3][4] = {};
	int matrixKey_ = -1;
	bool sourceHdr_ = false;
	// How the picture's colours are coded (601, 709 or 2020; studio or full range):
	// the driver's own scaler is told the same thing as the shaders.
	int sourceStandard_ = 709;
	bool sourceFullRange_ = false;

	wil::com_ptr<ID3D11VideoDevice> videoDevice_;
	wil::com_ptr<ID3D11VideoContext> videoContext_;
	wil::com_ptr<ID3D11VideoProcessorEnumerator> vpEnumerator_;
	wil::com_ptr<ID3D11VideoProcessor> videoProcessor_;
	wil::com_ptr<ID3D11VideoProcessorOutputView> vpOutputView_;
	struct VpInputView
	{
		ID3D11Texture2D *texture = nullptr;
		UINT slice = 0;
		wil::com_ptr<ID3D11VideoProcessorInputView> view;
	};
	std::vector<VpInputView> vpInputViews_;
	int vpInWidth_ = 0, vpInHeight_ = 0, vpOutWidth_ = 0, vpOutHeight_ = 0;
	bool vpTenBit_ = false;
	int vpStandard_ = 0;
	bool vpFullRange_ = false;
	ID3D11Texture2D *vpOutputTexture_ = nullptr;
	bool vsrDriverAvailable_ = false;
	bool vsrFailed_ = false;
	bool vsrJudgedInactive_ = false;
	int vsrSamples_ = 0;
	double vsrGpuMsSum_ = 0;
	std::atomic<bool> vsrInactiveNotice_{ false };

	// RTX Video SDK (NGX)
	RtxVideo rtx_;
	std::wstring rtxDataDir_;
	std::atomic<bool> rtxPending_{ false };
	std::atomic<bool> rtxRequested_{ false };
	std::atomic<bool> vsrSdkAvailable_{ false };
	bool vsrSdkFailed_ = false;

	// DLSS
	MotionEstimator motion_;
	Target dlssOutput_; // when DLSS works at another size than the output
	char dlssAutoModel_ = 'L'; // what "auto" stands for during this stream
	bool dlssStillLight_ = false; // this card is too slow for RTX VSR on top of DLSS
	int dlssSlowFrames_ = 0;
	ID3D11ShaderResourceView *dlssTrust_ = nullptr; // this frame's, owned by motion_
	int dlssTargetWidth_ = 0;
	int dlssTargetHeight_ = 0;
	std::string upscalerStill_;
	wil::com_ptr<ID3D11Texture2D> dlssDepth_;
	int dlssDepthWidth_ = 0;
	int dlssDepthHeight_ = 0;
	std::atomic<bool> dlssAvailable_{ false };
	std::atomic<bool> dlssFailedNotice_{ false };
	bool dlssFailed_ = false;
	bool dlssInUse_ = false;
	int64_t lastDlssFrameUs_ = 0;
	int motionStatsCountdown_ = 0;
	std::string upscalerModel_;

	bool preparedForStream_ = false;
	bool timerPeriodSet_ = false;
	std::function<void()> capabilitiesChanged_;
	std::function<void()> deviceLostCallback_;
	std::atomic<bool> deviceLost_{ false };

	struct GpuQuery
	{
		wil::com_ptr<ID3D11Query> disjoint;
		wil::com_ptr<ID3D11Query> begin;
		wil::com_ptr<ID3D11Query> end;
		bool pending = false;
	};
	GpuQuery gpuQueries_[4];
	/// The same measurement for other stages: a few queries in turn, read back
	/// without ever waiting for the graphics card.
	struct GpuTimer
	{
		GpuQuery queries[4];
		int index = 0;
		bool open = false;
		double ms = 0; // smoothed
	};
	void BeginGpu(GpuTimer &timer);
	void EndGpu(GpuTimer &timer);
	void PollGpu(GpuTimer &timer);
	GpuTimer fgMotionTimer_;  // the motion estimate, when frame generation asks for it
	GpuTimer fgPictureTimer_; // one generated picture
	bool fgOwnMotion_ = false;

	// Frame generation
	FrameGenerator frameGen_;
	Target fgPrevious_;  // the previous picture of the stream, as it was shown
	Target fgPicture_;   // the picture being generated
	bool fgHavePrevious_ = false;
	bool fgFailed_ = false;      // could not start on this graphics card: not tried again
	int fgCeiling_ = 6;          // lowered during a stream when the card cannot keep the pace
	int fgLateCycles_ = 0;
	std::atomic<bool> fgSlowNotice_{ false };
	bool motionThisFrame_ = false; // the motion of the current picture is already estimated (DLSS did it)
	int64_t lastMotionUs_ = 0;
	HANDLE paceTimer_ = nullptr;
	uint64_t shownPictures_ = 0;
	int shownWindowPictures_ = 0;
	double displayFps_ = 0;
	int fgFactorInUse_ = 1;
	double fgDelayMs_ = 0;
	int gpuQueryIndex_ = 0;
	bool gpuTimerOpen_ = false;
	double upscaleGpuMs_ = 0;

	uint64_t presented_ = 0;
	int64_t fpsWindowStartUs_ = 0;
	int fpsWindowFrames_ = 0;
	double fps_ = 0;
	double renderMs_ = 0;
	std::string effectiveUpscaler_;
	bool upscalerActive_ = true;
	bool occluded_ = false;
};

} // namespace psr
