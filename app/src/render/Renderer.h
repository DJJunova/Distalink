#pragma once

#include "render/Cadence.h"
#include "render/DisplayPacer.h"
#include "render/RefreshClock.h"
#include "render/FrameGen.h"
#include "render/MotionEstimator.h"
#include "render/Reflex.h"
#include "render/ReflexWatch.h"
#include "render/RtxVideo.h"
#include "render/Upscalers.h"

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
	std::string upscaler = "auto"; // auto, vsr_sdk, vsr_driver, dlss, fsr, xess, sharp, lanczos, bicubic, bilinear, nearest
	int vsrQuality = 4;            // RTX Video SDK: 1 (light) .. 4 (ultra)
	std::string dlssModel = "auto"; // auto, k (DLSS 4), m, l (DLSS 4.5)
	std::string fsrVersion = "auto"; // auto (what the card offers: FSR 4 on Radeon), 3 (FSR 3.1)
	/// With DLSS, FSR or XeSS, what enlarges the picture before the technology
	/// steadies it: auto (RTX VSR when possible, else Lanczos), lanczos, off (nothing:
	/// the technology enlarges by itself).
	std::string enlargeBefore = "auto";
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
	/// The stream is HDR10 only to carry 10 bits per colour: it is shown as SDR,
	/// exactly as an SDR stream would be (its levels brought back to SDR), whatever
	/// the display.
	bool keepSdr = false;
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
	/// NVIDIA Reflex (see Reflex.h): the driver's low latency mode, and the graphics
	/// card kept at its highest clock while the stream is shown.
	bool reflex = false;
	/// Frame generation: pictures shown for each picture of the stream, 1 (none)
	/// to 6. Never more than the display can show: see displayHz.
	int frameGen = 1;
	/// Frame generation follows the game's own cadence: when the console sends each
	/// picture of the game several times (a game at 30 pictures per second inside
	/// a 60 per second stream), the pictures generated are spread between two
	/// pictures of the game, not between a picture and its copy.
	bool frameGenCadence = true;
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
	/// Every picture shown for the pictures of a test playback numbered first,
	/// first + step ... (count of them), the generated ones included, is saved in
	/// this folder as "p<picture>_j<phase>_n<pictures shown for it>_r<pictures of
	/// the stream it stands for>.raw" (phase 0: the stream's own picture).
	std::wstring shotSeriesDir;
	int64_t shotSeriesFirst = 0;
	int64_t shotSeriesCount = 0;
	int shotSeriesStep = 1;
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
	/// Pictures per second the game itself produces, when frame generation found
	/// that the stream carries each of them several times; 0 otherwise.
	double gameFps = 0;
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
	/// NVIDIA Reflex is in use for this stream.
	bool reflex = false;
	/// Pictures shown since the stream began, generated ones included, and generated
	/// pictures given up: the next picture of the stream was already there, or the
	/// display was a refresh behind (see Renderer::DrawFrame).
	uint64_t picturesShown = 0;
	uint64_t picturesGivenUp = 0;
	/// With frame generation: how long after their time the pictures of the stream
	/// were presented, summed (microseconds), and how many of them that is.
	int64_t frameGenWaitUs = 0;
	uint64_t frameGenWaits = 0;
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
	/// NVIDIA's technologies / those of the Direct3D 12 module (FSR, XeSS) have not
	/// been looked for yet: each set is loaded the first time something needs it.
	bool RtxPending() const { return rtxPending_; }
	bool UpscalersPending() const { return upscalersPending_; }
	/// Looks for all of them (the settings show what this graphics card can do).
	void RequestRtxCapabilities();
	/// Looks for those the stream's settings call for. true: there was something to
	/// look for, and the capabilities-changed callback follows.
	bool RequestStreamGraphics();
	/// Set once when "auto" gave up on the driver's VSR because it was not applied.
	bool TakeVsrInactiveNotice() { return vsrInactiveNotice_.exchange(false); }
	/// DLSS Super Resolution through the DLSS SDK, fed with estimated motion.
	bool DlssAvailable() const { return dlssAvailable_; }
	/// AMD FSR and Intel XeSS, by the optional Direct3D 12 module (see UpscalersPending).
	bool FsrAvailable() const { return fsrAvailable_; }
	bool XessAvailable() const { return xessAvailable_; }
	/// DLSS, FSR or XeSS could not run with this stream / proved too slow for this
	/// graphics card: another method took over, and the user should be told once.
	/// (which one it was: "dlss", "fsr" or "xess"; empty: nothing to tell)
	std::string TakeTechnologyFailedNotice();
	std::string TakeTemporalSlowNotice();
	/// "FSR 3.1.6", "XeSS 2.0.2": what the module's technologies are on this card ("" when absent).
	std::string FsrName() const;
	std::string XessName() const;
	/// RTX Video HDR (SDR to HDR) through the RTX Video SDK.
	bool RtxHdrAvailable() const { return rtxHdrAvailable_; }
	/// Set once when HDR output was wanted and the display path refused it: the
	/// picture is shown in SDR instead.
	bool TakeHdrFailedNotice() { return hdrFailedNotice_.exchange(false); }
	/// True once after frame generation was reduced because the graphics card
	/// could not produce the pictures in time.
	bool TakeFrameGenSlowNotice() { return fgSlowNotice_.exchange(false); }
	/// NVIDIA Reflex was asked for and this card's driver does not offer it: told once.
	bool TakeReflexMissingNotice() { return reflexMissingNotice_.exchange(false); }
	/// false once it is known that NVIDIA Reflex cannot be used on this graphics
	/// card (it is looked for the first time a stream asks for it).
	bool ReflexUsable() const { return !reflexMissing_; }

	/// source: the console's own picture instead of the upscaled one.
	/// done runs on the main thread.
	void RequestScreenshot(std::filesystem::path file, bool source, std::function<void(bool, std::filesystem::path)> done);

	/// While set, receives a small copy of the stream's picture (BGRA, kProbeWidth
	/// x kProbeHeight, an SDR picture whatever the stream) about four times a
	/// second, including while the window is minimised. Called on the render thread.
	using PictureProbe = std::function<void(const uint8_t *bgra, int width, int height, int stride)>;
	void SetPictureProbe(PictureProbe probe);
	static constexpr int kProbeWidth = 64;
	static constexpr int kProbeHeight = 36;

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
	/// Loads RTX Video Super Resolution's network for the stream that starts, once
	/// it is known whether NVIDIA's SDK is there (see prepareVsr_).
	void PrepareStreamVsr();
	bool CreateSwapChain();
	ID3D11RenderTargetView *WindowTarget();
	bool CreatePipeline();
	void ReleaseSizeDependent();
	void ReleasePipeline();
	void ApplyPendingResize();
	void DrawIdle();
	/// judged: the picture was already measured for the game's cadence (it was
	/// taken from the queue by the turn before: see SkipRepeatedPictures).
	void DrawFrame(AVFrame *frame, bool judged = false);
	/// own: the presentation of the stream's own picture (NVIDIA Reflex is told of
	/// it), not of a generated picture or of the idle colour.
	void Present(bool own = false);
	// NVIDIA Reflex (see Reflex.h and ReflexWatch.h)
	bool OpenReflex();
	uint32_t ReflexWanted(const RenderConfig &config);
	void UpdateReflex(const RenderConfig &config);
	void StopReflex();
	void PauseReflex();
	void ReflexSleep();
	void ReportReflex();
	/// In step with the display: waits until it has taken the last presentation.
	void WaitForRoom(bool vsync);
	bool EnsureDoneFence();
	bool WaitDone();
	void RestartPacer(int mode, bool anew = false);
	void PacerGaveUp();
	DisplayPacer::Clock ReadDisplayClock(int64_t nowUs, int displayHz);
	void ReportDisplayRhythm();
	/// Sleeps, then spins for the last fraction of a millisecond, until that instant.
	void WaitUntil(int64_t whenUs);
	void WaitAbout(int64_t whenUs);
	/// The next picture of the stream is waiting and its time has come.
	bool NextPictureDue();
	/// When the picture that waits is to be shown (0: none waits).
	int64_t NextDueUs();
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
	/// The picture's planes where the shaders read them (sourceLuma_ / sourceChroma_).
	/// Done once per picture, whoever asks first.
	bool LoadSource(AVFrame *frame, int width, int height, bool tenBit);
	/// The picture is about to be freed: what was loaded from it is no longer "its".
	void ForgetSource(const AVFrame *frame);
	/// The probe (see SetPictureProbe): hands over the copies that are ready, and
	/// makes a new one of this picture when its time has come.
	void RunProbe(AVFrame *frame, int width, int height, bool tenBit);
	/// An HDR10 stream shown as SDR, its planes loaded: reads what the graphics card
	/// has measured of the brightest light of the pictures before, follows it over
	/// time into toneKnee_ / tonePeak_, and asks for this picture's measurement.
	void MeasurePeak(int width, int height);
	void ResetPeak();
	/// The same for a picture that is not drawn (window minimised).
	void ProbeHidden(AVFrame *frame);

	// Frame generation that follows the game's own cadence (see CadenceDetector).
	/// Pictures shown per picture of the stream: what was asked for, within what
	/// the display shows and what this graphics card proved able to make in time.
	int FrameGenFactor(const RenderConfig &config, double intervalUs) const;
	struct CadenceRead;
	/// Asks the graphics card how much this picture differs from the one measured
	/// before it; the answer is read later (ReadMeasure). skipped: pictures of the
	/// stream never seen since that one. false: nothing was asked (the first
	/// picture, or too many answers still awaited).
	bool IssueMeasure(AVFrame *frame, int width, int height, bool tenBit, int skipped);
	/// The oldest answer awaited, if the graphics card has it. 1: read (entry says
	/// which picture it was about), 0: not ready, -1: lost.
	int ReadMeasure(double &change, CadenceRead &entry);
	/// What this picture is, by the cadence found so far (its measurement is asked
	/// for here and reaches the detector a picture or two later).
	CadenceDetector::Kind JudgePicture(AVFrame *frame, int width, int height, bool tenBit);
	/// A repeated picture the cadence announced: there is nothing to do with it.
	bool ExpectedRepeat(CadenceDetector::Kind kind) const;
	/// During the generation: the pictures of the stream that are waiting, as long
	/// as they repeat the one being shown, are taken and given up. false: one of
	/// them is something else; it is kept (heldFrame_) to be drawn next. width,
	/// height, tenBit, format: those of the picture being shown (AVFrame::format).
	bool SkipRepeatedPictures(int width, int height, bool tenBit, int format);
	/// The next picture of the stream if its time has come, without waiting.
	AVFrame *TakeWaitingFrame();
	void CountRepeatedPicture();
	/// The pictures per second when none was shown for a while: the figures are
	/// brought down to what really was shown (a stream that stalls, a hidden window).
	void ExpireFigures();
	void ReportCadence();
	void StopCadence();
	/// Development aids (a test scene whose exact motion is known): that motion
	/// instead of the one estimated for this picture, and the motion used written
	/// beside the pictures of a series.
	void LoadExactMotion(int64_t picture);
	void SaveMotion(const std::wstring &folder, int64_t picture);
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
	/// DLSS enlarging the stream's picture by itself. picture: the number a test
	/// playback gave this picture (-1: none), for the exact motion of a test scene
	/// (see LoadExactMotion).
	bool RunDlss(const RenderConfig &config, int width, int height, int outWidth, int outHeight, int64_t picture);
	/// The motion between the last picture and this one, for an upscaler that gathers
	/// pictures over time (DLSS, FSR, XeSS). picture: the number a test playback gave
	/// this picture (-1: none), for the exact motion of a test scene. frameMs: time
	/// since the last picture it was called for, 0 when unknown.
	bool EstimateForUpscaler(int width, int height, int64_t picture, MotionEstimator::Result &motion, float &frameMs);
	/// FSR or XeSS, by the optional module: rgb_ enlarged into scaled_.
	bool RunModuleUpscaler(const RenderConfig &config, const std::string &method, int width, int height, int outWidth, int outHeight,
			int64_t picture);
	void StopModuleUpscaler();
	/// The module of FSR and XeSS, started for the stream that uses it (it is not kept otherwise).
	bool StartModule();
	/// DLSS, FSR or XeSS at the picture's own size, over what another method has
	/// just enlarged into scaled_ (which then holds the result).
	bool RunTemporalPass(const RenderConfig &config, const std::string &method, int width, int height, int outWidth, int outHeight,
			int64_t picture);
	/// A window being resized: a technology set up for one size would be rebuilt at
	/// every size it goes through. false: the size changed too recently, it waits.
	bool TemporalSizeSettled(int outWidth, int outHeight);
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
	/// A presentation was made since the last wait on that handle: there is a
	/// signal to wait for.
	bool presentedSinceWait_ = true;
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
	wil::com_ptr<ID3D11PixelShader> psLumaReduce_;
	wil::com_ptr<ID3D11PixelShader> psLumaChange_;
	wil::com_ptr<ID3D11PixelShader> psPeak_;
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
	/// The picture whose planes sourceTexture_ holds (see LoadSource).
	const AVFrame *sourceOf_ = nullptr;
	std::vector<uint8_t> uploadScratch_;

	// The probe: a small copy of the picture for whoever watches the stream.
	PictureProbe probe_; // stateMutex_
	std::atomic<bool> probing_{ false };
	std::atomic<bool> probeFresh_{ false }; // a watcher was just set: copies asked for before it are not for it
	Target probeMid_;
	Target probeSmall_;
	struct ProbeRead
	{
		wil::com_ptr<ID3D11Texture2D> staging;
		bool pending = false;
	};
	ProbeRead probeReads_[2];
	int probeNext_ = 0;
	int64_t lastProbeUs_ = 0;

	// An HDR10 stream shown as SDR: the brightest light of its pictures, measured on
	// a coarse grid and read back a picture or two later without ever waiting for
	// the graphics card (see MeasurePeak), sets the shoulder its highlights get.
	Target peakGrid_;
	struct PeakRead
	{
		wil::com_ptr<ID3D11Texture2D> staging;
		bool pending = false;
		int64_t issuedUs = 0; // when its picture was measured
	};
	PeakRead peakReads_[3];
	int peakNext_ = 0;
	bool peakInUse_ = false;
	/// The peak followed over time, in SDR whites (1: nothing above white), and the
	/// time of the picture it was last moved by.
	double peakFollowed_ = 1.0;
	int64_t peakFollowedUs_ = 0;
	/// What the conversion is given: where the shoulder starts (1: no shoulder) and
	/// the light it brings to white, both in SDR whites.
	float toneKnee_ = 1.0f;
	float tonePeak_ = 1.0f;
	int64_t toneLoggedUs_ = 0;
	float toneLoggedKnee_ = 1.0f;
	std::vector<float> peakCells_;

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

	// The upscalers of the optional Direct3D 12 module (FSR, XeSS), on any graphics
	// card: looked for the first time a stream or the settings need to know, then
	// started only for the streams that use them.
	Upscalers upscalers_;
	std::atomic<bool> upscalersPending_{ false };
	std::atomic<bool> upscalersRequested_{ false };
	std::string fsrName_, xessName_; // (stateMutex_)
	std::atomic<bool> fsrAvailable_{ false };
	std::atomic<bool> xessAvailable_{ false };
	std::atomic<bool> copyAvailable_{ false };
	bool moduleFailed_ = false; // one of them failed during this stream: not tried again
	bool moduleInUse_ = false;

	// RTX Video SDK (NGX)
	RtxVideo rtx_;
	std::wstring rtxDataDir_;
	std::atomic<bool> rtxPending_{ false };
	std::atomic<bool> rtxRequested_{ false };
	std::atomic<bool> vsrSdkAvailable_{ false };
	bool vsrSdkFailed_ = false;

	// NVIDIA Reflex
	Reflex reflex_;
	ReflexWatch reflexWatch_;
	std::atomic<bool> reflexMissing_{ false }; // looked for on this device, and not there
	std::atomic<bool> reflexMissingNotice_{ false };
	uint32_t reflexFlags_ = 0;       // what the driver was last asked for (PSR_NV_REFLEX_*, 0: nothing)
	uint32_t reflexPausedFlags_ = 0; // what it was asked for when the window was hidden (0: it was not)
	bool reflexMarkers_ = false;     // the driver is told of each picture's moments
	uint64_t reflexFrame_ = 0;       // number of the picture being made (it only ever goes up)
	bool reflexBegun_ = false;       // that picture was begun under the driver's low latency mode
	bool reflexSleepDue_ = false;    // a picture was presented: the driver's wait comes before the next
	bool reflexHeld_ = false;        // the driver held this stream's pictures back: its low latency mode is left out
	bool reflexCardBusy_ = false;    // the card's own work takes about all the time the stream gives it
	int64_t reflexPresentKeptUs_ = 0; // what this picture's presentations kept it back
	int64_t reflexCheckUs_ = 0;      // when to read what the driver made of the request (0: done)
	int64_t reflexSinceUs_ = 0;      // (development aid: when this stream first asked for it)
	// (for the log: what the driver's wait took, and what the driver kept back, since the stream began)
	int64_t reflexSleepSumUs_ = 0;
	int64_t reflexSleepMaxUs_ = 0;
	int64_t reflexKeptSumUs_ = 0;
	int reflexSleeps_ = 0;
	int64_t reflexReportUs_ = 0;
	/// The last picture of the stream was not drawn: the window was hidden.
	bool wasHidden_ = false;

	// DLSS
	MotionEstimator motion_;
	Target dlssOutput_; // when DLSS works at another size than the output
	Target temporal_;       // what DLSS, FSR or XeSS writes when it follows the enlargement (then swapped with scaled_)
	Target temporalMotion_; // the motion at the size of the enlarged picture
	bool temporalOff_ = false; // too slow on this card during this stream: given up
	int temporalSlowFrames_ = 0;
	int temporalWidth_ = 0, temporalHeight_ = 0; // the size it last saw, and since when
	int64_t temporalSizeUs_ = 0;
	bool temporalWaited_ = false; // it sat a size change out: what it remembers is stale
	std::string upscalerStill_;
	wil::com_ptr<ID3D11Texture2D> dlssDepth_;
	int dlssDepthWidth_ = 0;
	int dlssDepthHeight_ = 0;
	std::atomic<bool> dlssAvailable_{ false };
	std::string technologyFailedNotice_, temporalSlowNotice_; // (stateMutex_) the technology each is about
	/// Counts the changes of what the user chose for these technologies (which one,
	/// its model or version, what enlarges before it): "could not run" and "too slow"
	/// were said of one choice, another is tried afresh.
	std::atomic<uint32_t> temporalChoices_{ 0 };
	uint32_t temporalChoiceSeen_ = 0;
	bool dlssFailed_ = false;
	bool dlssInUse_ = false;
	int64_t lastDlssFrameUs_ = 0;
	int motionStatsCountdown_ = 0;
	std::string upscalerModel_;

	bool preparedForStream_ = false;
	/// The stream that started still wants RTX Video Super Resolution's network
	/// loaded: done as soon as it is known whether NVIDIA's SDK is there.
	bool prepareVsr_ = false;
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
	GpuTimer fgMotionTimer_;  // what frame generation does once per interval: the motion (unless DLSS had it estimated) and the generator's set-up
	GpuTimer fgPictureTimer_; // one generated picture
	/// The motion estimate when DLSS asks for it and frame generation builds on
	/// it too (it is then made for both, at four times the cost): timed apart,
	/// so that it is not held against DLSS.
	GpuTimer sharedMotionTimer_;
	double sharedMotionMs_ = 0; // its part of this picture's upscaling time (0: none)

	// Frame generation
	FrameGenerator frameGen_;
	Target fgPrevious_;  // the previous picture of the stream, as it was shown
	Target fgPicture_;   // the picture being generated
	bool fgHavePrevious_ = false;
	bool fgPreviousHdr_ = false; // fgPrevious_ holds HDR10 values (PQ, BT.2020), not SDR ones
	bool fgFailed_ = false;      // could not start on this graphics card: not tried again
	int fgCeiling_ = 6;          // lowered during a stream when the card cannot keep the pace
	int fgLateCycles_ = 0;
	std::atomic<bool> fgSlowNotice_{ false };
	bool motionThisFrame_ = false; // the motion of the current picture is already estimated (DLSS did it)
	bool motionBothSides_ = false; // this picture's estimate is also for frame generation (see MotionEstimator::Estimate)
	int64_t lastMotionUs_ = 0;
	HANDLE paceTimer_ = nullptr;
	uint64_t shownPictures_ = 0;
	uint64_t fgGivenUp_ = 0; // generated pictures not shown: the next picture of the stream was there, or a refresh was won back
	int64_t fgWaitSumUs_ = 0; // from the time each picture of the stream was due to its presentation, summed
	uint64_t fgWaitCount_ = 0;
	double fgMeasuredDelayMs_ = 0; // the same, per picture, smoothed: the delay the generation adds
	int fgCatchUpHold_ = 0;   // intervals left before a refresh may be won back again (see DrawFrame)
	int64_t fgTurnUs_ = 0;    // when pictures were last generated from (0: not yet): a pause starts the generator anew
	int shownWindowPictures_ = 0;
	double displayFps_ = 0;
	int fgFactorInUse_ = 1;
	double fgDelayMs_ = 0;

	// Frame generation following the game's cadence
	CadenceDetector cadence_;
	Target cadenceLuma_[2];  // this picture's luma averaged over 8 x 8 pixels, and the one before
	int cadenceCurrent_ = 0;
	bool cadenceHavePrevious_ = false;
	Target cadenceGrid_;     // what PSLumaChange makes of the two
	static constexpr int kCadenceGridWidth = 16;
	static constexpr int kCadenceGridHeight = 9;
	/// The answers still awaited from the graphics card, oldest first (a ring).
	struct CadenceRead
	{
		wil::com_ptr<ID3D11Texture2D> staging;
		int skipped = 0;    // pictures of the stream never seen before this one
		int unmeasured = 0; // pictures judged before this one that could not be measured
		int unmeasuredSkipped = 0; // pictures never seen before those (told with the first of them)
		CadenceDetector::Kind guess = CadenceDetector::Kind::New; // what it was taken for meanwhile
		bool guessed = false;
	};
	CadenceRead cadenceReads_[4];
	int cadenceReadFirst_ = 0;
	int cadenceReadCount_ = 0;
	int cadenceUnmeasured_ = 0; // pictures judged since the last one measured, that could not be
	int cadenceUnmeasuredSkipped_ = 0; // pictures never seen before those
	int cadenceUnseen_ = 0;     // pictures of the stream that went to a window not shown, since the last one judged
	int cadenceUnsure_ = 0;     // pictures to come that are drawn whatever the cadence says (see JudgePicture)
	int64_t lastMotionPts_ = -1;    // (development aid: number of the picture the motion was last estimated from)
	bool cadenceFollowing_ = false; // the picture being judged is handled by the game's cadence
	bool cadenceOn_ = false;
	bool cadenceWasLocked_ = false;
	int cadenceRatio_ = 1;   // stream pictures per picture of the game for the picture being drawn
	double gameFps_ = 0;
	/// A picture taken from the queue while generating, that turned out not to
	/// repeat the one on screen: the next to be drawn, already measured unless it
	/// was of another size or coding (heldJudged_ false: judged when drawn).
	AVFrame *heldFrame_ = nullptr;
	CadenceDetector::Kind heldKind_ = CadenceDetector::Kind::New;
	bool heldJudged_ = false;
	// (for the log: how often the cadence holds, how often it was guessed wrong)
	int64_t cadenceReportUs_ = 0;
	int64_t cadenceLogUs_ = 0;
	int cadenceMissed_ = 0;
	int cadencePictures_ = 0;
	int cadenceLockedPictures_ = 0;
	int cadenceLocks_ = 0;
	int cadenceSkipped_ = 0;
	int cadenceGuesses_ = 0;
	int cadenceWrongGuesses_ = 0;
	int64_t cadenceLateSum_ = 0;
	bool cadenceInLoop_ = false; // (for the development trace)
	int64_t lastPresentUs_ = 0; // when the last presentation returned
	int64_t lastPresentAskedUs_ = 0; // ...and when it was asked for

	// In step with the display: each picture at a refresh chosen for it (see DisplayPacer)
	DisplayPacer pacer_;
	/// What the pacer is following: nothing (0), the stream's own pictures (1), or every
	/// picture shown with frame generation at factor n (1 + n).
	int paceMode_ = 0;
	/// The pacer gave this display up (it does not show pictures by its clock): when
	/// it is given another try, and how many times that happened in this stream.
	int64_t paceRetryUs_ = 0;
	int paceGaveUps_ = 0;
	/// Frame generation: the work of an interval leaves the time to show its pictures
	/// at refreshes chosen for them (see DrawFrame).
	bool fgPaceFits_ = true;
	wil::com_ptr<ID3D11DeviceContext4> context4_;
	wil::com_ptr<ID3D11Fence> doneFence_; // signalled by the graphics card when it has finished a picture
	HANDLE doneEvent_ = nullptr;
	uint64_t doneValue_ = 0;
	bool doneFailed_ = false; // no such fence on this system
	int doneTimeouts_ = 0;    // waits for it in a row that ended without its answer
	uint64_t doneReached_ = 0; // ...and how far it had got at the last of them
	// The display's refreshes, drawn from the swap chain's statistics
	RefreshClock refreshClock_;
	int clockMissing_ = 0; // readings in a row that gave no clock
	static constexpr int kClockMissingMost = 120;
	/// A time given for a refresh is on the grid within this (microseconds).
	static constexpr double kOnGridUs = 200.0;
	int64_t rhythmReportUs_ = 0;
	DisplayPacer::Figures rhythmReported_;
	// (development aid: the display's readings as they came, for the trace)
	UINT traceSyncCount_ = 0;
	UINT tracePresentCount_ = 0;
	UINT tracePresentRefresh_ = 0;
	double traceSyncUs_ = 0;
	int64_t lastTakenUs_ = 0;   // when the picture last taken from the queue had come in
	int64_t lastTakenDueUs_ = 0; // and when it was to be shown
	uint64_t cadenceDropped_ = 0; // the queue's count of pictures given up, when the last picture was judged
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
