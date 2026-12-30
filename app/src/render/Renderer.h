#pragma once

#include "render/ArrivalPace.h"
#include "render/Backdrop.h"
#include "render/Cadence.h"
#include "render/ColorTable.h"
#include "render/DisplayPacer.h"
#include "render/RefreshClock.h"
#include "render/FrameGen.h"
#include "render/MotionEstimator.h"
#include "render/MotionTimeline.h"
#include "render/NetworkPlan.h"
#include "render/NeuralRender.h"
#include "render/PictureGuide.h"
#include "render/Reflex.h"
#include "render/ReflexWatch.h"
#include "render/RtxVideo.h"
#include "render/Upscalers.h"
#include "render/VideoFrameGen.h"

#include <windows.h>

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wil/com.h>

#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct AVFrame;

namespace psr {

class D3DDevice;

/// Frame generation asked for as many pictures as the display has refreshes (see
/// RenderConfig::frameGen).
constexpr int kFrameGenAll = 100;

/// Everything about the picture that can change while a stream is running.
struct RenderConfig
{
	std::string upscaler = "auto"; // auto, vsr_sdk, vsr_driver, dlss, dlss5, fsr, xess, sharp, lanczos, bicubic, bilinear, nearest
	int vsrQuality = 4;            // RTX Video SDK: 1 (light) .. 4 (ultra)
	std::string dlssModel = "auto"; // auto, k (DLSS 4), m, l (DLSS 4.5)
	std::string fsrVersion = "auto"; // auto (what the card offers: FSR 4 on Radeon), 3 (FSR 3.1)
	/// With DLSS, FSR or XeSS, what enlarges the picture before the technology
	/// steadies it: auto (RTX VSR when possible, else Lanczos), lanczos, off (nothing:
	/// the technology enlarges by itself).
	std::string enlargeBefore = "auto";
	/// DLSS 5: where its library is (empty: not there), how much of its picture is taken
	/// (0..100) and which of NVIDIA's styles (0..2).
	std::wstring dlss5Folder;
	int dlss5Intensity = 100;
	int dlss5Style = 0;
	int sharpen = 0;               // 0..100
	std::string scaling = "fit";   // fit, fill, stretch
	int brightness = 0;            // -50..50
	int contrast = 0;
	int saturation = 0;
	int gamma = 0;
	int hue = 0;                   // degrees, -180..180
	int temperature = 0;           // -50 (cool) .. 50 (warm)
	std::string deband = "off";    // off, light, medium, strong
	std::string cleanup = "off";   // what the encoder leaves taken off the stream's picture: off, light, medium, strong
	int shadows = 0;               // -50..50
	int highlights = 0;            // -50..50
	int vibrance = 0;              // -50..50
	int clarity = 0;               // 0..100
	int grain = 0;                 // 0..100
	/// A colour table laid over the picture (SDR pictures only), and its share, 0..100.
	std::shared_ptr<const ColorTable> table;
	int tableStrength = 100;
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
	/// How the stream's irregularity is made up for: "auto" (every picture finds its
	/// place, for the least delay that allows it), "latency" (two milliseconds at most)
	/// or "smooth" (nearly every one, whatever it takes).
	std::string pacing = "auto";
	bool vsync = true;
	/// NVIDIA Reflex (see Reflex.h): the driver's low latency mode, and the graphics
	/// card kept at its highest clock while the stream is shown.
	bool reflex = false;
	/// Frame generation: pictures shown for each picture of the stream, 1 (none) to 8,
	/// or kFrameGenAll: a new one at every refresh of the display. In whole refreshes
	/// whatever is asked (see Renderer::RefreshStep), and never more than there are.
	int frameGen = 1;
	/// How far the motion of the last picture received is carried on, as a rule, while
	/// the next is on its way, as a share of the time between two pictures of the game: the
	/// more, the less delay, and the less true the pictures (see MotionTimeline). Up to a
	/// quarter, they are about as good as those made between two (measured on the test
	/// scene: 1.2 % of the picture visibly off instead of 0.9 %; 2.3 % at a half).
	double frameGenCarry = 0.25;
	/// ...and further when the next picture is late, rather than letting it freeze.
	bool frameGenBridge = true;
	/// Fewer pictures when the graphics card has no time for all of them.
	bool frameGenAdapt = true;
	/// Frame generation follows the game's own cadence: when the console sends each
	/// picture of the game several times (a game at 30 pictures per second inside
	/// a 60 per second stream), the pictures generated are spread between two
	/// pictures of the game, not between a picture and its copy.
	bool frameGenCadence = true;
	/// What makes the generated pictures: "distalink" (FrameGenerator), or "nvidia" (Video
	/// Frame Generation: see VideoFrameGen), whose libraries are in vfgFolder (empty: not there).
	std::string frameGenEngine = "distalink";
	std::wstring vfgFolder;
	int vfgMode = 1; // 0 (light) to 2 (the finest); the finest one gives way to the next when it takes too long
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
	double frameGen = 1;
	double frameGenDelayMs = 0;
	/// ...of the pictures shown, the share made past the last one received (its motion
	/// carried on), and of the refreshes, the share that had nothing new to show.
	double frameGenCarried = 0;
	double frameGenFrozen = 0;
	/// What makes the pictures: "distalink" or "nvidia".
	std::string frameGenEngine;
	/// From a picture's arrival (decoded) to the refresh of the display that shows it, as
	/// Windows tells it afterwards, in milliseconds; 0: not known.
	double displayDelayMs = 0;
	/// How even the motion is, over the last second: the share of the pictures that stayed on
	/// screen as long as the others, or with frame generation of the refreshes that got a
	/// picture of their own in time. Below 0: not known.
	double evenness = -1;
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
	std::string upscalerStill; // DLSS and the like: the method that enlarged the picture ("vsr_sdk", "lanczos"), or empty
	/// false when an AI upscaler was asked for but the driver is not applying it.
	bool upscalerActive = true;
	/// What goes to the display: HDR10 or SDR, 8 or 10 bits per colour.
	bool outputHdr = false;
	int outputBits = 8;
	/// The HDR picture is made from an SDR stream by RTX Video HDR.
	bool rtxHdr = false;
	/// NVIDIA Reflex is in use for this stream.
	bool reflex = false;
	/// Pictures shown since the stream began, generated ones included, and refreshes of
	/// the display that did not get theirs in time (with frame generation).
	uint64_t picturesShown = 0;
	uint64_t refreshesMissed = 0;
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
	/// Called on the main thread once something has been drawn in the window (each Start).
	void SetDrawn(std::function<void()> callback) { drawn_ = std::move(callback); }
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
	/// false: the stream is over; its last picture stays, behind the interface (see
	/// SetLastPicture). still: what comes is one still picture, shown through the path of a
	/// stream for the settings of the picture, under the shades of the interface.
	void SetStreaming(bool streaming, bool still = false);
	/// Before a still picture: how light it is, for the page's shades over it.
	void SetStillLight(const PictureLight &light);
	/// Takes ownership of the frame.
	void SubmitFrame(AVFrame *frame);

	RenderStats Stats() const;
	bool VsrDriverAvailable() const { return vsrDriverAvailable_; }
	/// RTX Video Super Resolution through the RTX Video SDK (direct control).
	bool VsrSdkAvailable() const { return vsrSdkAvailable_; }
	/// It is not known yet what NVIDIA's technologies / those of the Direct3D 12 module
	/// (FSR, XeSS) can do on this graphics card: each set is loaded to be asked, once.
	bool RtxPending() const { return rtxPending_; }
	bool UpscalersPending() const { return upscalersPending_; }
	/// Has them asked (the settings show what this graphics card can do); nothing of it
	/// stays loaded.
	void RequestRtxCapabilities();
	/// Loads those the stream's settings call for. true: something is to be loaded, and
	/// the capabilities-changed callback follows.
	bool RequestStreamGraphics();
	/// What was asked for is still being loaded: pictures go through something else meanwhile.
	bool GraphicsWaiting() const { return (rtxThere_ && rtxRequested_ && !rtxLoaded_) || (upscalersRequested_ && upscalersPending_) || neuralWaits_; }
	/// A stream is on its way or under way: what it needs stays loaded. Otherwise it is
	/// all given back a few seconds after the last picture (hundreds of megabytes).
	void HoldGraphics(bool hold) { graphicsHeld_ = hold; }
	/// What the graphics card can do, as found out by asking.
	struct KnownGraphics
	{
		bool vsr = false, hdr = false, dlss = false, fsr = false, xess = false;
		std::string fsrName, xessName;
		bool operator==(const KnownGraphics &) const = default;
	};
	/// Before Start: what an earlier run found on this very card, driver and modules.
	void SetKnownGraphics(const KnownGraphics &known) { known_ = known; }
	/// Before a new Start: the card or its driver may not be the same any more.
	void ForgetKnownGraphics() { known_.reset(); }
	/// false: something has still to be asked, or did not answer.
	bool GetKnownGraphics(KnownGraphics &known) const;
	/// Set once when "auto" gave up on the driver's VSR because it was not applied.
	bool TakeVsrInactiveNotice() { return vsrInactiveNotice_.exchange(false); }
	/// DLSS Super Resolution through the DLSS SDK, fed with estimated motion.
	bool DlssAvailable() const { return dlssAvailable_; }
	/// AMD FSR and Intel XeSS, by the optional Direct3D 12 module (see UpscalersPending).
	bool FsrAvailable() const { return fsrAvailable_; }
	bool XessAvailable() const { return xessAvailable_; }
	/// DLSS, DLSS 5, FSR or XeSS could not run with this stream / proved too slow for this
	/// graphics card: another method took over, and the user should be told once.
	/// (which one it was: "dlss", "dlss5", "fsr" or "xess"; empty: nothing to tell)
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
	/// NVIDIA Video Frame Generation was chosen and could not start: told once.
	bool TakeVfgFailedNotice() { return vfgFailedNotice_.exchange(false); }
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

	// ---- the still picture behind the interface (RendererBackdrop.cpp)
	/// What is behind the interface when nothing is streamed: this picture, or the plain colour
	/// of SetIdleColor (nullptr), coming in `fadeMs`.
	void SetBackdrop(std::shared_ptr<const StillPicture> picture, int fadeMs);
	void SetBackdropLook(const BackdropLook &look, int fadeMs);
	/// Called on the render thread when a stream that had pictures ends: its last one, which is
	/// behind the interface from then on, to be kept. nullptr: none was worth keeping (a black
	/// screen), and nothing is behind the interface any more. of: the name given to the stream.
	using LastPicture = std::function<void(const std::string &of, std::shared_ptr<StillPicture> picture)>;
	void SetLastPicture(LastPicture sink);
	/// Whose pictures the next stream shows.
	void SetStreamName(std::string name);
	/// The player calls the console's own menu: should the stream end soon, the picture of now
	/// is the one to keep.
	void HoldPicture();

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
		float look[4];
		float look2[4];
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
	void DrawFrame(AVFrame *frame);
	/// own: the presentation of the stream's own picture (NVIDIA Reflex is told of
	/// it), not of a generated picture or of the idle colour. again: nothing was drawn,
	/// the picture on screen stays one more refresh.
	/// false: Windows refused it, and nothing waits for the display on its account.
	bool Present(bool own = false, bool again = false);
	bool ShowPicture(const RenderConfig &config, int64_t number, int64_t entered, int64_t dueUs, double intervalUs, std::unique_lock<std::recursive_mutex> &d3d);
	/// Sleeps until a picture of the stream comes, something is asked of this thread, or,
	/// with frame generation, a refresh of the display is to be given its picture.
	void WaitForWork(DWORD waitMs);
	// NVIDIA Reflex (see Reflex.h and ReflexWatch.h)
	bool OpenReflex();
	uint32_t ReflexWanted(const RenderConfig &config);
	void UpdateReflex(const RenderConfig &config);
	void StopReflex();
	void PauseReflex();
	void ReflexSleep();
	void ReportReflex();
	/// In step with the display: waits until it has taken the last presentation.
	void WaitForRoom(const RenderConfig &config);
	bool EnsureDoneFence();
	bool WaitDone();
	void RestartPacer(int mode, bool anew = false);
	void PacerGaveUp();
	DisplayPacer::Clock ReadDisplayClock(int64_t nowUs, int displayHz);
	void ReportDisplayRhythm();
	/// Sleeps, then spins for the last fraction of a millisecond, until that instant.
	void WaitUntil(int64_t whenUs);
	void WaitAbout(int64_t whenUs);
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

	// Frame generation, refresh by refresh (RendererRefreshes.cpp; see MotionTimeline).
	/// It was asked for and can be done with this picture.
	bool FrameGenAllowed(const RenderConfig &config) const;
	/// This picture's place in the stream, those that never came or were given up counted.
	int64_t PlaceInStream(const AVFrame *frame);
	/// Refreshes of the display from one picture shown to the next.
	int RefreshStep(const RenderConfig &config, double streamUs) const;
	void StartRefreshes(const RenderConfig &config, double streamUs);
	void StopRefreshes();
	/// Nothing is shown for the moment (window hidden, stream stalled): the refreshes
	/// are left alone until the next picture.
	void PauseRefreshes();
	void SetQueue(UINT pictures, UINT buffers);
	UINT QueueFor(const RenderConfig &config) const;
	void ReadRefreshes(const RenderConfig &config);
	double RefreshLeadUs() const;
	double MadePictureMs() const;
	// (the pictures made between two of the stream: RendererPictures.cpp)
	/// How far apart the two pictures of now are, and those of this game as a rule.
	struct PairTimes
	{
		double gapUs = 0;
		double nearUs = 0;  // as a rule, or the nearer ones for a game without a rule (see PairPace)
		bool even = true;   // the game has a rule
		double shownUs = 1; // from one picture shown to the next
		/// How many go between two pictures so far apart.
		double Between(double us) const { return std::max(0.0, us / shownUs - 1.0); }
		/// Is one shorter than the other?
		static bool Shorter(double us, double than) { return us < than * 0.99; }
	};
	bool WantNetwork(const RenderConfig &config, const Target &shown);
	void PlanNetwork(const RenderConfig &config, const PairTimes &times);
	NetworkPlan::Costs NetworkCosts() const;
	bool ReadyPair(const Target &shown, const Target *stream, bool follows);
	void TakeScreenOff(bool follows, double gapUs);
	bool ReadyCurrent(const Target &shown, const Target *stream);
	bool ReadyOwnPair(const Target &shown, const Target *stream, bool pair, const PairTimes &times);
	/// The motion is estimated whatever is made with it.
	bool MotionAnyway(const RenderConfig &config) const { return config.frameGenBridge || config.frameGenCarry > 0.0 || sharedMotionMs_ > 0.0; }
	void WaitForCard(std::unique_lock<std::recursive_mutex> &d3d);
	bool GiveNetworkPair(bool follows, std::unique_lock<std::recursive_mutex> &d3d);
	/// The two pictures the networks are given.
	ID3D11Texture2D *PairBefore() const;
	ID3D11Texture2D *PairCurrent() const;
	bool AskNetwork(float phase);
	bool MakePicture(float phase, bool network);
	bool ShrinkPicture(const Target &picture, Target &reduced);
	void ReleaseNetworks();
	void ReleaseNetworkPictures();
	void ForgetPlans();
	void ServeRefreshes(int64_t untilUs);
	int64_t NextServeUs() const;
	bool ShowRefresh(double refreshUs);
	/// The picture on screen becomes the one before: what follows is worked on.
	void TurnPicture(std::unique_lock<std::recursive_mutex> &d3d);
	/// The new picture and all it takes to go on from it are on their way: what it is,
	/// and when it came in. follows: there is a motion from the one before to it.
	void PictureBegun(Target &shown, bool hdr, int64_t index, int64_t arrivedUs, bool follows);
	void PictureReady();
	void JudgePace(const RenderConfig &config, double streamUs);
	void ReportRefreshes();
	/// The final pass of one picture into the window's next buffer.
	bool DrawToWindow(const Target &picture);
	/// The other side of the comparison: the stream's own picture. In the settings of the picture
	/// that is the one before the clean-up too (the two are exchanged when there is one). Always
	/// the one before DLSS 5 drew it again (exchanged as well).
	ID3D11ShaderResourceView *Received() const { return (stillShown_ && clean_.resource ? clean_ : relit_ ? received_ : rgb_).resource.get(); }
	/// The final pass of one picture into any target, with what it needs of that picture.
	void DrawFinal(const Target &picture, ID3D11ShaderResourceView *beside, ID3D11RenderTargetView *target, int width, int height, const ShaderParams &params,
			const D3D11_VIEWPORT *viewport);
	/// The texture of the colour table asked for, made when it changes. nullptr: none.
	ID3D11ShaderResourceView *TableView(const std::shared_ptr<const ColorTable> &table);

	// ...that follows the game's own cadence (see CadenceDetector).
	/// Asks the graphics card how much this picture differs from the one before it.
	/// false: nothing was asked (the first picture).
	bool IssueMeasure(AVFrame *frame, int width, int height, bool tenBit);
	/// The answer, once the card has it. false: lost.
	bool ReadMeasure(double &change);
	/// What a picture of the stream is to the game: a new one of its pictures, a copy of the
	/// one before on the way to the next, or the same again on a screen where nothing moves.
	enum class Brings { New, Copy, Still };
	Brings JudgePicture(AVFrame *frame, int width, int height, bool tenBit, int64_t index, std::unique_lock<std::recursive_mutex> &d3d);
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
			int targetWidth, int targetHeight, const ShaderParams &params, const D3D11_VIEWPORT *viewport = nullptr, bool blend = false,
			ID3D11ShaderResourceView *tex2 = nullptr);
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
	void HoldToPicture(const Target &now);
	bool EnlargePlain(int width, int height, Target &to);
	/// A window being resized: a technology set up for one size would be rebuilt at
	/// every size it goes through. false: the size changed too recently, it waits.
	bool TemporalSizeSettled(int outWidth, int outHeight);
	bool EnsureDlssDepth(int width, int height);
	void StopDlss();
	/// DLSS 5, over the picture received and before anything enlarges it: rgb_ then holds what
	/// it made, and received_ the picture as it came. Whatever comes after (the enlargement, the
	/// pictures made in between) works from the same picture, and the network from the fewest
	/// pixels: a third of the time it takes at 4K.
	/// Loading: this picture goes without it.
	NeuralRender::State RunNeural(const RenderConfig &config, int width, int height, int64_t picture);
	/// Has it start for a stream that uses it and is on its way or under way, and gives it back
	/// once there is none.
	void TendNeural();
	void StopNeural();
	/// It is no longer used; it stays started.
	void LeaveNeural();

	void BeginGpuTimer();
	void EndGpuTimer();
	void PollGpuTimer();
	struct ScreenshotRequest;
	/// Saves the screenshots of the list from the copies the frame just drawn made.
	void HandleScreenshot(std::vector<ScreenshotRequest> &requests);
	/// Answers "failed" to the screenshots that no picture will come to fulfil.
	void FailScreenshots();

	// The still picture behind the interface, and what a stream leaves (RendererBackdrop.cpp)
	bool TakeBackdrop();
	bool GiveBackdrop(const StillPicture &picture);
	bool SoftenBackdrop();
	void ShadeParams(ShaderParams &params, const PictureLight &over) const;
	bool BackdropMoving() const;
	void DrawStill(ID3D11RenderTargetView *target);
	void DrawShade(ID3D11RenderTargetView *target);
	void KeepOnTheWay();
	bool KeepPicture(Target &kept);
	std::shared_ptr<StillPicture> ReadPicture(const Target &picture);
	void LeavePicture(bool still);
	void ReleaseBackdrop();
	void ForgetKept();
	/// The graphics device is gone (driver restarted, card removed): told once.
	void ReportDeviceLost(HRESULT hr);

	HWND window_ = nullptr;
	D3DDevice *device_ = nullptr;
	std::thread thread_;
	std::atomic<bool> running_{ false };
	std::atomic<bool> stopping_{ false };
	std::atomic<bool> streaming_{ false };
	std::atomic<bool> still_{ false }; // (see SetStreaming)
	HANDLE frameEvent_ = nullptr;
	HANDLE wakeEvent_ = nullptr;

	// ---- shared with other threads
	mutable std::mutex stateMutex_;
	RenderConfig config_;
	float idleColor_[4] = { 0.043f, 0.086f, 0.133f, 1.0f };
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
	std::shared_ptr<const StillPicture> backdropAsked_; // the picture behind the interface, until the render thread takes it
	bool backdropNew_ = false;
	BackdropLook lookAsked_;
	PictureLight stillLightAsked_;
	int backdropFadeMs_ = 0;
	LastPicture lastPictureSink_;
	std::string streamNameAsked_;

	std::mutex queueMutex_;
	enum class Pacing { Latency, Auto, Smooth };
	Pacing pacing_ = Pacing::Auto;
	std::deque<QueuedFrame> queue_;
	ArrivalPace arrivals_; // how the pictures come, and when each may be worked on
	std::atomic<uint64_t> dropped_{ 0 };

	// ---- render thread only
	wil::com_ptr<IDXGISwapChain1> swapChain_;
	wil::com_ptr<ID3D11RenderTargetView> windowTarget_;
	HANDLE frameLatencyWaitable_ = nullptr;
	/// A presentation was made since the last wait on that handle: there is a
	/// signal to wait for.
	bool presentedSinceWait_ = true;
	/// See TakeRoom: a signal was taken and no picture handed over for it yet; those that
	/// stand for nothing, still to be taken out.
	bool roomTaken_ = false;
	int extraSignals_ = 0;
	bool TakeRoom(DWORD waitMs);
	bool NothingWaits() const;
	int InFront(DWORD waitMs);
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
	wil::com_ptr<ID3D11PixelShader> psAround_;
	wil::com_ptr<ID3D11PixelShader> psAroundBlur_;
	wil::com_ptr<ID3D11PixelShader> psClean_;
	wil::com_ptr<ID3D11PixelShader> psShrink_;
	wil::com_ptr<ID3D11PixelShader> psHold_;
	wil::com_ptr<ID3D11PixelShader> psStir_;
	wil::com_ptr<ID3D11PixelShader> psStill_;
	wil::com_ptr<ID3D11PixelShader> psSoft_;
	wil::com_ptr<ID3D11PixelShader> psShade_;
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
	double peakMeasured_ = 1.0; // ...on its way to this one
	int64_t peakFollowedUs_ = 0;
	/// The highlights of a screen where nothing moves are still on their way to their place.
	bool PeakSettling() const;
	/// What the conversion is given: where the shoulder starts (1: no shoulder) and
	/// the light it brings to white, both in SDR whites.
	float toneKnee_ = 1.0f;
	float tonePeak_ = 1.0f;
	int64_t toneLoggedUs_ = 0;
	float toneLoggedKnee_ = 1.0f;
	std::vector<float> peakCells_;

	Target rgb_;    // stream resolution
	Target clean_;  // the same, being cleaned of what the encoder leaves
	Target around_[2]; // the luma of the picture going to the window, blurred and small (clarity)
	std::shared_ptr<const ColorTable> tableHeld_; // the colour table the texture holds
	wil::com_ptr<ID3D11ShaderResourceView> tableView_;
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

	// The still picture behind the interface
	Target backdrop_;       // nothing: the plain colour
	Target backdropSoft_;   // the same blurred, made when a page wants it
	PictureLight backdropLight_; // of backdrop_, where the interface writes
	Target backdropBefore_; // what the window showed when the change under way began
	int64_t backdropSinceUs_ = 0;
	int64_t backdropFadeUs_ = 0; // how long that change lasts (0: none)
	BackdropLook look_;
	// What a stream leaves
	Target keptMenu_;       // its picture when the console's menu was called
	Target keptSpare_[2];   // two of its pictures some twenty seconds apart
	int keptSpareNext_ = 0;
	MenuPresses menuPresses_;
	int64_t keptSpareUs_ = 0;
	std::atomic<bool> holdAsked_{ false };
	const Target *lastShown_ = nullptr; // the picture in the window (nullptr with frame generation: see fgShown_)
	bool rgbNow_ = false;   // rgb_ is the picture of now...
	bool rgbHdr_ = false;   // ...with HDR10 values
	PictureLight stillLight_; // of the still picture shown as a stream
	bool stillShown_ = false; // the stream under way is a still picture (as this thread knows it)
	std::string streamName_;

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
	std::atomic<bool> rtxThere_{ false };     // the module is installed, for a card and a driver it can work with
	std::atomic<bool> rtxPending_{ false };   // ...and it is not known yet what it can do
	std::atomic<bool> rtxRequested_{ false };
	std::atomic<bool> rtxLoaded_{ false };
	std::atomic<bool> graphicsHeld_{ false };
	std::optional<KnownGraphics> known_;      // (from an earlier run; read once, at the start)
	std::atomic<bool> graphicsUnsure_{ false }; // (a library did not start: not a thing to remember)
	int64_t streamEndedUs_ = 0;               // when the last stream ended, until what it used has been given back (0)
	int64_t idleDrawnUs_ = 0;                 // when the window was last drawn without a stream, until the driver has given back what that took (0)
	std::atomic<bool> vsrSdkAvailable_{ false };
	/// What can be used now: there, and loaded.
	bool VsrReady() const { return vsrSdkAvailable_ && rtxLoaded_; }
	bool DlssReady() const { return dlssAvailable_ && rtxLoaded_; }
	bool RtxHdrReady() const { return rtxHdrAvailable_ && rtxLoaded_; }
	void LoadGraphics();
	void GiveGraphicsBack();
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
	Target held_;           // the same held to the picture of now (see HoldToPicture, then swapped with scaled_)
	Target plainStage_;     // (that picture enlarged along one axis only: see EnlargePlain)
	Target stirred_[2];     // where something moves, or did a moment ago (see PSStir), in turn
	int stirredNow_ = 0;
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
	/// Every change asked of the renderer is counted, and what the last picture drawn was drawn
	/// with is kept: on a screen where nothing moves, a change is what has it drawn again.
	std::atomic<uint32_t> configChanges_{ 0 };
	uint32_t configDrawn_ = 0;
	/// The choices of the user's that frame generation's pace depends on: "too slow" was said
	/// of the ones before.
	std::atomic<uint32_t> fgChoices_{ 0 };
	uint32_t fgChoiceSeen_ = 0;
	std::atomic<uint32_t> temporalChoices_{ 0 };
	uint32_t temporalChoiceSeen_ = 0;
	bool dlssFailed_ = false;
	bool dlssInUse_ = false;

	// DLSS 5
	NeuralRender neural_;
	std::atomic<bool> neuralWaits_{ false }; // the last picture was drawn without NVIDIA's networks: it is being started
	bool neuralStarting_ = false; // (whether it was, a turn ago)
	bool neuralUnfit_ = false; // it was asked for, and is not for the pictures of now (HDR10 ones kept as they are)
	bool neuralFailed_ = false;  // it could not run during this stream: not tried again
	bool neuralInUse_ = false;
	int neuralStyle_ = 0; // of the last picture
	Target received_;    // the picture received, once rgb_ holds what DLSS 5 made of it (they change places)
	bool relit_ = false; // ...which is so for the picture being drawn
	int64_t lastDlssFrameUs_ = 0;
	int motionStatsCountdown_ = 0;
	std::string upscalerModel_;

	bool preparedForStream_ = false;
	/// The stream that started still wants RTX Video Super Resolution's network
	/// loaded: done as soon as it is known whether NVIDIA's SDK is there.
	bool prepareVsr_ = false;
	bool timerPeriodSet_ = false;
	std::function<void()> capabilitiesChanged_;
	std::function<void()> drawn_;
	bool drawnTold_ = false;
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
		double ms = 0; // smoothed (0: not known yet)
		int leave = 0; // the next ones say nothing yet
		/// What it times is not what it was, or it was long ago: measured anew. (What is still to
		/// be read says nothing of it, nor do the first two.)
		void Forget()
		{
			ms = 0;
			leave = 2 + (open ? 1 : 0);
			for(const GpuQuery &query : queries)
				leave += query.pending ? 1 : 0;
		}
	};
	void BeginGpu(GpuTimer &timer);
	void EndGpu(GpuTimer &timer);
	void PollGpu(GpuTimer &timer);
	GpuTimer fgMotionTimer_;  // what frame generation does once per interval: the motion (unless DLSS had it estimated) and the generator's set-up
	GpuTimer fgPictureTimer_;  // one generated picture, made at once at the full size
	GpuTimer fgFinishedTimer_; // ...or made small, then finished
	double fgPictureMs_ = 0;   // the last known of the two, for those made now
	GpuTimer &PictureTimer() { return finishing_ && fgOwnMotion_ ? fgFinishedTimer_ : fgPictureTimer_; }
	/// The motion estimate when DLSS asks for it and frame generation builds on
	/// it too (it is then made for both, at four times the cost): timed apart,
	/// so that it is not held against DLSS.
	GpuTimer sharedMotionTimer_;
	double sharedMotionMs_ = 0; // its part of this picture's upscaling time (0: none)

	// Frame generation
	FrameGenerator frameGen_;
	VideoFrameGen vfg_;       // NVIDIA's generator, when it was chosen
	bool vfgInUse_ = false;   // it makes the pictures between the two of now
	bool vfgFollows_ = false; // the last pair it was given ended with the picture kept in fgPrevious_
	bool vfgFailed_ = false;  // it could not start (told once, until it runs again)
	std::atomic<bool> vfgFailedNotice_{ false };
	bool fgOwnMotion_ = false; // Distalink's own generator is ready to go from the two of now
	Target fgPrevious_;  // the previous picture of the stream, as it was shown
	Target fgPicture_;   // the picture being generated
	// NVIDIA's networks, and what goes around the pictures whoever makes them (see RendererPictures.cpp):
	VideoFrameGen vfgFinest_;    // the finest network, for the one picture half-way between two
	PictureGuide guide_;         // takes the HUD off the pictures they are made from, and finishes them
	bool screenOff_ = false;     // it is off those of now
	OwnPlan ownPlan_;            // whether there is time to have Distalink's own pictures finished that way too
	bool finishing_ = false;     // the pictures between the two of now are made small, then finished
	bool ownReady_ = false;      // the two of now are there at that size for Distalink's own, whether there is time to finish those between them or not
	bool ownFollows_ = false;    // so was the last pair, which ended with the picture kept in fgPrevious_
	bool motionReduced_ = false; // the motion was last estimated from the pictures at that size
	double motionGapUs_ = 0;     // ...and how far apart the two were
	PairPace pairPace_;          // how far apart the pictures of this game come
	bool madeByNetwork_ = false; // who made the last pictures in between
	Target pairBefore_;          // the two pictures of the pair, at the size the ones between them are made at
	Target pairCurrent_;
	Target vfgHalfWay_;          // the one half-way
	Target pairMade_;            // the last one made at that size
	const Target *vfgSource_ = nullptr; // which of the two the picture being made comes from
	Target pairOwn_;             // that instant by Distalink's own generator, with how sure of itself it is
	Target pairNarrow_;          // (a picture brought down along one axis only)
	enum class Side
	{
		Whole,  // the network was given the two pictures of the pair
		None,   // there is one half-way, and it was given nothing yet
		Before, // the previous picture and the one half-way
		After   // the one half-way and the current picture
	};
	Side vfgSide_ = Side::Whole;
	bool vfgKeeps_ = false;         // it still has the current picture from the pair before
	bool vfgFinestFollows_ = false; // so does the finest one
	bool vfgGivenOff_ = false;      // that pair was given without what is fixed on the screen
	NetworkPlan vfgPlan_;           // what there is time for
	bool vfgDetail_ = false;        // what goes around the networks
	bool vfgHalfWayPlanned_ = false; // and the picture half-way
	bool vfgFinestReady_ = false;    // its network is there, for pictures like those of now
	bool vfgNoRoom_ = false;        // not enough memory for both networks (told once)
	int64_t vfgFinestWantedUs_ = 0; // when there last was time for it
	NetworkRest vfgFinestRest_;     // given back for want of time: when it may be asked for again
	double vfgPictures_ = 0;        // how many pictures go between the two of now
	double vfgMotionMs_ = 0;        // what each thing takes, as last measured
	double vfgFinestMs_ = 0;
	uint64_t vfgPairs_ = 0;         // (for the log)
	uint64_t vfgPairsHalfWay_ = 0;
	bool fgHavePrevious_ = false;
	bool fgPreviousHdr_ = false; // fgPrevious_ holds HDR10 values (PQ, BT.2020), not SDR ones
	bool fgFailed_ = false;      // could not start on this graphics card: not tried again
	bool fgGivenUp_ = false;     // the card has no time for it during this stream
	int fgStepMore_ = 0;         // more refreshes from one picture to the next than asked: the card could not keep up
	int fgLateCycles_ = 0;
	UINT fgToldNumber_ = 0;      // the presentation Windows last told of, and the refresh that showed it
	double fgToldUs_ = 0;
	std::atomic<bool> fgSlowNotice_{ false };
	/// What the final pass does to every picture that goes to the window, as the last picture of the stream left it.
	struct WindowPass
	{
		ShaderParams params{};
		D3D11_VIEWPORT viewport{};
		bool bars = false;    // the picture leaves some of the window uncovered
		bool compare = false; // beside the stream's own picture
		bool usable = false;
	};
	WindowPass windowPass_;
	std::atomic<bool> fgLive_{ false }; // the refreshes are being served (see StartRefreshes)
	MotionTimeline timeline_;
	int64_t streamPlace_ = 0;    // the last picture's place in the stream
	int64_t streamNumber_ = -1;  // ...and the number it came with
	Target *fgShown_ = nullptr;  // the newest picture of the stream, where it was drawn (nullptr: none to go from)
	bool fgShownHdr_ = false;
	int64_t fgNewest_ = 0, fgBefore_ = 0;       // the numbers of the two pictures
	int64_t fgNewestCameUs_ = 0, fgBeforeCameUs_ = 0; // ...and when they came in
	int64_t fgBegunUs_ = 0;      // when the card was given the newest one
	int64_t fgReadyAtUs_ = 0;    // when it had done with it (0: not yet)
	uint64_t fgReadyValue_ = 0;  // what the fence says then (0: nothing is awaited)
	HANDLE readyEvent_ = nullptr;
	double fgBusyUs_ = 6000.0;   // how long that usually takes
	int fgSettling_ = 0;         // pictures still to come that say nothing of it (the first have everything to set up)
	double fgJudgeUs_ = 3000.0;  // ...and how long to know a copy from a new picture
	double nextRefreshUs_ = 0;   // the next refresh to be given a picture (0: not known yet)
	double fgPeriodUs_ = 0;      // from one to the next
	int64_t fgFullUntilUs_ = 0;  // the display has not taken anything for a while: asked again then
	/// The pictures handed over last, by their number in the swap chain, and the refresh each is for.
	struct Queued
	{
		UINT number = 0;
		double refreshUs = 0;
		int64_t cameUs = 0; // when the picture of the stream it is came in (0: a generated one)
	};
	Queued queuedPictures_[64];
	UINT queueLength_ = 1;       // pictures that may wait for the display
	bool buffersNew_ = true;     // nothing was presented since the swap chain's buffers were made: there is no picture to repeat
	int64_t fgFullSinceUs_ = 0;  // ...or since when it has announced none (0: it has)
	int fgNoRoom_ = 0;           // times in a row that lasted too long
	double lastSyncUs_ = 0;
	double fgGuardUs_ = 0;       // before a refresh, when its picture must have been handed over
	double fgSooner_ = 0;        // pictures shown before their refresh lately
	bool fgNoQueue_ = false;     // ...so often that none is handed over ahead any more
	int fgModeCheck_ = 0;
	bool fgComposed_ = false;    // the desktop is composed: what is handed over for a refresh is seen at the next
	uint32_t fgTimed_ = 0;
	uint64_t fgMissed_ = 0;      // refreshes that did not get their picture in time
	uint64_t fgMissedBefore_ = 0;
	int64_t fgSlowerUntilUs_ = 0; // the game is slower than the stream, on a display that shows no more than the stream (see DrawFrame)
	int64_t fgReportUs_ = 0;
	MotionTimeline::Figures fgReported_;
	MotionTimeline::Figures fgWindowFigures_; // (over the second the figures shown are of)
	double fgCarried_ = 0;
	double fgFrozen_ = 0;
	uint64_t fgWindowMissed_ = 0;
	double displayDelayMs_ = 0;  // (smoothed)
	double evenness_ = -1;
	DisplayPacer::Figures evenFigures_; // (at the beginning of that second)
	/// A picture that came in at cameUs was on screen from shownUs on.
	void CountDisplayDelay(int64_t cameUs, double shownUs);
	int fpsWindowNews_ = 0;      // pictures of the game over that second (the stream's without its copies)
	bool fpsWindowFixed_ = false; // the screen was fixed at some time of it: they say nothing
	void CloseFiguresWindow(int64_t now);
	double gameFps_ = 0;
	uint64_t fgReportedMissed_ = 0;
	bool motionThisFrame_ = false; // the motion of the current picture is already estimated (DLSS did it)
	bool motionBothSides_ = false; // this picture's estimate is also for frame generation (see MotionEstimator::Estimate)
	int64_t lastMotionUs_ = 0;
	HANDLE paceTimer_ = nullptr;
	uint64_t shownPictures_ = 0;
	int64_t fgTurnUs_ = 0;    // when pictures were last generated from (0: not yet): a pause starts the generator anew
	int shownWindowPictures_ = 0;
	double displayFps_ = 0;

	// Frame generation following the game's cadence
	CadenceDetector cadence_;
	Target cadenceLuma_[2];  // this picture's luma averaged over 8 x 8 pixels, and the one before
	int cadenceCurrent_ = 0;
	bool cadenceHavePrevious_ = false;
	Target cadenceGrid_;     // what PSLumaChange makes of the two
	static constexpr int kCadenceGridWidth = 16;
	static constexpr int kCadenceGridHeight = 9;
	wil::com_ptr<ID3D11Texture2D> cadenceStaging_; // ...where it can be read
	int64_t cadenceLast_ = -1;   // the last picture judged
	int cadenceStill_ = 0;       // pictures in a row that were the very same as the one before
	/// Something other than the game has changed since the last picture was drawn.
	bool RedrawDue();
	bool cadenceOn_ = false;
	int64_t lastMotionPts_ = -1; // (development aid: number of the picture the motion was last estimated from)
	// (for the log: how often the cadence holds)
	int64_t cadenceReportUs_ = 0;
	int64_t cadenceLogUs_ = 0;
	int cadenceMissed_ = 0;
	int cadencePictures_ = 0;
	int cadenceLockedPictures_ = 0;
	int cadenceLocks_ = 0;
	int cadenceSkipped_ = 0;
	int64_t lastPresentUs_ = 0; // when the last presentation returned
	int64_t lastPresentAskedUs_ = 0; // ...and when it was asked for

	// In step with the display: each picture at a refresh chosen for it (see DisplayPacer)
	DisplayPacer pacer_;
	/// What the pacer is following: nothing (0), the stream's own pictures (1), or every
	/// picture shown with frame generation at factor n (1 + n).
	int paceMode_ = 0;
	/// Pictures that pile up in front of a display hardly faster than the stream.
	Backlog backlog_;
	/// Of the pictures that wait for their turn only the newest is of use: the display, or the
	/// graphics card, cannot show them all. (Read by the thread that brings them.)
	std::atomic<bool> newestOnly_{ false };
	int paceDisplayHz_ = 0; // the display the pacer was last asked about
	/// The pacer gave this display up (it does not show pictures by its clock): when
	/// it is given another try, and how many times that happened in this stream.
	int64_t paceRetryUs_ = 0;
	int paceGaveUps_ = 0;
	wil::com_ptr<ID3D11DeviceContext4> context4_;
	wil::com_ptr<ID3D11Fence> doneFence_; // signalled by the graphics card when it has finished a picture
	HANDLE doneEvent_ = nullptr;
	uint64_t doneValue_ = 0;
	bool doneFailed_ = false; // no such fence on this system, or it stopped answering:
	int64_t doneRetryUs_ = 0; // ...when it is asked again (0: never, there is none)
	int64_t doneRestUs_ = 0;  // ...and how long it was left alone the last time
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
	uint64_t givenUpReported_ = 0;
	// (development aid: the display's readings as they came, for the trace)
	UINT traceSyncCount_ = 0;
	UINT tracePresentCount_ = 0;
	UINT tracePresentRefresh_ = 0;
	double traceSyncUs_ = 0;
	// (development aid: what the next presentation shows, for the trace: the numbers of the
	// pictures it stands between, and how far from the one to the other)
	int64_t traceFrom_ = -1;
	int64_t traceTo_ = -1;
	double tracePhase_ = 1.0;
	int64_t traceCameUs_ = 0;
	double traceMeantUs_ = 0;
	/// cameUs: when the later of the two came in; meantUs: the refresh it is for (0: none was chosen).
	void TracePresentation(int64_t from, int64_t to, double phase, int64_t cameUs, double meantUs);
	int64_t lastTakenUs_ = 0;   // when the picture last taken from the queue had come in
	int64_t lastTakenDueUs_ = 0; // and when it was to be shown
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
