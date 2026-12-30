#include "render/Renderer.h"

#include "app/MainThread.h"
#include "render/D3DDevice.h"
#include "render/PassTimer.h"
#include "render/RenderTools.h"
#include "shaders/backdrop.h"
#include "shaders/video.h"
#include "util/Log.h"
#include "util/Strings.h"
#include "util/WindowCapture.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}

#include <avrt.h>
#include <mmsystem.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <string_view>

namespace psr {

namespace {

// Driver extensions of the Direct3D 11 video processor (same values as Chromium uses).
const GUID kNvidiaPpeInterface = { 0xd43ce1b3, 0x1f4b, 0x48ac, { 0xba, 0xee, 0xc3, 0xc2, 0x53, 0x75, 0xe6, 0xf7 } };
const GUID kIntelVpeInterface = { 0xedd1d4b9, 0x8659, 0x4cbc, { 0xa4, 0xd6, 0x98, 0x31, 0xa2, 0x16, 0x3a, 0xc3 } };

constexpr int kVsrJudgeSamples = 90;
constexpr double kVsrInactiveGpuMs = 0.8;
/// GPU time of the upscaling stage above which DLSS, FSR or XeSS is given up for
/// the stream (the enlargement before it stays): three quarters of a picture of
/// a stream at 60 per second.
constexpr double kTemporalSlowGpuMs = 12.5;
/// How long the picture's size must have stayed the same before one of them is
/// set up for it: a window being resized would have it rebuilt at every size.
constexpr int64_t kTemporalSettleUs = 400000;
constexpr int kMaxOutputWidth = 7680;
constexpr int kMaxOutputHeight = 4320;

/// How long the display may take to have room for one more picture: a refresh and a half (a
/// slow one has only one of them in 30 or 40 ms).
DWORD LongestForRoomMs(int displayHz)
{
	return displayHz > 0 ? static_cast<DWORD>(std::clamp(1500 / displayHz, 25, 100)) : 25;
}

/// Level of SDR white inside an HDR10 picture when Windows does not say (the
/// reference level of BT.2408), also the HDR level shown as white when an HDR
/// picture is converted to SDR.
constexpr float kSdrWhiteNits = 203.0f;
/// Light a PS5 gives SDR white inside its HDR10 picture. Measured on 2026-12-09 by
/// receiving the same screen of a PS5 as SDR (8 bits) and as HDR10: every SDR level
/// V came as 247 * V^2.2 nits (1.3 % apart on average over the grey levels), and the
/// HDR10 picture brought back that way matched the SDR one at 36.7 dB (36.6 through
/// this renderer, its shoulder included; 32.0 with BT.2408's 203 nits, 30.7 with the
/// tone curve used here before).
constexpr float kPs5SdrWhiteNits = 247.0f;
/// The highlights of an HDR10 stream shown as SDR: the brightest light of a picture
/// is the level only 2 % of the cells of its grid exceed (a lone spark does not dim
/// the rest), followed quickly upwards and slowly back down.
constexpr int kPeakGridWidth = 64;
constexpr int kPeakGridHeight = 36;
constexpr double kPeakRiseSec = 0.15;
constexpr double kPeakFallSec = 1.0;

/// "Automatic" is the filter that gives a sharp picture for next to nothing. Measured
/// from 1080p to 4K on an RTX 5080, per picture: 0.11 ms of graphics card for Lanczos,
/// against 0.04 ms for the bilinear filter (visibly softer: it was the choice here
/// before) and 3.4 ms, and some eighty watts more, for RTX Video Super Resolution, which
/// "Automatic" keeps for whoever asked for the smoothest motion whatever it takes. The AI
/// upscalers are chosen by name otherwise.
std::string_view RequestedUpscaler(const RenderConfig &config)
{
	// (development aid, --debug-view d3d12copy: the picture through the Direct3D 12
	// module and back, unchanged, to check the path FSR and XeSS take)
	if(config.debugView == "d3d12copy")
		return "d3d12copy";
	if(config.upscaler == "auto" && config.pacing != "smooth")
		return "lanczos";
	return config.upscaler;
}

/// Development aid (DISTALINK_REFLEX="name=value;name=value"): NVIDIA Reflex used
/// otherwise than the settings say, for a test run.
///  mode=off|on|lowlatency|boost  on: what the setting gives, the driver's low latency
///              mode and the card's clock held up; the two others: one half alone
///  sleep=0     the driver is never given the moment to hold a picture back
///  markers=0   nor told of the pictures' moments
///  limit=<us>  the driver is asked to leave that long between two pictures: it then
///              holds the stream back, which is what ReflexWatch is there to find
///  until=<s>   switched off that long after the stream first asked for it, the
///              playback going on (the card comes back to its own clock)
///  refuse=1    the driver is taken not to offer it (what the user is then told)
///  log=1|2     what the driver measured, in the log every five seconds (2: with the
///              times of the last picture it tells of)
struct ReflexTest
{
	std::string mode;
	bool sleep = true;
	bool markers = true;
	uint32_t limitUs = 0;
	double untilSec = 0.0;
	bool refuse = false;
	int log = 0;
};

const ReflexTest &ReflexOptions()
{
	static const ReflexTest test = [] {
		ReflexTest read;
		char buffer[256];
		size_t length = 0;
		if(getenv_s(&length, buffer, sizeof(buffer), "DISTALINK_REFLEX") != 0 || length == 0)
			return read;
		const std::string_view text(buffer);
		size_t at = 0;
		while(at < text.size())
		{
			size_t end = text.find(';', at);
			if(end == std::string_view::npos)
				end = text.size();
			const std::string_view item = text.substr(at, end - at);
			at = end + 1;
			const size_t equals = item.find('=');
			if(equals == std::string_view::npos)
				continue;
			const std::string_view name = item.substr(0, equals);
			const std::string value(item.substr(equals + 1));
			if(name == "mode")
				read.mode = value;
			else if(name == "sleep")
				read.sleep = value != "0";
			else if(name == "markers")
				read.markers = value != "0";
			else if(name == "limit")
				read.limitUs = static_cast<uint32_t>(std::max(0, std::atoi(value.c_str())));
			else if(name == "until")
				read.untilSec = std::atof(value.c_str());
			else if(name == "refuse")
				read.refuse = value == "1";
			else if(name == "log")
				read.log = std::atoi(value.c_str());
		}
		return read;
	}();
	return test;
}

/// Windows 11 no longer honours a request for accurate timers from a program
/// whose window is covered or minimised and that makes no sound: its waits go
/// back to steps of 15.6 ms, and whatever is paced with them comes in fits and
/// starts (a stream watched with the sound off behind another window, the test
/// playback). keep: the request holds whatever the window does; otherwise the
/// system decides again. (Does nothing before Windows 11.)
void KeepTimerResolution(bool keep)
{
	PROCESS_POWER_THROTTLING_STATE state{};
	state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
	state.ControlMask = keep ? 0x4 /* PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION */ : 0;
	state.StateMask = 0;
	SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
}

/// Development aid (DISTALINK_FG_ORACLE=<folder>): the folder that holds the
/// exact motion of a test scene, one file per pair of pictures.
const std::wstring &OracleDir()
{
	static const std::wstring folder = [] {
		wchar_t text[512];
		size_t length = 0;
		if(_wgetenv_s(&length, text, std::size(text), L"DISTALINK_FG_ORACLE") != 0 || length == 0)
			return std::wstring();
		return std::wstring(text);
	}();
	return folder;
}

/// GPU time of the upscaling stage above which DLSS, FSR or XeSS is given up for the
/// stream. Development aid (DISTALINK_TEMPORAL_MS=<milliseconds>): another budget,
/// to see that happen on a graphics card that is fast enough.
double TemporalBudgetMs()
{
	static const double budget = [] {
		wchar_t text[32];
		size_t length = 0;
		if(_wgetenv_s(&length, text, std::size(text), L"DISTALINK_TEMPORAL_MS") != 0 || length == 0)
			return kTemporalSlowGpuMs;
		const double asked = _wtof(text);
		return asked > 0.0 ? asked : kTemporalSlowGpuMs;
	}();
	return budget;
}

/// A field of motion as a file: "PSRF", width, height, then pairs of floats.
bool LoadMotionFile(const std::filesystem::path &file, std::vector<float> &motion, int &width, int &height)
{
	FILE *in = nullptr;
	if(_wfopen_s(&in, file.c_str(), L"rb") != 0 || !in)
		return false;
	uint32_t header[3] = {};
	bool ok = std::fread(header, sizeof(header), 1, in) == 1 && header[0] == 0x46525350u && header[1] > 0 && header[1] <= 8192 && header[2] > 0
			&& header[2] <= 8192;
	if(ok)
	{
		width = static_cast<int>(header[1]);
		height = static_cast<int>(header[2]);
		motion.resize(static_cast<size_t>(width) * height * 2);
		ok = std::fread(motion.data(), sizeof(float), motion.size(), in) == motion.size();
	}
	std::fclose(in);
	return ok;
}

void SaveMotionFile(const std::filesystem::path &file, const std::vector<float> &motion, int width, int height)
{
	FILE *out = nullptr;
	if(_wfopen_s(&out, file.c_str(), L"wb") != 0 || !out)
		return;
	const uint32_t header[3] = { 0x46525350u, static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
	std::fwrite(header, sizeof(header), 1, out);
	std::fwrite(motion.data(), sizeof(float), motion.size(), out);
	std::fclose(out);
}

int Even(int value)
{
	return value & ~1;
}

/// Whether the picture's samples have more than 8 bits, from the format the
/// decoder really produced (for a picture on the graphics card, the one behind it).
bool TenBitFrame(const AVFrame *frame)
{
	AVPixelFormat format = static_cast<AVPixelFormat>(frame->format);
	if(format == AV_PIX_FMT_D3D11 && frame->hw_frames_ctx)
		format = reinterpret_cast<AVHWFramesContext *>(frame->hw_frames_ctx->data)->sw_format;
	const AVPixFmtDescriptor *descriptor = av_pix_fmt_desc_get(format);
	return descriptor && descriptor->comp[0].depth > 8;
}

/// An SDR colour (gamma 2.2, BT.709) turned, in place, into the values of an
/// HDR10 picture (PQ, BT.2020) with its white at whiteNits: what the shaders'
/// SdrToHdr does, for a colour the processor fills a target with.
void SdrToHdr10(float color[3], float whiteNits)
{
	double linear[3];
	for(int i = 0; i < 3; i++)
		linear[i] = std::pow(std::clamp(static_cast<double>(color[i]), 0.0, 1.0), 2.2);
	const double wide[3] = {
		0.6274 * linear[0] + 0.3293 * linear[1] + 0.0433 * linear[2],
		0.0691 * linear[0] + 0.9195 * linear[1] + 0.0114 * linear[2],
		0.0164 * linear[0] + 0.0880 * linear[1] + 0.8956 * linear[2],
	};
	constexpr double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
	for(int i = 0; i < 3; i++)
	{
		const double p = std::pow(std::max(wide[i] * whiteNits / 10000.0, 0.0), m1);
		color[i] = static_cast<float>(std::pow((c1 + c2 * p) / (1.0 + c3 * p), m2));
	}
}

/// A screenshot asked for as a ".raw" file: the values as they go to the
/// display, 10 bits and HDR included (a development aid, to check them).
bool IsRawShot(const std::filesystem::path &file)
{
	return _wcsicmp(file.extension().c_str(), L".raw") == 0;
}

/// Saturation, hue and colour temperature as one RGB matrix (rows R, G, B).
/// Saturation and hue move the colours around the grey axis and keep their
/// luminance (the weights of the picture's primaries: BT.709, or BT.2020 for
/// an HDR10 picture); the temperature then weighs red against blue without
/// changing the brightness of white. With everything at rest this is the
/// identity.
void ColorMatrix(const RenderConfig &config, bool bt2020, float rowR[4], float rowG[4], float rowB[4])
{
	const double saturation = 1.0 + std::clamp(config.saturation, -50, 50) / 50.0;
	const double angle = std::clamp(config.hue, -180, 180) * (3.14159265358979323846 / 180.0);
	const double c = std::cos(angle) * saturation;
	const double s = std::sin(angle) * saturation;
	const double lr = bt2020 ? 0.2627 : 0.2126, lb = bt2020 ? 0.0593 : 0.0722;
	const double lg = 1.0 - lr - lb;
	// The turning part: its rows sum to zero (greys stay grey) and it leaves
	// the luminance alone. The middle row follows from those two conditions
	// (0.143, 0.140, -0.283 with the BT.709 weights).
	const double turnG[3] = { (lr * lr + lb * (1.0 - lr)) / lg, lr - lb, -(lr * (1.0 - lb) + lb * lb) / lg };
	// Grey part, plus what remains of the colour once turned by the angle.
	double m[3][3] = {
		{ lr + c * (1.0 - lr) - s * lr, lg - c * lg - s * lg, lb - c * lb + s * (1.0 - lb) },
		{ lr - c * lr + s * turnG[0], lg + c * (1.0 - lg) + s * turnG[1], lb - c * lb + s * turnG[2] },
		{ lr - c * lr - s * (1.0 - lr), lg - c * lg + s * lg, lb + c * (1.0 - lb) + s * lb },
	};
	const double warmth = std::clamp(config.temperature, -50, 50) / 50.0;
	double gain[3] = { 1.0 + 0.22 * warmth, 1.0 + 0.02 * warmth, 1.0 - 0.22 * warmth };
	const double white = lr * gain[0] + lg * gain[1] + lb * gain[2];
	float *rows[3] = { rowR, rowG, rowB };
	for(int row = 0; row < 3; row++)
	{
		for(int column = 0; column < 3; column++)
			rows[row][column] = static_cast<float>(m[row][column] * gain[row] / white);
		rows[row][3] = 0.0f;
	}
}

} // namespace

Renderer::Renderer() = default;

Renderer::~Renderer()
{
	Stop();
}

bool Renderer::Start(HWND window, D3DDevice *device, std::wstring rtxDataDir)
{
	if(running_)
		return true;
	window_ = window;
	device_ = device;
	rtxDataDir_ = std::move(rtxDataDir);
	rtxThere_ = device_->Info().Nvidia() && RtxVideo::ModuleInstalled() && !rtxDataDir_.empty();
	rtxPending_ = rtxThere_.load();
	rtxRequested_ = false;
	rtxLoaded_ = false;
	// (FSR and XeSS run on any graphics card: nothing here depends on its maker)
	upscalersPending_ = Upscalers::ModuleInstalled();
	upscalersRequested_ = false;
	streamEndedUs_ = idleDrawnUs_ = 0;
	deviceLost_ = false;
	// Started again after a device loss, it begins like a new one: nothing decided
	// for the stream that was on screen still holds (the accurate timer among them,
	// which each stream asks for when its first picture comes).
	preparedForStream_ = false;
	prepareVsr_ = false;
	timerPeriodSet_ = false;
	// (NVIDIA Reflex is looked for again: the device may be another card's)
	reflexMissing_ = false;
	reflexFlags_ = reflexPausedFlags_ = 0;
	reflexMarkers_ = reflexBegun_ = reflexSleepDue_ = reflexHeld_ = false;
	reflexCheckUs_ = 0;
	wasHidden_ = false;
	fgTurnUs_ = 0;
	wideRefused_ = hdrRefused_ = false;
	rtxHdrFailed_ = false;
	occluded_ = false;
	drawnTold_ = false;
	fpsWindowStartUs_ = 0;
	fpsWindowFrames_ = 0;
	fpsWindowNews_ = 0;
	fps_ = 0;
	renderMs_ = 0;
	fgHavePrevious_ = false;
	fgFailed_ = fgGivenUp_ = false;
	fgLive_ = false;
	fgShown_ = nullptr;
	fgStepMore_ = 0;
	fgLateCycles_ = 0;
	windowPass_ = {};
	lastMotionUs_ = 0;
	shownWindowPictures_ = 0;
	displayFps_ = 0;
	vsrFailed_ = vsrSdkFailed_ = vsrJudgedInactive_ = false;
	dlssFailed_ = dlssInUse_ = false;
	neuralFailed_ = neuralInUse_ = neuralUnfit_ = neuralStarting_ = relit_ = false;
	moduleFailed_ = moduleInUse_ = false;
	temporalOff_ = temporalWaited_ = false;
	temporalSlowFrames_ = 0;
	temporalWidth_ = temporalHeight_ = 0;
	temporalSizeUs_ = 0;
	temporalChoiceSeen_ = temporalChoices_;
	{
		std::lock_guard lock(stateMutex_);
		technologyFailedNotice_.clear();
		temporalSlowNotice_.clear();
	}
	lastDlssFrameUs_ = 0;
	vsrSamples_ = 0;
	vsrGpuMsSum_ = 0;
	matrixKey_ = -1;
	frameEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	wakeEvent_ = CreateEventW(nullptr, FALSE, TRUE, nullptr);

	videoDevice_ = wil::com_ptr<ID3D11Device>(device_->Device()).try_query<ID3D11VideoDevice>();
	videoContext_ = wil::com_ptr<ID3D11DeviceContext>(device_->Context()).try_query<ID3D11VideoContext>();
	vsrDriverAvailable_ = videoDevice_ && videoContext_ && (device_->Info().Nvidia() || device_->Info().Intel());

	RECT client{};
	GetClientRect(window_, &client);
	pendingWidth_ = client.right - client.left;
	pendingHeight_ = client.bottom - client.top;

	running_ = true;
	thread_ = std::thread([this] { ThreadMain(); });
	return true;
}

void Renderer::Stop()
{
	// Messages are dispatched while waiting below, and one of them can ask for this
	// again (the window closed during a rebuild): the first call finishes the work.
	if(!thread_.joinable() || stopping_.exchange(true))
		return;
	running_ = false;
	SetEvent(wakeEvent_);

	// DXGI may send messages to the window while the thread shuts down: keep
	// dispatching them instead of blocking in join().
	HANDLE handle = thread_.native_handle();
	for(;;)
	{
		DWORD result = MsgWaitForMultipleObjects(1, &handle, FALSE, 5000, QS_ALLINPUT);
		if(result == WAIT_OBJECT_0 + 1)
		{
			MSG message;
			while(PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
			{
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
			continue;
		}
		break;
	}
	thread_.join();
	FailScreenshots();
	ClearQueue();
	CloseHandle(frameEvent_);
	frameEvent_ = nullptr;
	{
		// (a picture for behind the interface can come at this very moment: see SetBackdrop)
		std::lock_guard lock(stateMutex_);
		CloseHandle(wakeEvent_);
		wakeEvent_ = nullptr;
	}
	stopping_ = false;
}

void Renderer::Resize(int width, int height)
{
	if(width <= 0 || height <= 0)
		return;
	{
		std::lock_guard lock(stateMutex_);
		pendingWidth_ = width;
		pendingHeight_ = height;
		resizePending_ = true;
		redrawPending_ = true;
	}
	if(wakeEvent_)
		SetEvent(wakeEvent_);
}

void Renderer::SetIdleColor(float red, float green, float blue)
{
	{
		std::lock_guard lock(stateMutex_);
		idleColor_[0] = red;
		idleColor_[1] = green;
		idleColor_[2] = blue;
		redrawPending_ = true;
	}
	if(wakeEvent_)
		SetEvent(wakeEvent_);
}

void Renderer::SetConfig(const RenderConfig &config)
{
	{
		std::lock_guard lock(stateMutex_);
		if(config.upscaler != config_.upscaler || config.dlssModel != config_.dlssModel || config.fsrVersion != config_.fsrVersion
				|| config.enlargeBefore != config_.enlargeBefore || config.vsrQuality != config_.vsrQuality || config.dlss5Folder != config_.dlss5Folder)
			temporalChoices_++;
		if(config.frameGen != config_.frameGen || config.frameGenEngine != config_.frameGenEngine || config.vfgMode != config_.vfgMode
				|| config.frameGenAdapt != config_.frameGenAdapt || config.upscaler != config_.upscaler || config.dlssModel != config_.dlssModel
				|| config.fsrVersion != config_.fsrVersion || config.enlargeBefore != config_.enlargeBefore || config.vsrQuality != config_.vsrQuality
				|| config.dlss5Folder != config_.dlss5Folder)
			fgChoices_++;
		configChanges_++;
		config_ = config;
		redrawPending_ = true;
	}
	const auto pacing = config.pacing == "smooth" ? Pacing::Smooth : config.pacing == "latency" ? Pacing::Latency : Pacing::Auto;
	{
		std::lock_guard lock(queueMutex_);
		if(pacing_ != pacing)
		{
			pacing_ = pacing;
			arrivals_.Replan();
			if(pacing_ == Pacing::Latency && !queue_.empty())
			{
				TrimQueueLocked(1);
				queue_.front().dueUs = queue_.front().arrivalUs;
			}
		}
	}
	if(streaming_)
		RequestStreamGraphics();
	if(wakeEvent_)
		SetEvent(wakeEvent_);
}

void Renderer::SetStreaming(bool streaming, bool still)
{
	if(streaming)
	{
		still_ = still; // (kept when it ends: what is left behind depends on what it was)
		RequestStreamGraphics(); // (before the stream is seen: its first picture waits for it)
	}
	streaming_ = streaming;
	if(!streaming)
		ClearQueue();
	{
		std::lock_guard lock(stateMutex_);
		redrawPending_ = true;
	}
	if(wakeEvent_)
		SetEvent(wakeEvent_);
}

void Renderer::ClearQueue()
{
	std::lock_guard lock(queueMutex_);
	for(auto &entry : queue_)
		av_frame_free(&entry.frame);
	queue_.clear();
	arrivals_.Clear();
}

void Renderer::SubmitFrame(AVFrame *frame)
{
	if(!frame)
		return;
	if(!running_ || !streaming_)
	{
		av_frame_free(&frame);
		return;
	}

	const int64_t now = NowUs();
	{
		std::lock_guard lock(queueMutex_);
		// The stream may have ended while this picture was on its way: the queue was
		// emptied then, and what comes after must not stay in it (it would be the
		// first picture of the next stream).
		if(!streaming_)
		{
			av_frame_free(&frame);
			return;
		}
		using Use = ArrivalPace::Use;
		const ArrivalPace::Turn turn = arrivals_.Came(now,
				fgLive_ ? Use::Generated : pacing_ == Pacing::Latency || newestOnly_ ? Use::Newest : pacing_ == Pacing::Smooth ? Use::Evenest : Use::Even);
		queue_.push_back(QueuedFrame{ frame, now, turn.dueUs });
		TrimQueueLocked(turn.most);
	}
	SetEvent(frameEvent_);
}

void Renderer::TrimQueueLocked(size_t limit)
{
	while(queue_.size() > limit)
	{
		av_frame_free(&queue_.front().frame);
		queue_.pop_front();
		dropped_++;
	}
}

DWORD Renderer::FrameWaitMsLocked() const
{
	if(queue_.empty())
		return 100;
	const int64_t left = queue_.front().dueUs - NowUs();
	return left > 700 ? static_cast<DWORD>(std::max<int64_t>(1, left / 1000)) : 0;
}

AVFrame *Renderer::TakeDueFrame()
{
	bool vsync;
	int displayHz;
	{
		std::lock_guard lock(stateMutex_);
		vsync = config_.vsync;
		displayHz = config_.displayHz;
	}
	std::unique_lock lock(queueMutex_);
	if(FrameWaitMsLocked() != 0)
		return nullptr;
	// Leave the picture in the queue until DXGI has room. The decoder can
	// replace it during the wait, or a disconnect can discard it altogether.
	// (Room is announced once per presentation: a picture that was taken and not
	// presented leaves nothing to wait for, and waiting all the same would hold the
	// next pictures back.)
	// Not while pictures are generated: taking a picture of the stream and giving the
	// display its pictures are then two different things (see ServeRefreshes). Nor while
	// the pacer chooses a refresh for each picture: it hands each one over once the refresh
	// before has passed, which keeps them one at a time by itself, and a picture that
	// waited here for the one before to be shown would count as late in the stream's own
	// rhythm. The pictures would be held longer for it, and so make the next ones wait: a
	// whole picture of delay that never went away again (measured).
	if(vsync && frameLatencyWaitable_ && presentedSinceWait_ && !fgLive_ && paceMode_ != 1 && !deviceLost_ && !occluded_)
	{
		lock.unlock();
		TakeRoom(LongestForRoomMs(displayHz));
		presentedSinceWait_ = false;
		lock.lock();
	}
	if(queue_.empty() || !streaming_ || !running_)
		return nullptr;
	AVFrame *frame = queue_.front().frame;
	lastTakenUs_ = queue_.front().arrivalUs;
	lastTakenDueUs_ = queue_.front().dueUs;
	queue_.pop_front();
	return frame;
}

RenderStats Renderer::Stats() const
{
	std::lock_guard lock(stateMutex_);
	RenderStats copy = stats_;
	copy.framesDropped = dropped_.load();
	return copy;
}

void Renderer::FailScreenshots()
{
	std::vector<ScreenshotRequest> requests;
	{
		std::lock_guard lock(stateMutex_);
		requests.swap(screenshots_);
	}
	for(auto &request : requests)
	{
		MainThread::Post([done = std::move(request.done), file = std::move(request.file)] {
			if(done)
				done(false, file);
		});
	}
}

void Renderer::ReportDeviceLost(HRESULT hr)
{
	if(deviceLost_.exchange(true))
		return;
	LogError("render", "The graphics device was lost: {} (reason {})", HresultText(hr), HresultText(device_->Device()->GetDeviceRemovedReason()));
	MainThread::Post([callback = deviceLostCallback_] {
		if(callback)
			callback();
	});
}

void Renderer::RequestScreenshot(std::filesystem::path file, bool source, std::function<void(bool, std::filesystem::path)> done)
{
	{
		std::lock_guard lock(stateMutex_);
		screenshots_.push_back(ScreenshotRequest{ std::move(file), source, std::move(done) });
		redrawPending_ = true;
	}
	if(wakeEvent_)
		SetEvent(wakeEvent_);
}

// --------------------------------------------------------------- render thread

void Renderer::RequestRtxCapabilities()
{
	bool asked = rtxPending_ && !rtxRequested_.exchange(true);
	asked = (upscalersPending_ && !upscalersRequested_.exchange(true)) || asked;
	if(asked && wakeEvent_)
		SetEvent(wakeEvent_);
}

bool Renderer::GetKnownGraphics(KnownGraphics &known) const
{
	if(rtxPending_ || upscalersPending_ || graphicsUnsure_)
		return false;
	known.vsr = vsrSdkAvailable_;
	known.hdr = rtxHdrAvailable_;
	known.dlss = dlssAvailable_;
	known.fsr = fsrAvailable_;
	known.xess = xessAvailable_;
	std::lock_guard lock(stateMutex_);
	known.fsrName = fsrName_;
	known.xessName = xessName_;
	return true;
}

// Return true when this stream needs optional technologies that have not been loaded yet.
bool Renderer::RequestStreamGraphics()
{
	if((!rtxThere_ || rtxLoaded_) && !upscalersPending_)
		return false;
	bool module, nvidia;
	{
		std::lock_guard lock(stateMutex_);
		const auto method = RequestedUpscaler(config_);
		module = method == "fsr" || method == "xess" || method == "d3d12copy";
		// (FSR and XeSS follow an enlargement that may be RTX Video Super Resolution's)
		const bool vsr = method == "auto" || method == "vsr_sdk" || method == "dlss5" || ((module || method == "dlss") && config_.enlargeBefore == "auto");
		const bool hdr = config_.rtxHdr && config_.hdrOutput != "off" && (config_.displayHdr || config_.forceHdr);
		// (what it is known not to do here is not loaded for)
		nvidia = rtxPending_ ? vsr || hdr || method == "dlss" : (vsr && vsrSdkAvailable_) || (hdr && rtxHdrAvailable_) || (method == "dlss" && dlssAvailable_);
	}
	// The module of FSR and XeSS brings a second graphics device and two large
	// libraries: only for a stream that uses one of them. (Once it is known what it can
	// do, the picture that needs it starts it: see StartModule.)
	bool waiting = false, asked = false;
	if(nvidia && rtxThere_ && !rtxLoaded_)
	{
		waiting = true;
		asked = !rtxRequested_.exchange(true);
	}
	if(module && upscalersPending_)
	{
		waiting = true;
		asked = !upscalersRequested_.exchange(true) || asked;
	}
	if(asked && wakeEvent_)
		SetEvent(wakeEvent_);
	return waiting;
}

/// Loads what was asked for. Loading NGX also loads the feature libraries: the home screen
/// only needs the adapter and the display. Once for the settings that show what the card can
/// do, and for each stream that uses them.
void Renderer::LoadGraphics()
{
	const bool nvidia = rtxThere_ && !rtxLoaded_ && rtxRequested_ && !neural_.Loading();
	const bool module = upscalersPending_ && upscalersRequested_;
	if(deviceLost_ || (!nvidia && !module))
		return;
	// (it holds this thread for up to two seconds the first time: not in the middle of a change
	// of what is behind the interface, nor before a still picture has been shown without it;
	// once pictures come through, that change is not on screen any more, wherever it had got to)
	if(!haveScaled_ && (BackdropMoving() || (stillShown_ && streaming_)))
		return;
	{
		std::lock_guard d3d(device_->Lock());
		if(nvidia)
		{
			if(rtx_.Init(device_->Device(), device_->Context(), rtxDataDir_))
			{
				rtxLoaded_ = true;
				vsrSdkAvailable_ = rtx_.VsrAvailable();
				dlssAvailable_ = rtx_.DlssAvailable();
				rtxHdrAvailable_ = rtx_.HdrAvailable() && wideWritable_;
			}
			else
			{
				rtxThere_ = false; // (not asked again during this run)
				vsrSdkAvailable_ = dlssAvailable_ = rtxHdrAvailable_ = false;
				graphicsUnsure_ = true;
			}
			rtxPending_ = false;
			rtxRequested_ = false;
		}
		if(module)
		{
			if(upscalers_.Init(device_->Device(), device_->Context()))
			{
				{
					std::lock_guard lock(stateMutex_);
					fsrName_ = upscalers_.Name(Upscalers::Fsr);
					xessName_ = upscalers_.Name(Upscalers::Xess);
				}
				fsrAvailable_ = upscalers_.Available(Upscalers::Fsr);
				xessAvailable_ = upscalers_.Available(Upscalers::Xess);
				copyAvailable_ = upscalers_.Available(Upscalers::Copy);
				// This was to know what the card can do. The module itself (a second
				// graphics device and what the technologies hold: about 200 MB of memory
				// and 150 MB of video memory, measured) is only kept while a stream uses
				// FSR or XeSS: see RunModuleUpscaler. Starting it takes a tenth of a second.
				upscalers_.Shutdown();
			}
			else
				graphicsUnsure_ = true;
			upscalersPending_ = false;
		}
	}
	if(!streaming_)
		streamEndedUs_ = NowUs(); // (loaded to be asked, or for a stream that may never come)
	if(capabilitiesChanged_)
		MainThread::Post(capabilitiesChanged_);
}

/// Without a stream, what only a stream needs goes back to the computer: what NVIDIA's libraries
/// hold, then what the driver keeps at hand for the next pictures. After a stream enlarged by
/// RTX Video Super Resolution, measured on an RTX 5080: 876 MB reserved, 192 of them in use, and
/// 560 MB of video memory become 383, 106 and 156. A few seconds after the last picture, for a
/// stream that starts again at once.
void Renderer::GiveGraphicsBack()
{
	if(deviceLost_ || streaming_)
		return;
	const int64_t now = NowUs();
	if(streamEndedUs_ != 0 && !graphicsHeld_ && now - streamEndedUs_ > 3000000 && !rtxRequested_ && !neural_.Loading())
	{
		streamEndedUs_ = 0;
		if(rtxLoaded_)
		{
			std::lock_guard d3d(device_->Lock());
			rtxLoaded_ = false;
			rtx_.GiveBack();
		}
		idleDrawnUs_ = now - 2000000;
	}
	if(idleDrawnUs_ != 0 && now - idleDrawnUs_ > 1500000 && !BackdropMoving() && streamEndedUs_ == 0)
	{
		idleDrawnUs_ = 0;
		std::lock_guard d3d(device_->Lock());
		device_->Context()->ClearState();
		device_->Context()->Flush();
		if(const auto dxgi = wil::com_ptr<ID3D11Device>(device_->Device()).try_query<IDXGIDevice3>())
			dxgi->Trim();
	}
}

void Renderer::PrepareStreamVsr()
{
	// Once per stream, as soon as it is known whether NVIDIA's SDK is there: the
	// stream may be what starts it, a turn after its own start (Xbox sessions say
	// they stream before they connect), and the network then still loads before
	// the first picture instead of holding it up.
	if(!prepareVsr_ || (rtxRequested_ && !rtxLoaded_) || deviceLost_ || neural_.Loading())
		return;
	prepareVsr_ = false;
	if(!streaming_ || !VsrReady())
		return;
	bool wanted;
	{
		std::lock_guard lock(stateMutex_);
		const auto method = RequestedUpscaler(config_);
		// (also what enlarges the picture before DLSS, FSR or XeSS, or after DLSS 5)
		wanted = method == "auto" || method == "vsr_sdk" || method == "dlss5"
				|| ((method == "dlss" || method == "fsr" || method == "xess") && config_.enlargeBefore == "auto");
	}
	if(wanted)
	{
		std::lock_guard d3d(device_->Lock());
		rtx_.PrepareVsr();
	}
}

void Renderer::TendNeural()
{
	if(deviceLost_)
		return;
	const bool starting = neural_.Loading();
	if(std::exchange(neuralStarting_, starting) && !starting && neuralWaits_)
	{
		// (it is there, or could not start: a picture that does not move is drawn again, with
		// all that was left out; the settings send theirs through once more)
		neuralWaits_ = false;
		configChanges_++;
		if(stillShown_ && capabilitiesChanged_)
			MainThread::Post(capabilitiesChanged_);
	}
	std::wstring folder;
	if(streaming_ || graphicsHeld_)
	{
		std::lock_guard lock(stateMutex_);
		if(RequestedUpscaler(config_) == "dlss5")
			folder = config_.dlss5Folder;
	}
	if(folder.empty())
	{
		// (while a stream is under way, the picture that no longer uses it stops it; and the
		// last one is left as it was shown before what made it goes)
		// (nor while it gives way to what is behind the interface: giving it back takes a tenth
		// of a second)
		if(!streaming_ && !preparedForStream_ && !BackdropMoving() && neural_.Started())
		{
			std::lock_guard d3d(device_->Lock());
			StopNeural();
		}
		return;
	}
	// (after RTX Video, which every picture may need: one is started at a time)
	if(neural_.Loading())
	{
		if(!neuralUnfit_)
			neural_.StillWanted(folder); // (left and come back to in the meantime)
		return;
	}
	if(neural_.Settled(folder) || neuralFailed_ || neuralUnfit_ || temporalOff_ || (rtxRequested_ && !rtxLoaded_))
		return;
	std::lock_guard d3d(device_->Lock());
	// (what nearly every stream is, until its first picture says otherwise)
	if(neural_.Where(folder) == NeuralRender::State::Loading)
		neural_.Start(device_->Device(), device_->Context(), folder, rtxDataDir_, 1920, 1080, wakeEvent_);
	neuralStarting_ = neural_.Loading();
}

void Renderer::ThreadMain()
{
	SetThreadDescription(GetCurrentThread(), L"Distalink render");
	DWORD taskIndex = 0;
	HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Games", &taskIndex);

	// Generated pictures are shown a few milliseconds apart: a timer that is
	// accurate to a fraction of one (Windows 10 1803 and later; without it the
	// wait ends with a short spin instead).
	paceTimer_ = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);

	// A start that fails must not leave the window black for good: the window can
	// still hold, for a moment, the swap chain of a device that went away (it
	// refuses a new one until then), and a new device can go too while it starts.
	// So the start is tried again every second, and a device lost meanwhile goes
	// back to the owner, which rebuilds everything once more.
	const bool rtxWanted = rtxThere_;
	const bool upscalersWanted = upscalersPending_;
	bool ready = false;
	for(int attempt = 0;; attempt++)
	{
		{
			std::lock_guard d3d(device_->Lock());
			if(!deviceLost_)
				ready = (swapChain_ || CreateSwapChain()) && CreatePipeline();
			rtxThere_ = rtxPending_ = ready && rtxWanted;
			upscalersPending_ = ready && upscalersWanted;
			graphicsUnsure_ = !ready;
			if(rtxPending_ || upscalersPending_)
			{
				// These upscalers write their result into a texture opened for unordered access.
				UINT support = 0;
				const bool writable = SUCCEEDED(device_->Device()->CheckFormatSupport(DXGI_FORMAT_B8G8R8A8_UNORM, &support))
						&& (support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW) != 0;
				// The same for 10-bit pictures (HDR, or an SDR picture kept in 10 bits).
				support = 0;
				wideWritable_ = SUCCEEDED(device_->Device()->CheckFormatSupport(kWideFormat, &support))
						&& (support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW) != 0;
				if(!writable)
				{
					rtxThere_ = rtxPending_ = false;
					upscalersPending_ = false;
					LogInfo("render", "This graphics card cannot be used with the upscalers of NVIDIA, AMD and Intel (no writable BGRA textures)");
				}
				else if(known_)
				{
					// (found out by an earlier run on this card with this driver: nothing is
					// loaded for the settings to say it again)
					if(rtxPending_.exchange(false))
					{
						vsrSdkAvailable_ = known_->vsr;
						dlssAvailable_ = known_->dlss;
						rtxHdrAvailable_ = known_->hdr && wideWritable_;
					}
					if(upscalersPending_.exchange(false))
					{
						fsrAvailable_ = known_->fsr;
						xessAvailable_ = known_->xess;
						copyAvailable_ = true;
						std::lock_guard lock(stateMutex_);
						fsrName_ = known_->fsrName;
						xessName_ = known_->xessName;
					}
				}
			}
		}
		if(!ready && attempt == 0)
			LogError("render", "The renderer could not start; no video will be shown until it can");
		else if(ready && attempt > 0)
			LogInfo("render", "The renderer started at attempt {}", attempt + 1);
		// (what the graphics card can do is told after the first attempt, and again
		// when a later one succeeds)
		if((ready || attempt == 0) && capabilitiesChanged_)
		{
			MainThread::Post([callback = capabilitiesChanged_] {
				if(callback)
					callback();
			});
		}
		if(ready || !running_)
			break;
		if(!deviceLost_)
		{
			const HRESULT removed = device_->Device()->GetDeviceRemovedReason();
			if(removed != S_OK)
				ReportDeviceLost(removed);
		}
		// Nothing is drawn meanwhile: a screenshot asked for gets its answer at once.
		FailScreenshots();
		WaitForSingleObject(wakeEvent_, 1000);
	}

	while(running_ && ready)
	{
		// The device can go while nothing is shown (window minimised, no stream) and
		// with errors other than the two a presentation names: asked on every turn.
		if(!deviceLost_)
		{
			const HRESULT removed = device_->Device()->GetDeviceRemovedReason();
			if(removed != S_OK)
				ReportDeviceLost(removed);
		}

		const bool streamingNow = streaming_;
		if(streamingNow && preparedForStream_ && stillShown_ != still_)
		{
			// (a stream took over from a still picture, or the other way round, without this
			// thread seeing the moment between the two)
			stillShown_ = still_;
			ForgetKept();
		}
		if(streamingNow && !preparedForStream_)
		{
			// A stream is starting. Frame pacing relies on waits being accurate to
			// the millisecond, whatever the rest of the application asked for.
			preparedForStream_ = true;
			stillShown_ = still_;
			ForgetKept();
			timerPeriodSet_ = timeBeginPeriod(1) == TIMERR_NOERROR;
			KeepTimerResolution(true);
			// Its figures start from nothing (not from the end of the stream before).
			fpsWindowStartUs_ = 0;
			fpsWindowFrames_ = 0;
			fpsWindowNews_ = 0;
			fps_ = 0;
			renderMs_ = 0;
			shownWindowPictures_ = 0;
			displayFps_ = 0;
			fgGivenUp_ = false;
			fgStepMore_ = 0;
			fgLateCycles_ = 0;
			fgSlowerUntilUs_ = 0;
			fgMissed_ = 0;
			// (so do the counts it shows, and nothing of the stream before is reported
			// while this one has no picture drawn yet)
			presented_ = 0;
			shownPictures_ = 0;
			dropped_ = 0;
			displayDelayMs_ = 0;
			evenness_ = -1;
			evenFigures_ = {};
			// (nothing is known yet of this stream's rhythm, nor of the display's)
			{
				DisplayPacer::Tuning tuning;
				tuning.guardUs = PaceOption("guard", 0.0);
				tuning.afterUs = PaceOption("after", 0.0);
				tuning.keepUs = PaceOption("keep", 0.0);
				tuning.stickUs = PaceOption("stick", 0.0);
				pacer_.SetTuning(tuning);
			}
			RestartPacer(0, true);
			paceRetryUs_ = 0;
			paceGaveUps_ = 0;
			refreshClock_.Reset(0.0);
			clockMissing_ = 0;
			// (a fence that did not answer during the last stream is asked again)
			if(doneFence_)
				doneFailed_ = false;
			doneTimeouts_ = 0;
			doneRestUs_ = 0;
			rhythmReportUs_ = NowUs();
			// (NVIDIA Reflex: what the driver did during the stream before says nothing of this one)
			reflexHeld_ = false;
			reflexPausedFlags_ = 0;
			reflexSinceUs_ = 0;
			reflexWatch_.Reset();
			reflexSleepSumUs_ = reflexSleepMaxUs_ = reflexKeptSumUs_ = 0;
			reflexSleeps_ = 0;
			wasHidden_ = false;
			fgTurnUs_ = 0;
			// (looked for now when this stream wants it, not while its first picture
			// waits: loading the module and starting the driver's interface takes a moment)
			if(!deviceLost_)
			{
				RenderConfig wanted;
				{
					std::lock_guard lock(stateMutex_);
					wanted = config_;
				}
				if(ReflexWanted(wanted) != 0)
				{
					std::lock_guard d3d(device_->Lock());
					OpenReflex();
				}
				// (asked for by the first picture, not by this look)
				reflexSinceUs_ = 0;
			}
			{
				std::lock_guard lock(stateMutex_);
				stats_ = RenderStats{};
			}
			// Get the AI upscaler ready before the first picture: now, or as soon as
			// NVIDIA's SDK has started (this very stream may be what starts it, below).
			prepareVsr_ = true;
			PrepareStreamVsr();
			TendNeural();
		}

		DWORD waitMs = 1000;
		if(streamingNow)
		{
			std::lock_guard lock(queueMutex_);
			waitMs = FrameWaitMsLocked();
		}
		if(BackdropMoving() && !(streamingNow && haveScaled_))
			waitMs = 0; // (the picture behind the interface is on its way to another)
		if(waitMs != 0)
		{
			WaitForWork(waitMs);
			if(!running_)
				break;
		}
		// (frame generation: the refreshes whose time has come get their picture)
		if(fgLive_ && streaming_)
		{
			PictureReady();
			ServeRefreshes(NowUs());
		}

		ApplyPendingResize();
		LoadGraphics();
		PrepareStreamVsr();
		TendNeural();

		AVFrame *frame = streaming_ ? TakeDueFrame() : nullptr;
		if(frame && (deviceLost_ || !streaming_))
		{
			// Nothing can be drawn any more (the owner is about to restart us), or the
			// stream ended while this picture was kept for the next turn.
			ForgetSource(frame);
			av_frame_free(&frame);
			FailScreenshots();
			continue;
		}
		if(frame)
		{
			if(occluded_)
			{
				// Minimised or hidden: nothing to draw, just keep the queue moving.
				std::lock_guard d3d(device_->Lock());
				if(swapChain_->Present(0, DXGI_PRESENT_TEST) != DXGI_STATUS_OCCLUDED)
					occluded_ = false;
			}
			// A minimised window too: Windows does not always say it through the
			// presentation, which then goes on being accepted for a window nobody sees,
			// with all the work that makes its picture. (Unless a screenshot is asked
			// for: it is taken from a picture drawn for it, as it always was.)
			bool hidden = occluded_;
			if(!hidden && IsIconic(window_))
			{
				std::lock_guard lock(stateMutex_);
				hidden = screenshots_.empty();
			}
			if(!hidden)
			{
				if(wasHidden_)
				{
					// (shown again: its pictures per second are counted from now, not
					// over the time nothing was drawn)
					wasHidden_ = false;
					fpsWindowStartUs_ = 0;
					fpsWindowFrames_ = 0;
					fpsWindowNews_ = 0;
					shownWindowPictures_ = 0;
				}
				DrawFrame(frame);
			}
			else
			{
				wasHidden_ = true;
				FailScreenshots(); // nothing is drawn for a window that is not shown
				// (nor is the graphics card kept at its highest clock for it)
				PauseReflex();
				PauseRefreshes();
				// (whoever watches the stream still gets its picture)
				if(probing_)
					ProbeHidden(frame);
				// (and the figures say that nothing is shown)
				ExpireFigures();
			}
			ForgetSource(frame);
			av_frame_free(&frame);
			// (NVIDIA Reflex: the picture is shown; the driver's wait comes before the next)
			ReflexSleep();
			continue;
		}

		bool redraw;
		{
			std::lock_guard lock(stateMutex_);
			redraw = redrawPending_;
			redrawPending_ = false;
		}
		if(deviceLost_)
		{
			FailScreenshots();
			continue;
		}
		if(!streaming_)
		{
			// No picture will come: a screenshot still waiting gets its answer.
			FailScreenshots();
			if(preparedForStream_ || haveScaled_ || !vpInputViews_.empty() || dlssInUse_)
			{
				if(haveScaled_)
				{
					std::lock_guard d3d(device_->Lock());
					LeavePicture(stillShown_);
				}
				ForgetKept();
				preparedForStream_ = false;
				prepareVsr_ = false;
				if(timerPeriodSet_)
				{
					timeEndPeriod(1);
					timerPeriodSet_ = false;
				}
				KeepTimerResolution(false);
				// (how evenly this stream's last pictures were shown, for the log)
				if(paceMode_ != 0)
					ReportDisplayRhythm();
				RestartPacer(0);
				StopReflex();
				// A disconnected console must not retain its decoder surfaces,
				// full-resolution working textures or inference networks.
				std::lock_guard d3d(device_->Lock());
				StopRefreshes();
				device_->Context()->OMSetRenderTargets(0, nullptr, nullptr);
				ReleaseVideoProcessor();
				StopDlss();
				LeaveNeural(); // (and it goes too, unless another stream is on its way: see TendNeural)
				StopModuleUpscaler();
				frameGen_.Release();
				ReleaseNetworks();
				motion_.Release();
				// (the next stream starts with the fine motion field again)
				motion_.SetLight(false);
				ReleaseSizeDependent();
				rtx_.ReleaseVsr();
				lastMotionUs_ = 0;
				rtx_.ReleaseHdr();
				streamEndedUs_ = NowUs(); // (and NVIDIA's libraries in a moment: see GiveGraphicsBack)
				rtxHdrFailed_ = false;
				// The next stream may ask the display path again.
				wideRefused_ = false;
				hdrRefused_ = false;
				dlssFailed_ = false;
				neuralFailed_ = neuralUnfit_ = false;
				moduleFailed_ = false;
				temporalOff_ = false;
				temporalSlowFrames_ = 0;
				temporalSizeUs_ = 0;
				vsrFailed_ = false;
				vsrSdkFailed_ = false;
				vsrJudgedInactive_ = false;
				vsrSamples_ = 0;
				vsrGpuMsSum_ = 0;
				redraw = true;
			}
			else if(vfg_.Loading() || vfgFinest_.Loading())
			{
				// (a network that was still on its way when the stream ended)
				std::lock_guard d3d(device_->Lock());
				ReleaseNetworks();
			}
			if(redraw || BackdropMoving())
			{
				DrawIdle();
				idleDrawnUs_ = NowUs();
			}
			else
				GiveGraphicsBack();
		}
		else
		{
			// (until the stream has a picture, what is behind the interface stays)
			if(!haveScaled_ && (redraw || BackdropMoving()))
				DrawIdle();
			ExpireFigures(); // (no picture this turn: a stream that stalls shows as such)
		}
	}

	if(ready && haveScaled_ && !stillShown_ && !deviceLost_)
	{
		// (the application closes on a game: its last picture is kept like any other)
		std::lock_guard d3d(device_->Lock());
		LeavePicture(false);
	}
	StopReflex();
	vfg_.Finish();
	vfgFinest_.Finish();
	neural_.Finish();
	{
		std::lock_guard d3d(device_->Lock());
		fgLive_ = false;
		fgShown_ = nullptr;
		reflex_.Close();
		ReleaseVideoProcessor();
		StopDlss();
		StopNeural();
		StopModuleUpscaler();
		frameGen_.Release();
		ReleaseNetworks();
		motion_.Release();
		motion_.SetLight(false);
		ReleaseSizeDependent();
		ReleaseBackdrop();
		ForgetKept();
		rtx_.Shutdown();
		rtxLoaded_ = false;
		vsrSdkAvailable_ = false;
		dlssAvailable_ = false;
		rtxHdrAvailable_ = false;
		moduleInUse_ = false;
		upscalers_.Shutdown();
		fsrAvailable_ = xessAvailable_ = copyAvailable_ = false;
		{
			std::lock_guard lock(stateMutex_);
			fsrName_.clear();
			xessName_.clear();
		}
		ReleasePipeline();
		device_->Context()->ClearState();
		windowTarget_.reset();
		device_->Context()->Flush();
		swapChain_.reset();
	}
	if(frameLatencyWaitable_)
	{
		CloseHandle(frameLatencyWaitable_);
		frameLatencyWaitable_ = nullptr;
	}
	if(paceTimer_)
	{
		CloseHandle(paceTimer_);
		paceTimer_ = nullptr;
	}
	if(doneEvent_)
	{
		CloseHandle(doneEvent_);
		doneEvent_ = nullptr;
	}
	if(readyEvent_)
	{
		CloseHandle(readyEvent_);
		readyEvent_ = nullptr;
	}
	if(timerPeriodSet_)
	{
		timeEndPeriod(1);
		timerPeriodSet_ = false;
	}
	KeepTimerResolution(false);
	if(mmcss)
		AvRevertMmThreadCharacteristics(mmcss);
}

bool Renderer::CreateSwapChain()
{
	int width, height;
	{
		std::lock_guard lock(stateMutex_);
		width = std::max(pendingWidth_, 8);
		height = std::max(pendingHeight_, 8);
		resizePending_ = false;
	}

	swapChainFlags_ = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
	if(device_->TearingSupported())
		swapChainFlags_ |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

	DXGI_SWAP_CHAIN_DESC1 desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 3;
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
	desc.Scaling = DXGI_SCALING_STRETCH;
	desc.Flags = swapChainFlags_;

	HRESULT hr = device_->Factory()->CreateSwapChainForHwnd(device_->Device(), window_, &desc, nullptr, nullptr, &swapChain_);
	if(FAILED(hr))
	{
		LogError("render", "CreateSwapChainForHwnd failed: {}", HresultText(hr));
		return false;
	}
	device_->Factory()->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
	if(auto swapChain2 = swapChain_.try_query<IDXGISwapChain2>())
	{
		// Never more than one frame waiting for the display: lowest latency.
		swapChain2->SetMaximumFrameLatency(1);
		frameLatencyWaitable_ = swapChain2->GetFrameLatencyWaitableObject();
		queueLength_ = 1;
		roomTaken_ = false;
		extraSignals_ = 0;
	}
	backWidth_ = width;
	backHeight_ = height;
	outputWide_ = false;
	outputHdr_ = false;
	return true;
}

/// The swap chain starts as an ordinary one: 8 bits per colour, SDR. A stream
/// may need more: 10 bits per colour (wide), and for an HDR picture the HDR10
/// colour space (hdr), which Windows only accepts for a display in HDR mode.
/// Called with the Direct3D lock held, on the render thread.
bool Renderer::EnsureOutput(bool wide, bool hdr)
{
	if(wide == outputWide_ && hdr == outputHdr_)
		return true;
	if(hdr && !wide)
		return false; // HDR10 needs the 10 bits

	if(wide != outputWide_)
	{
		device_->Context()->OMSetRenderTargets(0, nullptr, nullptr);
		windowTarget_.reset();
		device_->Context()->Flush();
		HRESULT hr = swapChain_->ResizeBuffers(0, static_cast<UINT>(backWidth_), static_cast<UINT>(backHeight_),
				wide ? kWideFormat : kNarrowFormat, swapChainFlags_);
		if(FAILED(hr))
		{
			LogWarn("render", "The display path refused {} bits per colour: {}", wide ? 10 : 8, HresultText(hr));
			// Whatever happened to the buffers, come back to the format that worked.
			swapChain_->ResizeBuffers(0, static_cast<UINT>(backWidth_), static_cast<UINT>(backHeight_),
					outputWide_ ? kWideFormat : kNarrowFormat, swapChainFlags_);
			buffersNew_ = true;
			ApplyColorSpace();
			return false;
		}
		outputWide_ = wide;
		buffersNew_ = true;
		// A new set of buffers: the colour space is given again below.
		outputHdr_ = false;
		ApplyColorSpace();
	}

	if(hdr != outputHdr_)
	{
		const bool previous = outputHdr_;
		outputHdr_ = hdr;
		bool accepted = false;
		if(auto swapChain3 = swapChain_.try_query<IDXGISwapChain3>())
		{
			const DXGI_COLOR_SPACE_TYPE space = hdr ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
			UINT support = 0;
			accepted = SUCCEEDED(swapChain3->CheckColorSpaceSupport(space, &support))
					&& (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0 && SUCCEEDED(swapChain3->SetColorSpace1(space));
		}
		else
			accepted = !hdr; // an old system: SDR is all there is
		if(!accepted)
		{
			outputHdr_ = previous;
			ApplyColorSpace();
			LogWarn("render", "The display path refused the {} colour space", hdr ? "HDR10" : "SDR");
			return false;
		}
	}
	LogInfo("render", "Output: {}, {} bits per colour", outputHdr_ ? "HDR10 (PQ, BT.2020)" : "SDR", outputWide_ ? 10 : 8);
	return true;
}

/// Tells the swap chain again which colours its buffers hold (after they were re-created).
void Renderer::ApplyColorSpace()
{
	if(auto swapChain3 = swapChain_.try_query<IDXGISwapChain3>())
	{
		swapChain3->SetColorSpace1(outputHdr_ ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
	}
}

bool Renderer::CreatePipeline()
{
	ID3D11Device *device = device_->Device();

	if(FAILED(device->CreateVertexShader(video::VSMain, sizeof(video::VSMain), nullptr, &vertexShader_)))
		return false;

	struct PixelShader
	{
		std::span<const BYTE> bytecode;
		wil::com_ptr<ID3D11PixelShader> *shader;
	};
	const PixelShader shaders[] = {
		// (std::addressof: wil::com_ptr overloads the & operator)
		{ video::PSConvert, std::addressof(psConvert_) }, { video::PSBilinear, std::addressof(psBilinear_) },
		{ video::PSNearest, std::addressof(psNearest_) }, { video::PSBicubic, std::addressof(psBicubic_) },
		{ video::PSLanczos, std::addressof(psLanczos_) }, { video::PSFinal, std::addressof(psFinal_) },
		{ video::PSLumaReduce, std::addressof(psLumaReduce_) }, { video::PSLumaChange, std::addressof(psLumaChange_) },
		{ video::PSPeak, std::addressof(psPeak_) },
		{ video::PSAround, std::addressof(psAround_) },
		{ video::PSAroundBlur, std::addressof(psAroundBlur_) },
		{ video::PSClean, std::addressof(psClean_) },
		{ video::PSShrink, std::addressof(psShrink_) },
		{ video::PSHold, std::addressof(psHold_) },
		{ video::PSStir, std::addressof(psStir_) },
		{ backdrop::PSStill, std::addressof(psStill_) },
		{ backdrop::PSSoft, std::addressof(psSoft_) },
		{ backdrop::PSShade, std::addressof(psShade_) },
	};
	for(const auto &entry : shaders)
	{
		if(FAILED(device->CreatePixelShader(entry.bytecode.data(), entry.bytecode.size(), nullptr, entry.shader->put())))
			return false;
	}

	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	if(FAILED(device->CreateSamplerState(&sampler, &samplerLinear_)))
		return false;
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	if(FAILED(device->CreateSamplerState(&sampler, &samplerPoint_)))
		return false;

	D3D11_RASTERIZER_DESC rasterizer{};
	rasterizer.FillMode = D3D11_FILL_SOLID;
	rasterizer.CullMode = D3D11_CULL_NONE;
	rasterizer.DepthClipEnable = TRUE;
	if(FAILED(device->CreateRasterizerState(&rasterizer, &rasterizer_)))
		return false;

	D3D11_BLEND_DESC blend{};
	blend.RenderTarget[0].BlendEnable = TRUE;
	blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	if(FAILED(device->CreateBlendState(&blend, &blend_)))
		return false;

	D3D11_BUFFER_DESC buffer{};
	buffer.ByteWidth = sizeof(ShaderParams);
	buffer.Usage = D3D11_USAGE_DYNAMIC;
	buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	return SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &paramsBuffer_));
}

void Renderer::ReleaseSizeDependent()
{
	rgb_ = {};
	clean_ = {};
	around_[0] = {};
	around_[1] = {};
	temp_ = {};
	scaled_ = {};
	hdr_ = {};
	shot_ = {};
	shotSource_ = {};
	shotReady_ = false;
	shotSourceReady_ = false;
	dlssOutput_ = {};
	temporal_ = {};
	held_ = {};
	plainStage_ = {};
	stirred_[0] = stirred_[1] = {};
	temporalMotion_ = {};
	dlssDepth_.reset();
	dlssDepthWidth_ = dlssDepthHeight_ = 0;
	received_ = {};
	relit_ = false;
	fgPrevious_ = {};
	fgPicture_ = {};
	ReleaseNetworkPictures();
	fgHavePrevious_ = false;
	fgShown_ = nullptr;
	windowPass_.usable = false;
	sourceTexture_.reset();
	sourceLuma_.reset();
	sourceChroma_.reset();
	sourceWidth_ = sourceHeight_ = 0;
	sourceOf_ = nullptr;
	std::vector<uint8_t>().swap(uploadScratch_);
	haveScaled_ = false;
	probeMid_ = {};
	probeSmall_ = {};
	for(ProbeRead &read : probeReads_)
		read = {};
	lastProbeUs_ = 0;
	peakGrid_ = {};
	for(PeakRead &read : peakReads_)
		read = {};
	ResetPeak();
	StopCadence();
}

void Renderer::ReleasePipeline()
{
	vertexShader_.reset();
	psConvert_.reset();
	psBilinear_.reset();
	psNearest_.reset();
	psBicubic_.reset();
	psLanczos_.reset();
	psFinal_.reset();
	psLumaReduce_.reset();
	psLumaChange_.reset();
	psPeak_.reset();
	psAround_.reset();
	psAroundBlur_.reset();
	psClean_.reset();
	psShrink_.reset();
	psHold_.reset();
	psStir_.reset();
	psStill_.reset();
	psSoft_.reset();
	psShade_.reset();
	tableView_.reset();
	tableHeld_.reset();
	samplerLinear_.reset();
	samplerPoint_.reset();
	rasterizer_.reset();
	blend_.reset();
	depth_.reset();
	paramsBuffer_.reset();
	for(auto &query : gpuQueries_)
		query = {};
	doneFence_.reset();
	context4_.reset();
	doneFailed_ = false; // (another device may have what this one lacked)
	gpuQueryIndex_ = 0;
	gpuTimerOpen_ = false;
	upscaleGpuMs_ = 0;
	fgMotionTimer_ = {};
	fgPictureTimer_ = {};
	fgFinishedTimer_ = {};
	sharedMotionTimer_ = {};
}

void Renderer::ApplyPendingResize()
{
	if(deviceLost_)
		return;
	int width, height;
	{
		std::lock_guard lock(stateMutex_);
		if(!resizePending_)
			return;
		resizePending_ = false;
		width = std::max(pendingWidth_, 8);
		height = std::max(pendingHeight_, 8);
	}
	if(width == backWidth_ && height == backHeight_)
		return;

	std::lock_guard d3d(device_->Lock());
	device_->Context()->OMSetRenderTargets(0, nullptr, nullptr);
	windowTarget_.reset();
	HRESULT hr = swapChain_->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, swapChainFlags_);
	if(FAILED(hr))
	{
		LogError("render", "ResizeBuffers failed: {}", HresultText(hr));
		return;
	}
	backWidth_ = width;
	backHeight_ = height;
	occluded_ = false;
	ApplyColorSpace();
	buffersNew_ = true;
	// (where the picture goes in the window is worked out again with the next one)
	windowPass_.usable = false;
}

/// The final pass of one picture into the window's next buffer, as the last picture of
/// the stream left it to be done. Called with the Direct3D lock held.
bool Renderer::DrawToWindow(const Target &picture)
{
	auto *target = WindowTarget();
	if(!target || !picture.resource)
		return false;
	if(windowPass_.bars)
	{
		const float black[4] = { 0, 0, 0, 1 };
		device_->Context()->ClearRenderTargetView(target, black);
	}
	windowPass_.params.extra[3] = static_cast<float>(shownPictures_ % 61);
	DrawFinal(picture, windowPass_.compare ? Received() : nullptr, target, backWidth_, backHeight_, windowPass_.params, &windowPass_.viewport);
	if(stillShown_ && !outputHdr_)
		DrawShade(target);
	return true;
}

void Renderer::DrawFinal(const Target &picture, ID3D11ShaderResourceView *beside, ID3D11RenderTargetView *target, int width, int height, const ShaderParams &params,
		const D3D11_VIEWPORT *viewport)
{
	ID3D11ShaderResourceView *more[2] = { nullptr, tableView_.get() };
	if(params.look[3] > 0.0f)
	{
		// Clarity compares each pixel with what is around it in this very picture: its luma,
		// two hundred cells high, blurred once each way.
		const int cells = 200, across = std::clamp(cells * picture.width / std::max(picture.height, 1), 16, 800);
		if(EnsureTarget(around_[0], across, cells, false, DXGI_FORMAT_R16_FLOAT) && EnsureTarget(around_[1], across, cells, false, DXGI_FORMAT_R16_FLOAT))
		{
			ShaderParams coarse{};
			coarse.dstSize[0] = static_cast<float>(across);
			coarse.dstSize[1] = static_cast<float>(cells);
			coarse.dstSize[2] = 1.0f / across;
			coarse.dstSize[3] = 1.0f / cells;
			RunPass(psAround_.get(), picture.resource.get(), nullptr, around_[0].view.get(), across, cells, coarse);
			coarse.dir[0] = 1.0f;
			RunPass(psAroundBlur_.get(), around_[0].resource.get(), nullptr, around_[1].view.get(), across, cells, coarse);
			coarse.dir[0] = 0.0f;
			coarse.dir[1] = 1.0f;
			RunPass(psAroundBlur_.get(), around_[1].resource.get(), nullptr, around_[0].view.get(), across, cells, coarse);
			more[0] = around_[0].resource.get();
		}
	}
	device_->Context()->PSSetShaderResources(2, 2, more);
	RunPass(psFinal_.get(), picture.resource.get(), beside, target, width, height, params, viewport);
	ID3D11ShaderResourceView *none[2] = {};
	device_->Context()->PSSetShaderResources(2, 2, none);
}

ID3D11ShaderResourceView *Renderer::TableView(const std::shared_ptr<const ColorTable> &table)
{
	if(table == tableHeld_)
		return tableView_.get();
	tableHeld_ = table;
	tableView_.reset();
	if(!table)
		return nullptr;
	const UINT n = static_cast<UINT>(table->size);
	D3D11_TEXTURE3D_DESC desc{};
	desc.Width = desc.Height = desc.Depth = n;
	desc.MipLevels = 1;
	desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
	UINT support = 0;
	// (every card filters these; the finer one is only a matter of precision)
	if(FAILED(device_->Device()->CheckFormatSupport(desc.Format, &support)) || (support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) == 0)
		return nullptr;
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA data{};
	data.pSysMem = table->values.data();
	data.SysMemPitch = n * 4 * sizeof(float);
	data.SysMemSlicePitch = data.SysMemPitch * n;
	wil::com_ptr<ID3D11Texture3D> texture;
	if(FAILED(device_->Device()->CreateTexture3D(&desc, &data, &texture)) || FAILED(device_->Device()->CreateShaderResourceView(texture.get(), nullptr, &tableView_)))
		LogWarn("render", "The colour table could not be handed to the graphics card");
	return tableView_.get();
}

void Renderer::WaitForWork(DWORD waitMs)
{
	HANDLE handles[4] = { frameEvent_, wakeEvent_ };
	DWORD count = 2;
	if(fgLive_)
	{
		if(fgReadyValue_ != 0 && readyEvent_)
			handles[count++] = readyEvent_;
		if(const int64_t next = NextServeUs(); next > 0)
		{
			const int64_t left = next - NowUs();
			if(left <= 0)
				return;
			LARGE_INTEGER due;
			due.QuadPart = -left * 10; // relative, in units of 100 ns
			if(paceTimer_ && SetWaitableTimer(paceTimer_, &due, 0, nullptr, nullptr, FALSE))
				handles[count++] = paceTimer_;
			else
				waitMs = std::min(waitMs, static_cast<DWORD>(left / 1000));
		}
	}
	WaitForMultipleObjects(count, handles, FALSE, waitMs);
}

// D3D11 keeps the identity of buffer 0 across presentations. Reuse its
// view until ResizeBuffers or a device rebuild replaces the buffers.
ID3D11RenderTargetView *Renderer::WindowTarget()
{
	if(!windowTarget_)
	{
		wil::com_ptr<ID3D11Texture2D> buffer;
		if(FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&buffer)))
				|| FAILED(device_->Device()->CreateRenderTargetView(buffer.get(), nullptr, windowTarget_.put())))
			return nullptr;
	}
	return windowTarget_.get();
}

void Renderer::DrawIdle()
{
	if(deviceLost_)
		return;
	// (one picture for each refresh while it changes: none waits for the display)
	if(BackdropMoving())
		TakeRoom(50);
	float color[4];
	int sdrWhiteNits;
	{
		std::lock_guard lock(stateMutex_);
		std::memcpy(color, idleColor_, sizeof(color));
		sdrWhiteNits = config_.displaySdrWhiteNits;
	}
	{
		std::lock_guard d3d(device_->Lock());
		// The idle colour is the page's own, an SDR colour: without a picture the
		// window is an ordinary one again.
		EnsureOutput(false, false);
		// (should the way back have been refused, the swap chain still takes HDR10
		// values: the colour is placed among them at the level of SDR white instead
		// of being read as PQ codes, which would light the window at full peak)
		if(outputHdr_)
			SdrToHdr10(color, sdrWhiteNits > 0 ? static_cast<float>(sdrWhiteNits) : kSdrWhiteNits);
		auto *target = WindowTarget();
		if(!target)
			return;
		TakeBackdrop();
		if((backdrop_.resource || BackdropMoving()) && !outputHdr_)
			DrawStill(target);
		else
		{
			device_->Context()->ClearRenderTargetView(target, color);
			backdropFadeUs_ = 0;
			backdropBefore_ = {};
		}
	}
	Present();
}

bool Renderer::Present(bool own, bool again)
{
	bool vsync;
	{
		std::lock_guard lock(stateMutex_);
		// (see RefreshStep; and what is behind the interface changes at the display's own pace)
		vsync = config_.vsync || fgLive_ || !haveScaled_;
	}
	const bool tearing = !vsync && (swapChainFlags_ & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0;
	// NVIDIA Reflex follows the stream's own pictures: the driver is told of the
	// presentation of each. The pictures generated between two of them are shown
	// without a word: told of them, it would count them into a rate of its own to
	// keep, which the console's pictures cannot follow.
	const bool told = own && reflexBegun_ && reflexMarkers_;
	if(told)
		reflex_.Marker(PSR_NV_REFLEX_PRESENT_START, reflexFrame_);
	const int64_t asked = NowUs();
	lastPresentAskedUs_ = asked;
	HRESULT hr = swapChain_->Present(vsync ? 1 : 0, (tearing ? DXGI_PRESENT_ALLOW_TEARING : 0) | (again ? DXGI_PRESENT_DO_NOT_SEQUENCE : 0));
	lastPresentUs_ = NowUs();
	if(told)
		reflex_.Marker(PSR_NV_REFLEX_PRESENT_END, reflexFrame_);
	if(reflexBegun_)
	{
		// (a driver that keeps to a limit of pictures per second can do so in here,
		// for any presentation: counted with what its wait takes, see ReflexWatch)
		reflexPresentKeptUs_ += ReflexWatch::PresentKept(lastPresentUs_ - asked);
		if(own)
		{
			// (this picture is over for the driver: its wait comes before the next one)
			reflexBegun_ = false;
			reflexSleepDue_ = true;
		}
	}
	presentedSinceWait_ = true;
	// (development aid: every presentation, what it shows, and what Windows says at that
	// moment of the ones before: a script works out from them how even the motion was)
	if(TraceOn() && traceTo_ >= 0)
	{
		UINT number = 0;
		swapChain_->GetLastPresentCount(&number);
		DXGI_FRAME_STATISTICS statistics{};
		const bool readable = SUCCEEDED(swapChain_->GetFrameStatistics(&statistics)) && statistics.PresentRefreshCount == statistics.SyncRefreshCount;
		LogInfo("render", "Pres: number {} asked {} returned {} from {} to {} phase {:.4f} arrived {} told {} sync {:.0f} meant {:.0f}", number, asked, lastPresentUs_, traceFrom_,
				traceTo_, tracePhase_, traceCameUs_, readable ? statistics.PresentCount : 0u, readable ? CounterToExactUs(statistics.SyncQPCTime.QuadPart) : 0.0, traceMeantUs_);
		traceTo_ = -1;
	}
	// (development aid: a presentation that holds the thread for long is what a
	// picture given up, or a hitch in the pictures shown, usually comes from)
	if(lastPresentUs_ - asked > 10000 && TraceOn())
		LogInfo("render", "Presentation took {:.1f} ms", static_cast<double>(lastPresentUs_ - asked) / 1000.0);
	if(SUCCEEDED(hr))
	{
		buffersNew_ = false;
		if(frameLatencyWaitable_)
		{
			if(!std::exchange(roomTaken_, false))
				extraSignals_++; // (it gives back one that was not taken: see TakeRoom)
			while(extraSignals_ > 0 && WaitForSingleObject(frameLatencyWaitable_, 0) == WAIT_OBJECT_0)
				extraSignals_--;
		}
		if(!drawnTold_)
		{
			drawnTold_ = true;
			if(drawn_)
				MainThread::Post(drawn_);
		}
	}
	if(hr == DXGI_STATUS_OCCLUDED)
		occluded_ = true;
	else if(hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
		ReportDeviceLost(hr);
	else if(FAILED(hr))
	{
		// A driver error or a device that stopped answering is a lost device too,
		// when Direct3D says so.
		if(device_->Device()->GetDeviceRemovedReason() != S_OK)
			ReportDeviceLost(hr);
		else
		{
			static bool reported = false;
			if(!reported)
			{
				reported = true;
				LogError("render", "Present failed: {}", HresultText(hr));
			}
		}
	}
	return SUCCEEDED(hr);
}

void Renderer::TracePresentation(int64_t from, int64_t to, double phase, int64_t cameUs, double meantUs)
{
	if(!TraceOn())
		return;
	traceFrom_ = from;
	traceTo_ = to;
	tracePhase_ = phase;
	traceCameUs_ = cameUs;
	traceMeantUs_ = meantUs;
}

/// Looks for NVIDIA Reflex on this device, once. false: it is not there. Without the
/// module, or on another maker's card, there is nothing to say of that (the settings
/// do not offer it); on an NVIDIA card with the module it is the driver's answer,
/// and the user is told. Called with the Direct3D lock held.
bool Renderer::OpenReflex()
{
	if(reflex_.Opened())
		return true;
	if(reflexMissing_)
		return false;
	const bool expected = device_->Info().Nvidia() && RtxVideo::ModuleInstalled();
	if(!expected || ReflexOptions().refuse || !reflex_.Open(device_->Device()))
	{
		reflexMissing_ = true;
		if(expected)
			reflexMissingNotice_ = true;
	}
	return !reflexMissing_;
}

/// What the settings (or a test) ask of NVIDIA Reflex right now, as PSR_NV_REFLEX_*.
uint32_t Renderer::ReflexWanted(const RenderConfig &config)
{
	const ReflexTest &test = ReflexOptions();
	constexpr uint32_t kBoth = PSR_NV_REFLEX_LOW_LATENCY | PSR_NV_REFLEX_BOOST;
	uint32_t flags = config.reflex ? kBoth : 0u;
	if(!test.mode.empty())
		flags = test.mode == "on" ? kBoth : test.mode == "lowlatency" ? PSR_NV_REFLEX_LOW_LATENCY : test.mode == "boost" ? PSR_NV_REFLEX_BOOST : 0u;
	if(flags != 0 && test.untilSec > 0.0)
	{
		if(reflexSinceUs_ == 0)
			reflexSinceUs_ = NowUs();
		else if(static_cast<double>(NowUs() - reflexSinceUs_) > test.untilSec * 1.0e6)
			flags = 0;
	}
	// (the driver was found holding the stream's pictures back: see ReflexWatch. And with
	// frame generation there is nothing for it to hold back: the pictures are handed over
	// ahead on purpose, each for its refresh.)
	if(reflexHeld_ || fgLive_)
		flags &= ~static_cast<uint32_t>(PSR_NV_REFLEX_LOW_LATENCY);
	return flags;
}

/// NVIDIA Reflex follows the setting: the driver is asked for it when the stream's
/// first picture is drawn, and again whenever what is wanted changes (the setting, a
/// window shown again, the driver found holding pictures back). Called with the
/// Direct3D lock held, on the render thread.
void Renderer::UpdateReflex(const RenderConfig &config)
{
	const uint32_t flags = ReflexWanted(config);
	// (a window shown again takes up what it had, without a word)
	const bool resumed = reflexPausedFlags_ != 0 && flags == reflexPausedFlags_;
	reflexPausedFlags_ = 0;
	if(flags == reflexFlags_)
		return;
	if(flags != 0 && !OpenReflex())
		return;
	if(!reflex_.Opened())
		return; // (nothing was ever switched on)
	constexpr uint32_t kBoth = PSR_NV_REFLEX_LOW_LATENCY | PSR_NV_REFLEX_BOOST;
	const bool lowLatency = (flags & PSR_NV_REFLEX_LOW_LATENCY) != 0;
	// (the least time between two pictures is only ever asked for by a test)
	if(!reflex_.SetMode(flags, lowLatency ? ReflexOptions().limitUs : 0u))
	{
		reflexFlags_ = 0;
		reflexMarkers_ = false;
		reflexBegun_ = false;
		reflexSleepDue_ = false;
		if(flags != 0)
		{
			// (refused: not asked again on every picture, and the user is told)
			reflexMissing_ = true;
			reflexMissingNotice_ = true;
			reflex_.Close();
		}
		return;
	}
	if(!resumed || flags == 0)
	{
		LogInfo("render", "NVIDIA Reflex: {}", flags == 0 ? "off"
				: flags == kBoth ? "on (the driver's low latency mode, the graphics card kept at its highest clock)"
				: lowLatency ? "the driver's low latency mode alone" : "the graphics card kept at its highest clock, the driver's low latency mode left out");
	}
	if(lowLatency && (reflexFlags_ & PSR_NV_REFLEX_LOW_LATENCY) == 0)
	{
		// (what was watched before the mode was off says nothing of now)
		reflexWatch_.Reset();
		// (what the driver makes of the request is read a moment later: see DrawFrame)
		if(!resumed)
			reflexCheckUs_ = NowUs() + 2000000;
	}
	reflexFlags_ = flags;
	reflexMarkers_ = lowLatency && ReflexOptions().markers;
	reflexBegun_ = false;
	reflexSleepDue_ = false;
	reflexReportUs_ = NowUs();
}

/// The stream is over: the driver's low latency mode is dropped and, above all, the
/// graphics card manages its clock by itself again (kept at its highest it draws
/// some twenty watts more, for nothing on the home screen).
void Renderer::StopReflex()
{
	reflexPausedFlags_ = 0;
	reflexCheckUs_ = 0;
	if(reflexFlags_ == 0)
		return;
	std::lock_guard d3d(device_->Lock());
	ReportReflex();
	reflex_.SetMode(0);
	reflexFlags_ = 0;
	reflexMarkers_ = false;
	reflexBegun_ = false;
	reflexSleepDue_ = false;
}

/// The window is hidden and nothing is drawn: the same, until a picture is drawn
/// again (UpdateReflex then takes up what the settings say).
void Renderer::PauseReflex()
{
	if(reflexFlags_ == 0)
		return;
	{
		std::lock_guard d3d(device_->Lock());
		reflex_.SetMode(0);
	}
	reflexPausedFlags_ = reflexFlags_;
	reflexFlags_ = 0;
	reflexMarkers_ = false;
	reflexBegun_ = false;
	reflexSleepDue_ = false;
	reflexCheckUs_ = 0;
	std::lock_guard lock(stateMutex_);
	stats_.reflex = false;
}

/// Between two pictures: where the driver holds the program back when the graphics
/// card still has the last picture's work to do. With a stream that is next to
/// never (the card works a few milliseconds per picture), and what the driver takes
/// of the stream's time, there or in the presentations, is watched: see ReflexWatch.
/// Called without the Direct3D lock.
void Renderer::ReflexSleep()
{
	if(!reflexSleepDue_)
		return;
	reflexSleepDue_ = false;
	if((reflexFlags_ & PSR_NV_REFLEX_LOW_LATENCY) == 0)
		return;
	// (what this picture's presentations already kept it back)
	int64_t keptUs = reflexPresentKeptUs_;
	reflexPresentKeptUs_ = 0;
	if(ReflexOptions().sleep)
	{
		const int64_t before = NowUs();
		const uint64_t droppedBefore = dropped_;
		reflex_.Sleep();
		const int64_t after = NowUs();
		const int64_t dueUs = NextDueUs(); // (of the picture that waits)
		double intervalUs;
		{
			std::lock_guard lock(queueMutex_);
			intervalUs = arrivals_.IntervalUs();
		}
		keptUs += ReflexWatch::KeptBack(before, after, dueUs, dropped_ - droppedBefore, intervalUs);
		reflexSleeps_++;
		reflexSleepSumUs_ += after - before;
		reflexSleepMaxUs_ = std::max(reflexSleepMaxUs_, after - before);
	}
	reflexKeptSumUs_ += keptUs;
	if(reflexWatch_.Add(keptUs, reflexCardBusy_))
	{
		reflexHeld_ = true;
		LogWarn("render",
				"NVIDIA Reflex: the driver was holding the stream's pictures back ({:.1f} ms over the last {} of them) although the graphics card has the time to "
				"make them: a limit of pictures per second kept by the driver (a variable refresh rate with V-Sync, a maximum set in the NVIDIA app)? Its low "
				"latency mode is left out for this stream{}",
				static_cast<double>(reflexWatch_.KeptUs()) / 1000.0, reflexWatch_.Pictures(),
				(reflexFlags_ & PSR_NV_REFLEX_BOOST) != 0 ? "; the card stays at its highest clock" : "");
	}
}

/// For the log: what the driver says of Reflex and of the last pictures it followed,
/// and what its waits took since the stream began. Called with the Direct3D lock held.
void Renderer::ReportReflex()
{
	reflexReportUs_ = NowUs();
	if(reflexFlags_ == 0)
		return;
	if((reflexFlags_ & PSR_NV_REFLEX_LOW_LATENCY) == 0)
	{
		LogInfo("render", "NVIDIA Reflex during this stream: the graphics card kept at its highest clock, the driver's low latency mode left out");
		return;
	}
	PsrNvReflexStatus status{};
	const bool haveStatus = reflex_.ReadStatus(status);
	static PsrNvReflexReport reports[64];
	const int count = reflexMarkers_ ? reflex_.ReadReports(reports, 64) : 0;
	// The card's own work on a picture, and how long after the picture's beginning
	// it had done with it (the presentation, which waits for the display, included;
	// with frame generation, the generated pictures too).
	double activeUs = 0, toDoneUs = 0;
	int whole = 0;
	for(int i = 0; i < count; i++)
	{
		const PsrNvReflexReport &report = reports[i];
		if(report.simStartUs == 0 || report.gpuEndUs < report.simStartUs)
			continue;
		whole++;
		activeUs += report.gpuActiveUs;
		toDoneUs += static_cast<double>(report.gpuEndUs - report.simStartUs);
	}
	const double pictures = whole > 0 ? whole * 1000.0 : 1.0;
	LogInfo("render",
			"NVIDIA Reflex during this stream: low latency mode {} for the driver, its wait {}; {} pictures, the wait took {:.3f} ms on average and {:.2f} ms at most, "
			"and the driver kept pictures that had come back for {:.1f} ms in all; by the driver's own account the card works {:.2f} ms on a picture and has done "
			"with it {:.2f} ms after it was begun (over its last {} pictures)",
			haveStatus ? (status.lowLatency ? "on" : "OFF") : "unknown", haveStatus ? (status.usesSleep ? "in use" : "not in use") : "unknown", reflexSleeps_,
			reflexSleeps_ > 0 ? static_cast<double>(reflexSleepSumUs_) / 1000.0 / reflexSleeps_ : 0.0, static_cast<double>(reflexSleepMaxUs_) / 1000.0,
			static_cast<double>(reflexKeptSumUs_) / 1000.0, activeUs / pictures, toDoneUs / pictures, whole);
	if(ReflexOptions().log >= 2 && count > 0)
	{
		const PsrNvReflexReport &r = reports[count - 1];
		LogInfo("render",
				"Reflex, picture {}: begun {} drawing {}..{} presentation {}..{} driver {}..{} system queue {}..{} card {}..{}, working {} us, {} us after the one before "
				"(the driver's last wait: {} us)",
				r.frame, r.simStartUs, r.renderSubmitStartUs, r.renderSubmitEndUs, r.presentStartUs, r.presentEndUs, r.driverStartUs, r.driverEndUs, r.osQueueStartUs,
				r.osQueueEndUs, r.gpuStartUs, r.gpuEndUs, r.gpuActiveUs, r.gpuFrameUs, haveStatus ? status.sleepIntervalUs : 0u);
	}
}

/// Pictures in a row the fence says nothing of before it is no longer asked.
constexpr int kDoneTimeouts = 3;

/// What tells when the graphics card has finished a picture: a fence it signals
/// (Direct3D 11.4, Windows 10 version 1703). false: not on this system; pictures
/// are then shown as soon as they are ready, as they always were.
bool Renderer::EnsureDoneFence()
{
	if(doneFailed_)
	{
		// (one that stopped answering, for a card held up for a moment by something else, is
		// asked again after a while: one more silence, and it is left alone for longer)
		if(doneRetryUs_ == 0 || NowUs() < doneRetryUs_)
			return false;
		doneFailed_ = false;
		doneTimeouts_ = kDoneTimeouts - 1;
	}
	if(doneFence_ && context4_ && doneEvent_)
		return true;
	wil::com_ptr<ID3D11Device5> device5;
	if(!doneEvent_)
		doneEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if(!doneEvent_ || FAILED(device_->Device()->QueryInterface(IID_PPV_ARGS(&device5)))
			|| FAILED(device_->Context()->QueryInterface(IID_PPV_ARGS(&context4_)))
			|| FAILED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&doneFence_))))
	{
		doneFence_.reset();
		context4_.reset();
		doneFailed_ = true;
		doneRetryUs_ = 0;
		LogInfo("render", "This system cannot tell when the graphics card has finished a picture: pictures are shown as soon as they are ready");
		return false;
	}
	doneValue_ = 0;
	doneTimeouts_ = 0;
	return true;
}

/// The display's refreshes, by the swap chain's statistics: a steady grid drawn
/// through the times they give (see RefreshClock: those times are not all good,
/// and the count that comes with them is not used at all). The same statistics
/// tell at which refresh the last presentation was shown: handed to the pacer on
/// the way.
DisplayPacer::Clock Renderer::ReadDisplayClock(int64_t nowUs, int displayHz)
{
	DisplayPacer::Clock clock;
	const double nominalUs = displayHz > 0 ? 1.0e6 / displayHz : 0.0;
	// (another display, another mode: what was measured is of what was before)
	if(nominalUs != refreshClock_.NominalUs())
		refreshClock_.Reset(nominalUs);
	DXGI_FRAME_STATISTICS statistics{};
	if(FAILED(swapChain_->GetFrameStatistics(&statistics)) || statistics.SyncQPCTime.QuadPart == 0)
	{
		// (the window went to another display, the swap chain's buffers were made
		// anew: the statistics start again, and so does what is drawn from them)
		refreshClock_.Reset(nominalUs);
		clockMissing_++;
		return clock;
	}
	const double syncUs = CounterToExactUs(statistics.SyncQPCTime.QuadPart);
	// (development aid: the readings as they are, for the trace)
	traceSyncCount_ = statistics.SyncRefreshCount;
	tracePresentCount_ = statistics.PresentCount;
	tracePresentRefresh_ = statistics.PresentRefreshCount;
	traceSyncUs_ = syncUs;
	refreshClock_.Read(syncUs);
	const double periodUs = refreshClock_.PeriodUs();
	// (a reading that is old says nothing of the refreshes to come: a window that was hidden)
	if(!refreshClock_.Valid() || periodUs < 1000.0 || periodUs > 50000.0 || static_cast<double>(nowUs) - syncUs > 500000.0 || syncUs - static_cast<double>(nowUs) > 100000.0)
	{
		clockMissing_++;
		return clock;
	}
	clockMissing_ = 0;
	clock.refreshUs = refreshClock_.RefreshUs();
	clock.periodUs = periodUs;
	clock.valid = true;
	// The time given is that of the refresh at which the presentation they tell of
	// was shown (the two counts are then the same). When it is of a later refresh,
	// the counts would have to tell how many later, and they are not to be relied
	// on: that presentation is left untold. And a time that is not on the grid is
	// either a late reading or a picture that Windows put on screen outside the
	// display's refreshes (it does, a few pictures in a row, now and then): told
	// as it is, for the count of how long pictures stayed, and as saying nothing of
	// the pacer's limits.
	if(statistics.PresentRefreshCount == statistics.SyncRefreshCount)
	{
		// (after the grid: a late reading of that refresh, measured to come with
		// presentations that landed where the others did. Before it: a picture put on
		// screen where no refresh is, told as it is.)
		const double off = refreshClock_.OffGrid(syncUs);
		if(Queued &entry = queuedPictures_[statistics.PresentCount % std::size(queuedPictures_)]; entry.number == statistics.PresentCount)
		{
			CountDisplayDelay(entry.cameUs, syncUs);
			entry.cameUs = 0;
		}
		pacer_.Shown(statistics.PresentCount, off >= -kOnGridUs ? refreshClock_.Snap(syncUs) : syncUs, periodUs, std::fabs(off) <= kOnGridUs);
	}
	return clock;
}

void Renderer::CountDisplayDelay(int64_t cameUs, double shownUs)
{
	const double ms = (shownUs - static_cast<double>(cameUs)) / 1000.0;
	if(cameUs == 0 || ms < 0.0 || ms > 250.0)
		return;
	displayDelayMs_ = displayDelayMs_ <= 0.0 ? ms : displayDelayMs_ * 0.95 + ms * 0.05;
}

/// For the log: how evenly the pictures were shown since the last time it was told.
void Renderer::ReportDisplayRhythm()
{
	const DisplayPacer::Figures now = pacer_.GetFigures();
	const DisplayPacer::Figures &before = rhythmReported_;
	rhythmReportUs_ = NowUs();
	if(now.pictures <= before.pictures)
	{
		rhythmReported_ = now;
		return;
	}
	// How long the pictures stayed on screen: the usual count of refreshes, and the others.
	uint64_t stayed[13];
	uint64_t all = 0;
	int usual = 0;
	for(int k = 0; k < 13; k++)
	{
		stayed[k] = now.stayed[k] - before.stayed[k];
		all += stayed[k];
		if(stayed[k] > stayed[usual])
			usual = k;
	}
	std::string others;
	for(int k = 0; k < 13; k++)
	{
		if(k != usual && stayed[k] > 0)
			others += std::format("{}{} for {}{}", others.empty() ? "" : ", ", stayed[k], k, k == 12 ? " or more" : "");
	}
	LogInfo("render",
			"Display rhythm: {} pictures, {} kept back for their refresh, {} late, {} not waited for; of those the display told of, {} of {} stayed {} refreshes "
			"on screen{}; {} of {} checked were shown at another refresh than meant; {} given up, they were piling up; room {:.2f} ms, limits {:.2f} and {:.2f} ms, "
			"rhythm taken anew {} times",
			now.pictures - before.pictures, now.held - before.held, now.late - before.late, now.cut - before.cut, stayed[usual], all, usual,
			others.empty() ? std::string() : " (" + others + ")", (now.missed - before.missed) + (now.early - before.early), now.checked - before.checked,
			backlog_.Count() - givenUpReported_, now.roomUs / 1000.0, now.guardUs / 1000.0, now.afterUs / 1000.0, now.anew - before.anew);
	rhythmReported_ = now;
	givenUpReported_ = backlog_.Count();
}

/// What the pacer followed is over. mode: what it follows from now on. anew: a
/// stream begins, and nothing is kept; otherwise the pictures are only shown
/// another way (frame generation switched on or off, a pause, a new try after
/// giving the display up), and what was learnt of the display holds.
void Renderer::RestartPacer(int mode, bool anew)
{
	if(anew)
	{
		pacer_.Reset();
		backlog_.Reset();
		givenUpReported_ = backlog_.Count();
		newestOnly_ = false;
		// (its figures start from nothing too: none of the old ones to take away)
		rhythmReported_ = DisplayPacer::Figures{};
	}
	else
		pacer_.Restart();
	paceMode_ = mode;
}

/// The pacer found that the display does not show pictures by the clock it gives:
/// they are shown as soon as they are ready, as without it. For a while only (two
/// minutes, then twice as long each time, half an hour at most): what looked like
/// it may have been a desktop in disorder for a few seconds, and a stream lasts
/// for hours.
void Renderer::PacerGaveUp()
{
	const int64_t minutes = std::min<int64_t>(int64_t{ 2 } << std::min(paceGaveUps_, 4), 30);
	paceGaveUps_++;
	paceRetryUs_ = NowUs() + minutes * 60000000;
	LogInfo("render",
			"The display shows pictures now at one refresh, now at another, whenever they are handed over (a variable refresh rate, or a desktop too busy to keep "
			"its own time): they are shown as soon as they are ready for the next {} minutes",
			minutes);
}

/// Waits until the graphics card has done the work last marked with the fence.
/// false: it did not say so in time.
bool Renderer::WaitDone()
{
	const int64_t until = NowUs() + 50000;
	for(;;)
	{
		// (asked of the fence itself: a signal left over from the picture before must not end this wait)
		if(doneFence_->GetCompletedValue() >= doneValue_)
		{
			doneTimeouts_ = 0;
			doneRestUs_ = 0;
			return true;
		}
		const int64_t left = until - NowUs();
		if(left <= 0)
			break;
		WaitForSingleObject(doneEvent_, static_cast<DWORD>(left / 1000 + 1));
	}
	// A fence that never answers would cost every picture this wait: after a few in
	// a row it is no longer asked, and pictures are shown as soon as they are ready.
	// One that answers late is something else (the card kept busy for a moment by
	// another program, a model being loaded): as long as it moves on, it is asked.
	const uint64_t reached = doneFence_->GetCompletedValue();
	if(reached != doneReached_)
		doneTimeouts_ = 0;
	doneReached_ = reached;
	if(++doneTimeouts_ >= kDoneTimeouts)
	{
		doneFailed_ = true;
		doneRestUs_ = doneRestUs_ == 0 ? 5000000 : std::min<int64_t>(doneRestUs_ * 2, 600000000);
		doneRetryUs_ = NowUs() + doneRestUs_;
		LogWarn("render", "The graphics card does not say when it has finished a picture: pictures are shown as soon as they are ready for the next {} seconds",
				doneRestUs_ / 1000000);
	}
	return false;
}

void Renderer::WaitForRoom(const RenderConfig &config)
{
	// In step with the display, one presentation waits at a time: the next is made
	// once the display has taken it. (What is presented meanwhile would wait behind
	// it all the same, and count as shown before it is.)
	if(config.vsync && frameLatencyWaitable_ && presentedSinceWait_ && !deviceLost_ && !occluded_)
	{
		TakeRoom(LongestForRoomMs(config.displayHz));
		presentedSinceWait_ = false;
	}
}

/// Whether the display has taken every picture it was handed, as far as Windows tells.
bool Renderer::NothingWaits() const
{
	UINT last = 0;
	DXGI_FRAME_STATISTICS told{};
	return SUCCEEDED(swapChain_->GetLastPresentCount(&last)) && SUCCEEDED(swapChain_->GetFrameStatistics(&told)) && told.PresentCount == last;
}

/// The display's room for one more picture, its signal taken. The object Windows gives for it
/// counts: one signal for each picture that may wait, taken before handing one over, and one
/// back when a presentation is over, whether one was taken for it or not (measured, with the
/// window minimised, hidden, covered or resized meanwhile too: none is ever missing). Those
/// that stand for nothing (the window's idle colour drawn again, pictures shown without V-Sync,
/// a longer queue made shorter) are taken out as they come; left there, they would let more
/// pictures wait for the display than are meant to.
bool Renderer::TakeRoom(DWORD waitMs)
{
	if(roomTaken_ || !frameLatencyWaitable_)
		return true;
	while(WaitForSingleObject(frameLatencyWaitable_, waitMs) == WAIT_OBJECT_0)
	{
		if(extraSignals_ == 0)
		{
			roomTaken_ = true;
			return true;
		}
		extraSignals_--;
	}
	if(waitMs == 0 || !NothingWaits())
		return false;
	// Nothing waits for the display any more: the room is there, whatever the object says. (One
	// signal that was lost would otherwise have every picture from then on wait for nothing.
	// None was ever seen to be; it may come a moment after the picture is on screen.)
	WaitForSingleObject(frameLatencyWaitable_, 4);
	extraSignals_ = 0;
	roomTaken_ = true;
	return true;
}

/// How many of the pictures handed over the display has not taken yet. (With a queue of one,
/// which is what there is without frame generation: each of them owes a signal, and one of those
/// is the room itself.)
int Renderer::InFront(DWORD waitMs)
{
	return TakeRoom(waitMs) ? 0 : extraSignals_ + 1;
}

int64_t Renderer::NextDueUs()
{
	std::lock_guard lock(queueMutex_);
	return queue_.empty() ? 0 : queue_.front().dueUs;
}

/// Sleeps until about that instant: the timer alone, which is a few tenths of a
/// millisecond late at most (and takes no processor time, unlike WaitUntil).
void Renderer::WaitAbout(int64_t whenUs)
{
	for(int turn = 0; turn < 4; turn++)
	{
		const int64_t left = whenUs - NowUs();
		if(left <= 50)
			return;
		LARGE_INTEGER due;
		due.QuadPart = -left * 10; // relative, in units of 100 ns
		if(!paceTimer_ || !SetWaitableTimer(paceTimer_, &due, 0, nullptr, nullptr, FALSE))
		{
			WaitUntil(whenUs);
			return;
		}
		WaitForSingleObject(paceTimer_, 100);
	}
}

void Renderer::WaitUntil(int64_t whenUs)
{
	for(;;)
	{
		const int64_t left = whenUs - NowUs();
		if(left <= 0)
			return;
		if(left > 1200 && paceTimer_)
		{
			// The timer for most of it (it is accurate to about half a millisecond)...
			LARGE_INTEGER due;
			due.QuadPart = -(left - 600) * 10; // relative, in units of 100 ns
			if(SetWaitableTimer(paceTimer_, &due, 0, nullptr, nullptr, FALSE))
			{
				WaitForSingleObject(paceTimer_, 100);
				continue;
			}
		}
		if(left > 3000)
			Sleep(1);
		else
			YieldProcessor(); // ...and the rest by looking at the clock
	}
}

bool Renderer::EnsureTarget(Target &target, int width, int height, bool unorderedAccess, DXGI_FORMAT format)
{
	if(target.texture && target.width == width && target.height == height && target.unorderedAccess == unorderedAccess
			&& target.format == format)
		return true;
	target = {};
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	if(unorderedAccess)
		desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
	ID3D11Device *device = device_->Device();
	if(FAILED(device->CreateTexture2D(&desc, nullptr, &target.texture))
			|| FAILED(device->CreateRenderTargetView(target.texture.get(), nullptr, &target.view))
			|| FAILED(device->CreateShaderResourceView(target.texture.get(), nullptr, &target.resource)))
	{
		LogError("render", "Cannot create a {}x{} render target", width, height);
		target = {};
		return false;
	}
	target.width = width;
	target.height = height;
	target.unorderedAccess = unorderedAccess;
	target.format = format;
	return true;
}

bool Renderer::EnsureSource(int width, int height, bool tenBit, bool software)
{
	if(sourceTexture_ && sourceWidth_ == width && sourceHeight_ == height && sourceTenBit_ == tenBit && sourceSoftware_ == software)
		return true;
	sourceTexture_.reset();
	sourceLuma_.reset();
	sourceChroma_.reset();

	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = tenBit ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
	desc.SampleDesc.Count = 1;
	desc.Usage = software ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags = software ? D3D11_CPU_ACCESS_WRITE : 0;
	ID3D11Device *device = device_->Device();
	if(FAILED(device->CreateTexture2D(&desc, nullptr, &sourceTexture_)))
	{
		LogError("render", "Cannot create the {}x{} source texture", width, height);
		return false;
	}
	D3D11_SHADER_RESOURCE_VIEW_DESC view{};
	view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	view.Texture2D.MipLevels = 1;
	view.Format = tenBit ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
	if(FAILED(device->CreateShaderResourceView(sourceTexture_.get(), &view, &sourceLuma_)))
		return false;
	view.Format = tenBit ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
	if(FAILED(device->CreateShaderResourceView(sourceTexture_.get(), &view, &sourceChroma_)))
		return false;
	sourceWidth_ = width;
	sourceHeight_ = height;
	sourceTenBit_ = tenBit;
	sourceSoftware_ = software;
	return true;
}

bool Renderer::UploadSoftwareFrame(AVFrame *frame, bool tenBit)
{
	const int width = sourceWidth_;
	const int height = sourceHeight_;
	const AVPixelFormat format = static_cast<AVPixelFormat>(frame->format);
	const bool planar8 = format == AV_PIX_FMT_YUV420P || format == AV_PIX_FMT_YUVJ420P;
	const bool planar10 = format == AV_PIX_FMT_YUV420P10LE;
	const bool semi8 = format == AV_PIX_FMT_NV12;
	const bool semi10 = format == AV_PIX_FMT_P010LE;
	if(!planar8 && !planar10 && !semi8 && !semi10)
	{
		static bool reported = false;
		if(!reported)
		{
			reported = true;
			LogError("render", "Unsupported software pixel format: {}", av_get_pix_fmt_name(format) ? av_get_pix_fmt_name(format) : "?");
		}
		return false;
	}

	D3D11_MAPPED_SUBRESOURCE mapped{};
	ID3D11DeviceContext *context = device_->Context();
	if(FAILED(context->Map(sourceTexture_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		return false;

	const size_t bytesPerSample = tenBit ? 2 : 1;
	uint8_t *lumaOut = static_cast<uint8_t *>(mapped.pData);
	uint8_t *chromaOut = lumaOut + static_cast<size_t>(mapped.RowPitch) * height;

	// Luma
	for(int y = 0; y < height; y++)
	{
		const uint8_t *in = frame->data[0] + static_cast<ptrdiff_t>(y) * frame->linesize[0];
		uint8_t *out = lumaOut + static_cast<size_t>(y) * mapped.RowPitch;
		if(planar10)
		{
			// 10 significant bits in the low part of each word; P010 wants them in the high part.
			const uint16_t *in16 = reinterpret_cast<const uint16_t *>(in);
			uint16_t *out16 = reinterpret_cast<uint16_t *>(out);
			for(int x = 0; x < width; x++)
				out16[x] = static_cast<uint16_t>(in16[x] << 6);
		}
		else
			std::memcpy(out, in, static_cast<size_t>(width) * bytesPerSample);
	}
	// Chroma, interleaved
	const int chromaWidth = width / 2;
	const int chromaHeight = height / 2;
	for(int y = 0; y < chromaHeight; y++)
	{
		uint8_t *out = chromaOut + static_cast<size_t>(y) * mapped.RowPitch;
		if(semi8 || semi10)
		{
			const uint8_t *in = frame->data[1] + static_cast<ptrdiff_t>(y) * frame->linesize[1];
			std::memcpy(out, in, static_cast<size_t>(chromaWidth) * 2 * bytesPerSample);
		}
		else if(planar8)
		{
			const uint8_t *u = frame->data[1] + static_cast<ptrdiff_t>(y) * frame->linesize[1];
			const uint8_t *v = frame->data[2] + static_cast<ptrdiff_t>(y) * frame->linesize[2];
			for(int x = 0; x < chromaWidth; x++)
			{
				out[x * 2] = u[x];
				out[x * 2 + 1] = v[x];
			}
		}
		else
		{
			const uint16_t *u = reinterpret_cast<const uint16_t *>(frame->data[1] + static_cast<ptrdiff_t>(y) * frame->linesize[1]);
			const uint16_t *v = reinterpret_cast<const uint16_t *>(frame->data[2] + static_cast<ptrdiff_t>(y) * frame->linesize[2]);
			uint16_t *out16 = reinterpret_cast<uint16_t *>(out);
			for(int x = 0; x < chromaWidth; x++)
			{
				out16[x * 2] = static_cast<uint16_t>(u[x] << 6);
				out16[x * 2 + 1] = static_cast<uint16_t>(v[x] << 6);
			}
		}
	}
	context->Unmap(sourceTexture_.get(), 0);
	return true;
}

bool Renderer::LoadSource(AVFrame *frame, int width, int height, bool tenBit)
{
	if(sourceOf_ == frame && sourceTexture_)
		return true;
	sourceOf_ = nullptr;
	const bool hardware = frame->format == AV_PIX_FMT_D3D11;
	if(!EnsureSource(width, height, tenBit, !hardware))
		return false;
	if(hardware)
	{
		auto *texture = reinterpret_cast<ID3D11Texture2D *>(frame->data[0]);
		const UINT slice = static_cast<UINT>(reinterpret_cast<intptr_t>(frame->data[1]));
		D3D11_BOX box{ 0, 0, 0, static_cast<UINT>(width), static_cast<UINT>(height), 1 };
		device_->Context()->CopySubresourceRegion(sourceTexture_.get(), 0, 0, 0, 0, texture, slice, &box);
	}
	else if(!UploadSoftwareFrame(frame, tenBit))
		return false;
	sourceOf_ = frame;
	return true;
}

void Renderer::ForgetSource(const AVFrame *frame)
{
	// (the next picture may well be given the same address)
	if(sourceOf_ == frame)
		sourceOf_ = nullptr;
}

// ------------------------------------------------------------------- the probe

void Renderer::SetPictureProbe(PictureProbe probe)
{
	const bool on = static_cast<bool>(probe);
	{
		std::lock_guard lock(stateMutex_);
		probe_ = std::move(probe);
	}
	// A copy still on its way from the time of a watcher before must not reach
	// this one: it shows the picture of then, which would be taken as the picture
	// to compare the next ones with.
	if(on)
		probeFresh_ = true;
	probing_ = on;
}

void Renderer::RunProbe(AVFrame *frame, int width, int height, bool tenBit)
{
	ID3D11DeviceContext *context = device_->Context();
	if(probeFresh_.exchange(false))
	{
		for(ProbeRead &read : probeReads_)
			read.pending = false;
		lastProbeUs_ = 0;
	}
	// ---- the copies the graphics card has finished
	for(ProbeRead &read : probeReads_)
	{
		if(!read.pending)
			continue;
		D3D11_MAPPED_SUBRESOURCE mapped{};
		// Never wait for the graphics card: what is not ready is read at the next picture.
		const HRESULT hr = context->Map(read.staging.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
		if(hr == DXGI_ERROR_WAS_STILL_DRAWING)
			continue;
		read.pending = false;
		if(FAILED(hr))
			continue;
		PictureProbe probe;
		{
			std::lock_guard lock(stateMutex_);
			probe = probe_;
		}
		if(probe)
			probe(static_cast<const uint8_t *>(mapped.pData), kProbeWidth, kProbeHeight, static_cast<int>(mapped.RowPitch));
		context->Unmap(read.staging.get(), 0);
	}

	// ---- a new one, four times a second
	const int64_t now = NowUs();
	ProbeRead &read = probeReads_[probeNext_];
	if(now - lastProbeUs_ < 250000 || read.pending)
		return;
	constexpr int kMidWidth = 480, kMidHeight = 270;
	if(!LoadSource(frame, width, height, tenBit) || !EnsureTarget(probeMid_, kMidWidth, kMidHeight)
			|| !EnsureTarget(probeSmall_, kProbeWidth, kProbeHeight))
		return;
	if(!read.staging)
	{
		D3D11_TEXTURE2D_DESC desc{};
		probeSmall_.texture->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if(FAILED(device_->Device()->CreateTexture2D(&desc, nullptr, &read.staging)))
			return;
	}
	lastProbeUs_ = now;

	// The planes straight to a small RGB picture (an SDR one, whatever the stream:
	// what is compared must not depend on the display), then smaller again.
	ShaderParams convert{};
	std::memcpy(convert.yuvOffset, yuvOffset_, sizeof(convert.yuvOffset));
	std::memcpy(convert.yuvRow0, yuvRows_[0], sizeof(convert.yuvRow0));
	std::memcpy(convert.yuvRow1, yuvRows_[1], sizeof(convert.yuvRow1));
	std::memcpy(convert.yuvRow2, yuvRows_[2], sizeof(convert.yuvRow2));
	convert.srcSize[0] = static_cast<float>(width);
	convert.srcSize[1] = static_cast<float>(height);
	convert.srcSize[2] = 1.0f / width;
	convert.srcSize[3] = 1.0f / height;
	convert.dstSize[0] = static_cast<float>(kMidWidth);
	convert.dstSize[1] = static_cast<float>(kMidHeight);
	convert.dstSize[2] = 1.0f / kMidWidth;
	convert.dstSize[3] = 1.0f / kMidHeight;
	convert.misc[2] = frame->chroma_location == AVCHROMA_LOC_CENTER ? 0.0f : 0.5f / width;
	convert.misc[3] = sourceHdr_ ? 1.0f : 0.0f;
	convert.dir[3] = static_cast<float>(width / 2);
	convert.extra[0] = static_cast<float>(height / 2);
	convert.extra[1] = kPs5SdrWhiteNits;
	convert.extra[2] = toneKnee_;
	convert.extra[3] = tonePeak_;
	RunPass(psConvert_.get(), sourceLuma_.get(), sourceChroma_.get(), probeMid_.view.get(), kMidWidth, kMidHeight, convert);
	ShaderParams reduce{};
	reduce.srcSize[0] = static_cast<float>(kMidWidth);
	reduce.srcSize[1] = static_cast<float>(kMidHeight);
	reduce.srcSize[2] = 1.0f / kMidWidth;
	reduce.srcSize[3] = 1.0f / kMidHeight;
	reduce.dstSize[0] = static_cast<float>(kProbeWidth);
	reduce.dstSize[1] = static_cast<float>(kProbeHeight);
	reduce.dstSize[2] = 1.0f / kProbeWidth;
	reduce.dstSize[3] = 1.0f / kProbeHeight;
	RunPass(psBilinear_.get(), probeMid_.resource.get(), nullptr, probeSmall_.view.get(), kProbeWidth, kProbeHeight, reduce);
	context->CopyResource(read.staging.get(), probeSmall_.texture.get());
	read.pending = true;
	probeNext_ ^= 1;
}

void Renderer::ResetPeak()
{
	for(PeakRead &read : peakReads_)
		read.pending = false;
	peakNext_ = 0;
	peakInUse_ = false;
	peakFollowed_ = peakMeasured_ = 1.0;
	peakFollowedUs_ = 0;
	toneKnee_ = tonePeak_ = 1.0f;
	toneLoggedUs_ = 0;
	toneLoggedKnee_ = 1.0f;
}

bool Renderer::PeakSettling() const
{
	return peakInUse_ && std::fabs(std::log2(peakFollowed_ / peakMeasured_)) > 0.02;
}

void Renderer::MeasurePeak(int width, int height)
{
	ID3D11DeviceContext *context = device_->Context();
	const int64_t now = NowUs();
	constexpr int kReads = static_cast<int>(std::size(peakReads_));

	// ---- what the graphics card has measured of the pictures before, oldest first,
	// each at the time of its own picture
	for(int n = 0; n < kReads; n++)
	{
		PeakRead &read = peakReads_[(peakNext_ + n) % kReads];
		if(!read.pending)
			continue;
		D3D11_MAPPED_SUBRESOURCE mapped{};
		// Never a wait for the graphics card: what is not ready is read at the next picture.
		const HRESULT hr = context->Map(read.staging.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
		if(hr == DXGI_ERROR_WAS_STILL_DRAWING)
			break;
		read.pending = false;
		if(FAILED(hr))
			continue;
		// A measurement of a picture long gone (the window was hidden, or the
		// stream paused) says nothing of what is shown now.
		if(now - read.issuedUs > 300000)
		{
			context->Unmap(read.staging.get(), 0);
			continue;
		}
		peakCells_.resize(static_cast<size_t>(kPeakGridWidth) * kPeakGridHeight);
		for(int y = 0; y < kPeakGridHeight; y++)
		{
			const float *row = reinterpret_cast<const float *>(static_cast<const uint8_t *>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch);
			std::copy(row, row + kPeakGridWidth, peakCells_.begin() + static_cast<ptrdiff_t>(y) * kPeakGridWidth);
		}
		context->Unmap(read.staging.get(), 0);
		// The level only 2 % of the cells exceed.
		const auto at = peakCells_.begin() + static_cast<ptrdiff_t>(peakCells_.size() * 98 / 100);
		std::nth_element(peakCells_.begin(), at, peakCells_.end());
		const double measured = std::isfinite(*at) ? std::clamp(static_cast<double>(*at), 1.0, 10000.0 / kPs5SdrWhiteNits) : 1.0;
		peakMeasured_ = measured;
		// Followed in steps of light (as the eye goes): quickly up, slowly down; after
		// a gap in the measurements (more than a second), taken as it is.
		const int64_t sinceUs = read.issuedUs - peakFollowedUs_;
		if(peakFollowedUs_ == 0 || sinceUs > 1000000)
			peakFollowed_ = measured;
		else if(sinceUs > 0)
		{
			const double seconds = static_cast<double>(sinceUs) / 1.0e6;
			const double tau = measured > peakFollowed_ ? kPeakRiseSec : kPeakFallSec;
			const double share = 1.0 - std::exp(-seconds / tau);
			peakFollowed_ = std::exp2(std::log2(peakFollowed_) + (std::log2(measured) - std::log2(peakFollowed_)) * share);
		}
		peakFollowedUs_ = std::max(peakFollowedUs_, read.issuedUs);
	}
	// Up to 4 % above white is what compression leaves around an SDR picture's
	// whites: nothing to make room for. Beyond, the shoulder starts lower the
	// brighter the picture (1000 nits: from 70 % of white, which then shows at 85 %).
	if(peakFollowed_ <= 1.04)
		toneKnee_ = tonePeak_ = 1.0f;
	else
	{
		toneKnee_ = static_cast<float>(std::clamp(1.0 - 0.15 * std::log2(peakFollowed_), 0.6, 1.0));
		tonePeak_ = static_cast<float>(peakFollowed_);
	}
	if(std::abs(toneKnee_ - toneLoggedKnee_) > 0.05f && now - toneLoggedUs_ > 5000000)
	{
		toneLoggedKnee_ = toneKnee_;
		toneLoggedUs_ = now;
		if(toneKnee_ >= 1.0f)
			LogInfo("render", "HDR10 shown as SDR: nothing above SDR white ({:.0f} nits), converted exactly", kPs5SdrWhiteNits);
		else
			LogInfo("render", "HDR10 shown as SDR: highlights up to {:.0f} nits, softened from {:.0f} nits on", tonePeak_ * kPs5SdrWhiteNits,
					toneKnee_ * kPs5SdrWhiteNits);
	}

	// ---- this picture's
	PeakRead &read = peakReads_[peakNext_];
	if(read.pending || !psPeak_ || !EnsureTarget(peakGrid_, kPeakGridWidth, kPeakGridHeight, false, DXGI_FORMAT_R32_FLOAT))
		return;
	if(!read.staging)
	{
		D3D11_TEXTURE2D_DESC desc{};
		peakGrid_.texture->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if(FAILED(device_->Device()->CreateTexture2D(&desc, nullptr, &read.staging)))
			return;
	}
	ShaderParams params{};
	std::memcpy(params.yuvOffset, yuvOffset_, sizeof(params.yuvOffset));
	std::memcpy(params.yuvRow0, yuvRows_[0], sizeof(params.yuvRow0));
	std::memcpy(params.yuvRow1, yuvRows_[1], sizeof(params.yuvRow1));
	std::memcpy(params.yuvRow2, yuvRows_[2], sizeof(params.yuvRow2));
	params.srcSize[0] = static_cast<float>(width);
	params.srcSize[1] = static_cast<float>(height);
	params.srcSize[2] = 1.0f / width;
	params.srcSize[3] = 1.0f / height;
	params.dstSize[0] = static_cast<float>(kPeakGridWidth);
	params.dstSize[1] = static_cast<float>(kPeakGridHeight);
	params.dstSize[2] = 1.0f / kPeakGridWidth;
	params.dstSize[3] = 1.0f / kPeakGridHeight;
	params.extra[1] = kPs5SdrWhiteNits;
	RunPass(psPeak_.get(), sourceLuma_.get(), sourceChroma_.get(), peakGrid_.view.get(), kPeakGridWidth, kPeakGridHeight, params);
	context->CopyResource(read.staging.get(), peakGrid_.texture.get());
	read.pending = true;
	read.issuedUs = now;
	peakInUse_ = true;
	peakNext_ = (peakNext_ + 1) % kReads;
}

void Renderer::ProbeHidden(AVFrame *frame)
{
	const bool hardware = frame->format == AV_PIX_FMT_D3D11;
	AVPixelFormat softwareFormat = static_cast<AVPixelFormat>(frame->format);
	if(hardware && frame->hw_frames_ctx)
		softwareFormat = reinterpret_cast<AVHWFramesContext *>(frame->hw_frames_ctx->data)->sw_format;
	const AVPixFmtDescriptor *descriptor = av_pix_fmt_desc_get(softwareFormat);
	const bool tenBit = descriptor && descriptor->comp[0].depth > 8;
	const int width = Even(frame->width);
	const int height = Even(frame->height);
	if(width < 16 || height < 16)
		return;
	std::lock_guard d3d(device_->Lock());
	UpdateColorMatrix(frame, tenBit);
	RunProbe(frame, width, height, tenBit);
	// (nothing else flushes the commands of a window that presents nothing)
	device_->Context()->Flush();
}

// ------------------------------------ frame generation and the game's own cadence

bool Renderer::IssueMeasure(AVFrame *frame, int width, int height, bool tenBit)
{
	// The luma averaged over 8 x 8 pixels (what moves stays, what the encoder
	// retouches from one picture to the next mostly cancels out), compared with
	// the picture before over a coarse grid, which is copied to where it can be
	// read back once the graphics card has done it.
	const int reducedWidth = width / 8, reducedHeight = height / 8;
	if(reducedWidth < kCadenceGridWidth || reducedHeight < kCadenceGridHeight || !psLumaReduce_ || !psLumaChange_)
		return false;
	ID3D11DeviceContext *context = device_->Context();
	if(!LoadSource(frame, width, height, tenBit))
		return false;
	if(!cadenceLuma_[0].texture || cadenceLuma_[0].width != reducedWidth || cadenceLuma_[0].height != reducedHeight)
		cadenceHavePrevious_ = false;
	if(!EnsureTarget(cadenceLuma_[0], reducedWidth, reducedHeight, false, DXGI_FORMAT_R16_UNORM)
			|| !EnsureTarget(cadenceLuma_[1], reducedWidth, reducedHeight, false, DXGI_FORMAT_R16_UNORM)
			|| !EnsureTarget(cadenceGrid_, kCadenceGridWidth, kCadenceGridHeight, false, DXGI_FORMAT_R32G32B32A32_FLOAT))
		return false;

	cadenceCurrent_ ^= 1;
	const Target &current = cadenceLuma_[cadenceCurrent_], &previous = cadenceLuma_[cadenceCurrent_ ^ 1];
	ShaderParams reduce{};
	reduce.srcSize[0] = static_cast<float>(width);
	reduce.srcSize[1] = static_cast<float>(height);
	reduce.srcSize[2] = 1.0f / width;
	reduce.srcSize[3] = 1.0f / height;
	reduce.dstSize[0] = static_cast<float>(reducedWidth);
	reduce.dstSize[1] = static_cast<float>(reducedHeight);
	reduce.dstSize[2] = 1.0f / reducedWidth;
	reduce.dstSize[3] = 1.0f / reducedHeight;
	RunPass(psLumaReduce_.get(), sourceLuma_.get(), nullptr, current.view.get(), reducedWidth, reducedHeight, reduce);
	if(!cadenceHavePrevious_)
	{
		cadenceHavePrevious_ = true;
		return false;
	}
	if(!cadenceStaging_)
	{
		D3D11_TEXTURE2D_DESC desc{};
		cadenceGrid_.texture->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if(FAILED(device_->Device()->CreateTexture2D(&desc, nullptr, &cadenceStaging_)))
			return false;
	}
	ShaderParams compare{};
	compare.srcSize[0] = static_cast<float>(reducedWidth);
	compare.srcSize[1] = static_cast<float>(reducedHeight);
	compare.srcSize[2] = 1.0f / reducedWidth;
	compare.srcSize[3] = 1.0f / reducedHeight;
	compare.dstSize[0] = static_cast<float>(kCadenceGridWidth);
	compare.dstSize[1] = static_cast<float>(kCadenceGridHeight);
	compare.dstSize[2] = 1.0f / kCadenceGridWidth;
	compare.dstSize[3] = 1.0f / kCadenceGridHeight;
	RunPass(psLumaChange_.get(), current.resource.get(), previous.resource.get(), cadenceGrid_.view.get(), kCadenceGridWidth, kCadenceGridHeight,
			compare);
	context->CopyResource(cadenceStaging_.get(), cadenceGrid_.texture.get());
	return true;
}

bool Renderer::ReadMeasure(double &change)
{
	ID3D11DeviceContext *context = device_->Context();
	D3D11_MAPPED_SUBRESOURCE mapped{};
	// (the card has said it was done with it: this waits for nothing)
	if(!cadenceStaging_ || FAILED(context->Map(cadenceStaging_.get(), 0, D3D11_MAP_READ, 0, &mapped)))
		return false;
	double sum = 0, count = 0;
	for(int y = 0; y < kCadenceGridHeight; y++)
	{
		const float *row = reinterpret_cast<const float *>(static_cast<const uint8_t *>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch);
		for(int x = 0; x < kCadenceGridWidth; x++)
		{
			sum += static_cast<double>(row[x * 4]) * row[x * 4 + 2];
			count += row[x * 4 + 2];
		}
	}
	context->Unmap(cadenceStaging_.get(), 0);
	if(count <= 0)
		return false;
	change = sum / count;
	return true;
}

void Renderer::ReportCadence()
{
	if(cadencePictures_ > 0)
	{
		LogInfo("render", "Game cadence: known for {} of {} pictures (found {} time(s)); {} pictures never seen, {} not measured", cadenceLockedPictures_, cadencePictures_,
				cadenceLocks_, cadenceSkipped_, cadenceMissed_);
	}
	cadenceReportUs_ = NowUs();
	cadenceMissed_ = cadencePictures_ = cadenceLockedPictures_ = cadenceLocks_ = cadenceSkipped_ = 0;
}

// Development aids, for a test scene whose exact motion is known (a folder of
// files, one per pair of pictures, named by the numbers the test playback gives
// them: see OracleDir).
//
// The exact motion takes the place of the one just estimated, on both sides: to
// see what the generator makes of a perfect estimate.
void Renderer::LoadExactMotion(int64_t picture)
{
	if(OracleDir().empty())
		return;
	wchar_t name[64];
	std::vector<float> values;
	int width = 0, height = 0;
	swprintf_s(name, L"b%05lld_%05lld.flow", static_cast<long long>(picture), static_cast<long long>(lastMotionPts_));
	if(LoadMotionFile(std::filesystem::path(OracleDir()) / name, values, width, height))
		motion_.WriteField(values, width, height);
	// (the previous picture's own points: where each goes, turned into the motion
	// towards the previous picture that both fields are kept as)
	swprintf_s(name, L"b%05lld_%05lld.flow", static_cast<long long>(lastMotionPts_), static_cast<long long>(picture));
	if(LoadMotionFile(std::filesystem::path(OracleDir()) / name, values, width, height))
	{
		for(float &value : values)
			value = -value;
		motion_.WriteField(values, width, height, true);
	}
}

// The motion used for a picture of a series goes to two files beside its
// pictures, one per side, each as where the points of its picture go: to measure
// the estimate itself against the exact motion.
void Renderer::SaveMotion(const std::wstring &folder, int64_t picture)
{
	wchar_t name[64];
	std::vector<float> values;
	int width = 0, height = 0;
	if(motion_.ReadField(values, width, height))
	{
		swprintf_s(name, L"p%05lld_to%05lld.flow", static_cast<long long>(picture), static_cast<long long>(lastMotionPts_));
		SaveMotionFile(std::filesystem::path(folder) / name, values, width, height);
	}
	if(motion_.ReadField(values, width, height, true))
	{
		for(float &value : values)
			value = -value;
		swprintf_s(name, L"p%05lld_to%05lld.flow", static_cast<long long>(lastMotionPts_), static_cast<long long>(picture));
		SaveMotionFile(std::filesystem::path(folder) / name, values, width, height);
	}
}

void Renderer::CountRepeatedPicture()
{
	// A picture of the stream all the same: it is on screen, as its original.
	presented_++;
	fpsWindowFrames_++;
}

void Renderer::ExpireFigures()
{
	// No picture shown for a while (the stream stalled, or every picture went to a
	// window that is not shown): the figures say so, instead of keeping the rate
	// of the last second that had pictures until the next one is drawn.
	if(fpsWindowStartUs_ == 0)
		return;
	const int64_t now = NowUs();
	if(now - fpsWindowStartUs_ < 1500000)
		return;
	CloseFiguresWindow(now);
	std::lock_guard lock(stateMutex_);
	stats_.fps = fps_;
	stats_.displayFps = displayFps_ > 0 ? displayFps_ : fps_;
}

/// What was counted since the last time, as so many pictures per second.
void Renderer::CloseFiguresWindow(int64_t now)
{
	const double seconds = static_cast<double>(now - fpsWindowStartUs_) / 1.0e6;
	fps_ = fpsWindowFrames_ / seconds;
	// (a pause, a menu: nearly nothing is drawn while nothing moves, which says nothing of
	// what the display is given when something does, nor of the game's rate)
	const bool fixed = fpsWindowFixed_ && fpsWindowFrames_ > 0;
	if(!fixed)
		displayFps_ = shownWindowPictures_ / seconds;
	gameFps_ = fixed ? 0.0 : fpsWindowNews_ / seconds;
	fpsWindowFrames_ = 0;
	fpsWindowNews_ = 0;
	shownWindowPictures_ = 0;
	fpsWindowFixed_ = false;
	fpsWindowStartUs_ = now;
}

void Renderer::StopCadence()
{
	// (the end of a stream, or of the option: what it did is worth a line)
	ReportCadence();
	cadence_.Reset();
	cadenceLuma_[0] = {};
	cadenceLuma_[1] = {};
	cadenceGrid_ = {};
	cadenceStaging_.reset();
	cadenceLast_ = -1;
	cadenceStill_ = 0;
	cadenceHavePrevious_ = false;
	cadenceOn_ = false;
	cadenceReportUs_ = 0;
}

void Renderer::UpdateColorMatrix(const AVFrame *frame, bool tenBit)
{
	const bool fullRange = frame->color_range == AVCOL_RANGE_JPEG || frame->format == AV_PIX_FMT_YUVJ420P;
	int standard = 709;
	switch(frame->colorspace)
	{
		case AVCOL_SPC_BT2020_NCL:
		case AVCOL_SPC_BT2020_CL:
			standard = 2020;
			break;
		case AVCOL_SPC_BT470BG:
		case AVCOL_SPC_SMPTE170M:
			standard = 601;
			break;
		case AVCOL_SPC_UNSPECIFIED:
			standard = frame->height >= 720 ? 709 : 601;
			break;
		default:
			standard = 709;
			break;
	}
	sourceHdr_ = frame->color_trc == AVCOL_TRC_SMPTE2084;
	if(sourceHdr_)
		standard = 2020;
	sourceStandard_ = standard;
	sourceFullRange_ = fullRange;

	const int key = standard * 8 + (fullRange ? 1 : 0) + (tenBit ? 2 : 0);
	if(key == matrixKey_)
		return;
	matrixKey_ = key;

	double kr = 0.2126, kb = 0.0722;
	if(standard == 601)
	{
		kr = 0.299;
		kb = 0.114;
	}
	else if(standard == 2020)
	{
		kr = 0.2627;
		kb = 0.0593;
	}
	const double kg = 1.0 - kr - kb;

	// Sampled values are code / maxCode; P010 stores its 10-bit codes shifted left by 6.
	const double maxCode = tenBit ? 65535.0 : 255.0;
	const double shift = tenBit ? 64.0 : 1.0;
	const double chromaZero = (tenBit ? 512.0 : 128.0) * shift / maxCode;
	double lumaZero, lumaScale, chromaScale;
	if(fullRange)
	{
		lumaZero = 0.0;
		lumaScale = maxCode / ((tenBit ? 1023.0 : 255.0) * shift);
		chromaScale = lumaScale;
	}
	else
	{
		lumaZero = (tenBit ? 64.0 : 16.0) * shift / maxCode;
		lumaScale = maxCode / ((tenBit ? 876.0 : 219.0) * shift);
		chromaScale = maxCode / ((tenBit ? 896.0 : 224.0) * shift);
	}

	yuvOffset_[0] = static_cast<float>(lumaZero);
	yuvOffset_[1] = static_cast<float>(chromaZero);
	yuvOffset_[2] = static_cast<float>(chromaZero);
	yuvOffset_[3] = 0;
	const double rows[3][3] = {
		{ lumaScale, 0.0, 2.0 * (1.0 - kr) * chromaScale },
		{ lumaScale, -2.0 * kb * (1.0 - kb) / kg * chromaScale, -2.0 * kr * (1.0 - kr) / kg * chromaScale },
		{ lumaScale, 2.0 * (1.0 - kb) * chromaScale, 0.0 },
	};
	for(int r = 0; r < 3; r++)
	{
		for(int c = 0; c < 3; c++)
			yuvRows_[r][c] = static_cast<float>(rows[r][c]);
		yuvRows_[r][3] = 0;
	}
	LogInfo("render", "Colour: BT.{} {} range, {}-bit{}", standard, fullRange ? "full" : "limited", tenBit ? 10 : 8,
			sourceHdr_ ? ", HDR10 (PQ)" : "");
}

void Renderer::RunPass(ID3D11PixelShader *shader, ID3D11ShaderResourceView *tex0, ID3D11ShaderResourceView *tex1,
		ID3D11RenderTargetView *target, int targetWidth, int targetHeight, const ShaderParams &params, const D3D11_VIEWPORT *viewport,
		bool blend, ID3D11ShaderResourceView *tex2)
{
	ID3D11DeviceContext *context = device_->Context();

	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(context->Map(paramsBuffer_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		std::memcpy(mapped.pData, &params, sizeof(params));
		context->Unmap(paramsBuffer_.get(), 0);
	}

	ID3D11ShaderResourceView *none[2] = { nullptr, nullptr };
	context->PSSetShaderResources(0, 2, none);
	context->OMSetRenderTargets(1, &target, nullptr);
	D3D11_VIEWPORT full{ 0.0f, 0.0f, static_cast<float>(targetWidth), static_cast<float>(targetHeight), 0.0f, 1.0f };
	context->RSSetViewports(1, viewport ? viewport : &full);
	context->RSSetState(rasterizer_.get());
	context->OMSetBlendState(blend ? blend_.get() : nullptr, nullptr, 0xffffffff);
	context->OMSetDepthStencilState(nullptr, 0);
	context->IASetInputLayout(nullptr);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(vertexShader_.get(), nullptr, 0);
	context->PSSetShader(shader, nullptr, 0);
	ID3D11Buffer *buffers[1] = { paramsBuffer_.get() };
	context->PSSetConstantBuffers(0, 1, buffers);
	ID3D11SamplerState *samplers[2] = { samplerLinear_.get(), samplerPoint_.get() };
	context->PSSetSamplers(0, 2, samplers);
	ID3D11ShaderResourceView *resources[2] = { tex0, tex1 };
	context->PSSetShaderResources(0, 2, resources);
	if(tex2)
		context->PSSetShaderResources(2, 1, &tex2);
	context->Draw(3, 0);
	context->PSSetShaderResources(0, 2, none);
	if(tex2)
		context->PSSetShaderResources(2, 1, none);
	ID3D11RenderTargetView *noTarget = nullptr;
	context->OMSetRenderTargets(1, &noTarget, nullptr);
}

std::string Renderer::EffectiveUpscaler(const RenderConfig &config, int sourceWidth, int sourceHeight, int outWidth, int outHeight) const
{
	const bool enlarging = outWidth > sourceWidth || outHeight > sourceHeight;
	const bool withinVsrLimits = outWidth <= 3840 && outHeight <= 2160;
	// (vsrUsable_, dlssUsable_: whether they can take this frame's kind of picture)
	const bool sdk = VsrReady() && vsrUsable_ && !vsrSdkFailed_ && enlarging && withinVsrLimits;
	const bool driver = vsrDriverAvailable_ && !vsrFailed_ && enlarging && withinVsrLimits;
	const char *classic = enlarging ? "lanczos" : "bilinear";

	std::string_view wanted = RequestedUpscaler(config);
	// What takes over when DLSS, FSR or XeSS cannot be used: what was (or would be)
	// enlarging before it, so that giving the technology up changes nothing else; the
	// best this card has when the technology was to enlarge by itself.
	const bool alone = config.enlargeBefore == "off";
	const std::string_view withoutTechnology = alone ? std::string_view("auto")
			: config.enlargeBefore == "auto" && sdk ? std::string_view("vsr_sdk") : std::string_view(classic);
	if(wanted == "dlss")
	{
		// Same size (anti-aliasing only) or larger; never chosen by "auto": it is
		// made for games that describe their own motion, not for video.
		const bool dlss = DlssReady() && dlssUsable_ && !dlssFailed_ && !temporalOff_ && outWidth >= sourceWidth && outHeight >= sourceHeight
				&& sourceWidth >= 320 && sourceHeight >= 180;
		if(dlss)
			return "dlss";
		wanted = withoutTechnology;
	}
	if(wanted == "dlss5")
	{
		// It works on the picture received, whatever the size it is shown at; another method
		// enlarges after it. Never chosen by "auto": it changes the look of the game.
		const bool there = !config.dlss5Folder.empty() && !neuralFailed_ && !temporalOff_ && dlssUsable_ && config.debugView.empty();
		if(there && sourceWidth >= 320 && sourceHeight >= 180 && sourceWidth <= 3840 && sourceHeight <= 2160)
			return "dlss5";
		wanted = "vsr_sdk";
	}
	if(wanted == "fsr" || wanted == "xess" || wanted == "d3d12copy")
	{
		// Like DLSS, never chosen by "auto". Enlarging by themselves: up to three times
		// larger each way, the most they are made for (after another method they run at
		// the picture's own size, whatever it is). ("d3d12copy": a test of the path they
		// share, at the picture's own size.)
		const bool there = wanted == "fsr" ? fsrAvailable_.load() : wanted == "xess" ? xessAvailable_.load() : copyAvailable_.load();
		// (a debug view also has the technology enlarge by itself: see DrawFrame)
		const bool byItself = alone || !config.debugView.empty();
		const bool fits = wanted == "d3d12copy" ? outWidth == sourceWidth && outHeight == sourceHeight
				: outWidth >= sourceWidth && outHeight >= sourceHeight && sourceWidth >= 320 && sourceHeight >= 180
						&& (!byItself || (outWidth <= sourceWidth * 3 && outHeight <= sourceHeight * 3));
		if(there && dlssUsable_ && !moduleFailed_ && (!temporalOff_ || wanted == "d3d12copy") && fits)
			return std::string(wanted);
		wanted = withoutTechnology;
	}

	if(wanted == "auto")
	{
		// Direct control first: its result does not depend on a driver setting.
		if(sdk)
			return "vsr_sdk";
		if(driver && !vsrJudgedInactive_)
			return "vsr_driver";
		return classic;
	}
	if(wanted == "vsr_sdk")
		return sdk ? "vsr_sdk" : (driver && !vsrJudgedInactive_ ? "vsr_driver" : classic);
	if(wanted == "vsr_driver")
		return driver ? "vsr_driver" : classic;
	if((wanted == "lanczos" || wanted == "sharp" || wanted == "bicubic") && !enlarging)
		return "bilinear";
	if(wanted == "lanczos" || wanted == "sharp" || wanted == "bicubic" || wanted == "bilinear" || wanted == "nearest")
		return std::string(wanted);
	return classic;
}

// ---- video processor (RTX VSR / Intel VPE through the driver)

void Renderer::ReleaseVideoProcessor()
{
	vpInputViews_.clear();
	vpOutputView_.reset();
	videoProcessor_.reset();
	vpEnumerator_.reset();
	vpOutputTexture_ = nullptr;
	vpInWidth_ = vpInHeight_ = vpOutWidth_ = vpOutHeight_ = 0;
}

bool Renderer::EnsureVideoProcessor(int inWidth, int inHeight, bool tenBit, int outWidth, int outHeight)
{
	if(videoProcessor_ && vpInWidth_ == inWidth && vpInHeight_ == inHeight && vpOutWidth_ == outWidth && vpOutHeight_ == outHeight
			&& vpTenBit_ == tenBit && vpStandard_ == sourceStandard_ && vpFullRange_ == sourceFullRange_
			&& vpOutputTexture_ == scaled_.texture.get())
		return true;
	ReleaseVideoProcessor();
	if(!videoDevice_ || !videoContext_)
		return false;

	D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
	content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
	content.InputFrameRate = { 60, 1 };
	content.InputWidth = static_cast<UINT>(inWidth);
	content.InputHeight = static_cast<UINT>(inHeight);
	content.OutputFrameRate = { 60, 1 };
	content.OutputWidth = static_cast<UINT>(outWidth);
	content.OutputHeight = static_cast<UINT>(outHeight);
	content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
	HRESULT hr = videoDevice_->CreateVideoProcessorEnumerator(&content, &vpEnumerator_);
	if(SUCCEEDED(hr))
		hr = videoDevice_->CreateVideoProcessor(vpEnumerator_.get(), 0, &videoProcessor_);
	if(FAILED(hr))
	{
		LogWarn("render", "Video processor unavailable: {}", HresultText(hr));
		ReleaseVideoProcessor();
		return false;
	}

	D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDesc{};
	outputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
	hr = videoDevice_->CreateVideoProcessorOutputView(scaled_.texture.get(), vpEnumerator_.get(), &outputDesc, &vpOutputView_);
	if(FAILED(hr))
	{
		LogWarn("render", "Video processor output view failed: {}", HresultText(hr));
		ReleaseVideoProcessor();
		return false;
	}

	ID3D11VideoContext *video = videoContext_.get();
	ID3D11VideoProcessor *processor = videoProcessor_.get();
	video->VideoProcessorSetStreamFrameFormat(processor, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
	video->VideoProcessorSetStreamOutputRate(processor, 0, D3D11_VIDEO_PROCESSOR_OUTPUT_RATE_NORMAL, TRUE, nullptr);
	// No automatic "enhancements" (noise reduction, edge enhancement...) from the driver:
	// only the scaling we ask for.
	video->VideoProcessorSetStreamAutoProcessingMode(processor, 0, FALSE);
	RECT source{ 0, 0, inWidth, inHeight };
	RECT dest{ 0, 0, outWidth, outHeight };
	video->VideoProcessorSetStreamSourceRect(processor, 0, TRUE, &source);
	video->VideoProcessorSetStreamDestRect(processor, 0, TRUE, &dest);
	video->VideoProcessorSetOutputTargetRect(processor, TRUE, &dest);

	// The picture's colours, as the shaders read them (UpdateColorMatrix): a small
	// stream is coded the BT.601 way, and some sources use the full range.
	if(auto video1 = videoContext_.try_query<ID3D11VideoContext1>())
	{
		DXGI_COLOR_SPACE_TYPE input;
		if(sourceStandard_ == 601)
			input = sourceFullRange_ ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601;
		else if(sourceStandard_ == 2020)
			input = sourceFullRange_ ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020;
		else
			input = sourceFullRange_ ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
		video1->VideoProcessorSetStreamColorSpace1(processor, 0, input);
		video1->VideoProcessorSetOutputColorSpace1(processor, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
	}
	else
	{
		D3D11_VIDEO_PROCESSOR_COLOR_SPACE space{};
		space.YCbCr_Matrix = sourceStandard_ == 601 ? 0 : 1; // BT.601 or BT.709
		space.Nominal_Range = sourceFullRange_ ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
		video->VideoProcessorSetStreamColorSpace(processor, 0, &space);
		D3D11_VIDEO_PROCESSOR_COLOR_SPACE output{};
		output.RGB_Range = 0; // full range RGB
		video->VideoProcessorSetOutputColorSpace(processor, &output);
	}

	if(device_->Info().Nvidia())
	{
		struct
		{
			UINT version;
			UINT method;
			UINT enable;
		} extension = { 0x1, 0x2, 1 };
		hr = video->VideoProcessorSetStreamExtension(processor, 0, &kNvidiaPpeInterface, sizeof(extension), &extension);
		if(FAILED(hr))
			LogWarn("render", "The NVIDIA driver refused RTX Video Super Resolution: {}", HresultText(hr));
	}
	else if(device_->Info().Intel())
	{
		struct IntelExtension
		{
			UINT function;
			void *param;
		};
		UINT value = 0x0003; // interface version 3
		IntelExtension extension{ 0x01, &value };
		hr = video->VideoProcessorSetOutputExtension(processor, &kIntelVpeInterface, sizeof(extension), &extension);
		if(SUCCEEDED(hr))
		{
			value = 0x01; // pre-processing mode
			extension.function = 0x20;
			hr = video->VideoProcessorSetOutputExtension(processor, &kIntelVpeInterface, sizeof(extension), &extension);
		}
		if(SUCCEEDED(hr))
		{
			value = 0x2; // super resolution
			extension.function = 0x37;
			hr = video->VideoProcessorSetStreamExtension(processor, 0, &kIntelVpeInterface, sizeof(extension), &extension);
		}
		if(FAILED(hr))
			LogWarn("render", "The Intel driver refused video super resolution: {}", HresultText(hr));
	}

	vpInWidth_ = inWidth;
	vpInHeight_ = inHeight;
	vpOutWidth_ = outWidth;
	vpOutHeight_ = outHeight;
	vpTenBit_ = tenBit;
	vpStandard_ = sourceStandard_;
	vpFullRange_ = sourceFullRange_;
	vpOutputTexture_ = scaled_.texture.get();
	LogInfo("render", "Video processor ready: {}x{} -> {}x{}", inWidth, inHeight, outWidth, outHeight);
	return true;
}

bool Renderer::BlitVideoProcessor(ID3D11Texture2D *texture, UINT slice)
{
	ID3D11VideoProcessorInputView *inputView = nullptr;
	for(auto &entry : vpInputViews_)
	{
		if(entry.texture == texture && entry.slice == slice)
		{
			inputView = entry.view.get();
			break;
		}
	}
	if(!inputView)
	{
		// A new decoder allocates new textures: forget the old views.
		if(!vpInputViews_.empty() && vpInputViews_.front().texture != texture)
			vpInputViews_.clear();
		D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDesc{};
		inputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
		inputDesc.Texture2D.ArraySlice = slice;
		VpInputView created;
		created.texture = texture;
		created.slice = slice;
		HRESULT hr = videoDevice_->CreateVideoProcessorInputView(texture, vpEnumerator_.get(), &inputDesc, &created.view);
		if(FAILED(hr))
		{
			LogWarn("render", "Video processor input view failed: {}", HresultText(hr));
			return false;
		}
		inputView = created.view.get();
		vpInputViews_.push_back(std::move(created));
	}

	D3D11_VIDEO_PROCESSOR_STREAM stream{};
	stream.Enable = TRUE;
	stream.pInputSurface = inputView;
	HRESULT hr = videoContext_->VideoProcessorBlt(videoProcessor_.get(), vpOutputView_.get(), 0, 1, &stream);
	if(FAILED(hr))
	{
		LogWarn("render", "VideoProcessorBlt failed: {}", HresultText(hr));
		return false;
	}
	return true;
}

// ---- GPU timing of the upscaling stage

void Renderer::BeginGpuTimer()
{
	GpuQuery &query = gpuQueries_[gpuQueryIndex_];
	if(query.pending)
		return;
	ID3D11Device *device = device_->Device();
	if(!query.disjoint)
	{
		D3D11_QUERY_DESC desc{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
		device->CreateQuery(&desc, &query.disjoint);
		desc.Query = D3D11_QUERY_TIMESTAMP;
		device->CreateQuery(&desc, &query.begin);
		device->CreateQuery(&desc, &query.end);
	}
	if(!query.disjoint || !query.begin || !query.end)
		return;
	device_->Context()->Begin(query.disjoint.get());
	device_->Context()->End(query.begin.get());
	gpuTimerOpen_ = true;
}

void Renderer::EndGpuTimer()
{
	if(!gpuTimerOpen_)
		return;
	GpuQuery &query = gpuQueries_[gpuQueryIndex_];
	device_->Context()->End(query.end.get());
	device_->Context()->End(query.disjoint.get());
	query.pending = true;
	gpuTimerOpen_ = false;
	gpuQueryIndex_ = (gpuQueryIndex_ + 1) % static_cast<int>(std::size(gpuQueries_));
}

void Renderer::PollGpuTimer()
{
	ID3D11DeviceContext *context = device_->Context();
	for(auto &query : gpuQueries_)
	{
		if(!query.pending)
			continue;
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
		if(context->GetData(query.disjoint.get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
			continue;
		UINT64 begin = 0, end = 0;
		if(context->GetData(query.begin.get(), &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
				|| context->GetData(query.end.get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
			continue;
		query.pending = false;
		if(disjoint.Disjoint || !disjoint.Frequency || end < begin)
			continue;
		const double ms = static_cast<double>(end - begin) * 1000.0 / static_cast<double>(disjoint.Frequency);
		upscaleGpuMs_ = upscaleGpuMs_ <= 0.0 ? ms : upscaleGpuMs_ * 0.9 + ms * 0.1;

		if(effectiveUpscaler_ == "vsr_driver" && vsrSamples_ < kVsrJudgeSamples)
		{
			vsrGpuMsSum_ += ms;
			if(++vsrSamples_ == kVsrJudgeSamples)
			{
				const double average = vsrGpuMsSum_ / kVsrJudgeSamples;
				if(average < kVsrInactiveGpuMs)
				{
					// A real AI upscale to this size costs milliseconds. This is the
					// plain scaler: Super Resolution is switched off in the NVIDIA app.
					vsrJudgedInactive_ = true;
					vsrInactiveNotice_ = true;
					LogWarn("render", "The driver's video upscale takes {:.2f} ms per frame: RTX Video Super Resolution is not active", average);
				}
				else
					LogInfo("render", "RTX Video Super Resolution is active ({:.2f} ms per frame)", average);
			}
		}
	}
}

void Renderer::BeginGpu(GpuTimer &timer)
{
	GpuQuery &query = timer.queries[timer.index];
	if(query.pending || timer.open)
		return;
	ID3D11Device *device = device_->Device();
	if(!query.disjoint)
	{
		D3D11_QUERY_DESC desc{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
		device->CreateQuery(&desc, &query.disjoint);
		desc.Query = D3D11_QUERY_TIMESTAMP;
		device->CreateQuery(&desc, &query.begin);
		device->CreateQuery(&desc, &query.end);
	}
	if(!query.disjoint || !query.begin || !query.end)
		return;
	device_->Context()->Begin(query.disjoint.get());
	device_->Context()->End(query.begin.get());
	timer.open = true;
}

void Renderer::EndGpu(GpuTimer &timer)
{
	if(!timer.open)
		return;
	GpuQuery &query = timer.queries[timer.index];
	device_->Context()->End(query.end.get());
	device_->Context()->End(query.disjoint.get());
	query.pending = true;
	timer.open = false;
	timer.index = (timer.index + 1) % static_cast<int>(std::size(timer.queries));
}

void Renderer::PollGpu(GpuTimer &timer)
{
	ID3D11DeviceContext *context = device_->Context();
	for(auto &query : timer.queries)
	{
		if(!query.pending)
			continue;
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
		if(context->GetData(query.disjoint.get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
			continue;
		UINT64 begin = 0, end = 0;
		if(context->GetData(query.begin.get(), &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
				|| context->GetData(query.end.get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
			continue;
		query.pending = false;
		if(disjoint.Disjoint || !disjoint.Frequency || end < begin)
			continue;
		if(timer.leave > 0)
		{
			timer.leave--;
			continue;
		}
		const double ms = static_cast<double>(end - begin) * 1000.0 / static_cast<double>(disjoint.Frequency);
		timer.ms = timer.ms <= 0.0 ? ms : timer.ms * 0.9 + ms * 0.1;
	}
}

void Renderer::HandleScreenshot(std::vector<ScreenshotRequest> &list)
{
	std::vector<ScreenshotRequest> requests;
	requests.swap(list);
	for(auto &request : requests)
	{
		// "Output" is the picture as displayed, sharpening and adjustments included.
		// Both come from a copy made for the file by the frame just drawn.
		Target &target = request.source ? shotSource_ : shot_;
		const bool ready = request.source ? shotSourceReady_ : shotReady_;
		const bool raw = IsRawShot(request.file);
		bool ok = false;
		std::vector<uint8_t> pixels;
		int width = target.width, height = target.height;
		if(target.texture && haveScaled_ && ready)
		{
			D3D11_TEXTURE2D_DESC desc{};
			target.texture->GetDesc(&desc);
			desc.Usage = D3D11_USAGE_STAGING;
			desc.BindFlags = 0;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			desc.MiscFlags = 0;
			wil::com_ptr<ID3D11Texture2D> staging;
			if(SUCCEEDED(device_->Device()->CreateTexture2D(&desc, nullptr, &staging)))
			{
				device_->Context()->CopyResource(staging.get(), target.texture.get());
				D3D11_MAPPED_SUBRESOURCE mapped{};
				if(SUCCEEDED(device_->Context()->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped)))
				{
					pixels.resize(static_cast<size_t>(width) * height * 4);
					for(int y = 0; y < height; y++)
						std::memcpy(pixels.data() + static_cast<size_t>(y) * width * 4,
								static_cast<const uint8_t *>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
								static_cast<size_t>(width) * 4);
					device_->Context()->Unmap(staging.get(), 0);
					ok = true;
				}
			}
		}
		const bool wideData = target.format == kWideFormat;
		auto done = std::move(request.done);
		auto file = std::move(request.file);
		if(!ok)
		{
			MainThread::Post([done, file] {
				if(done)
					done(false, file);
			});
			continue;
		}
		// Encoding a 4K PNG takes a while: never on the render thread.
		std::thread([pixels = std::move(pixels), width, height, file, done, raw, wideData]() mutable {
			if(raw)
			{
				// "PSR1", width, height, bits per colour, then the pixels as the
				// graphics card holds them: BGRA bytes (8 bits), or one 32-bit
				// word per pixel with red in the low 10 bits (10 bits).
				const uint32_t header[4] = { 0x31525350u, static_cast<uint32_t>(width), static_cast<uint32_t>(height), wideData ? 10u : 8u };
				bool saved = false;
				FILE *out = nullptr;
				if(_wfopen_s(&out, file.c_str(), L"wb") == 0 && out)
				{
					saved = std::fwrite(header, sizeof(header), 1, out) == 1 && std::fwrite(pixels.data(), 1, pixels.size(), out) == pixels.size();
					std::fclose(out);
				}
				MainThread::Post([done, file, saved] {
					if(done)
						done(saved, file);
				});
				return;
			}
			if(wideData)
			{
				// 10 bits per colour, red first: to the 8-bit BGRA an image file takes.
				for(size_t i = 0; i + 4 <= pixels.size(); i += 4)
				{
					uint32_t value;
					std::memcpy(&value, pixels.data() + i, 4);
					const uint32_t red = value & 0x3FFu, green = (value >> 10) & 0x3FFu, blue = (value >> 20) & 0x3FFu;
					pixels[i] = static_cast<uint8_t>((blue * 255u + 511u) / 1023u);
					pixels[i + 1] = static_cast<uint8_t>((green * 255u + 511u) / 1023u);
					pixels[i + 2] = static_cast<uint8_t>((red * 255u + 511u) / 1023u);
					pixels[i + 3] = 255;
				}
			}
			const bool comReady = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
			const bool saved = SaveBgraImage(file, pixels.data(), static_cast<uint32_t>(width), static_cast<uint32_t>(height),
					static_cast<uint32_t>(width) * 4);
			if(comReady)
				CoUninitialize();
			MainThread::Post([done, file, saved] {
				if(done)
					done(saved, file);
			});
		}).detach();
	}
}

void Renderer::DrawFrame(AVFrame *frame)
{
	if(stillShown_ != still_)
	{
		// (its first picture can come in the very turn that began before the stream did)
		stillShown_ = still_;
		ForgetKept();
	}
	RenderConfig config;
	uint32_t changes;
	{
		std::lock_guard lock(stateMutex_);
		config = config_;
		changes = configChanges_;
		if(stillShown_)
		{
			// (the page's shades, asked for while this picture was on its way)
			look_ = lookAsked_;
			stillLight_ = stillLightAsked_;
		}
	}
	const int64_t entered = NowUs(); // (this turn begins)

	std::unique_lock d3d(device_->Lock());
	const int64_t dueUs = lastTakenDueUs_; // when this picture was to be shown
	ID3D11DeviceContext *context = device_->Context();

	const bool hardware = frame->format == AV_PIX_FMT_D3D11;
	AVPixelFormat softwareFormat = static_cast<AVPixelFormat>(frame->format);
	if(hardware && frame->hw_frames_ctx)
		softwareFormat = reinterpret_cast<AVHWFramesContext *>(frame->hw_frames_ctx->data)->sw_format;
	const AVPixFmtDescriptor *descriptor = av_pix_fmt_desc_get(softwareFormat);
	const bool tenBit = descriptor && descriptor->comp[0].depth > 8;
	const int width = Even(frame->width);
	const int height = Even(frame->height);
	if(width < 16 || height < 16)
		return;

	// ---- where the picture goes in the window
	// The zoom comes on top of the framing. Below 100 % the picture is simply
	// produced smaller. Above, it is still produced at the framed size (the
	// upscalers keep working exactly as without zoom, within their limits) and
	// the final pass enlarges it around its centre.
	const double zoom = std::clamp(config.zoom, 50, 300) / 100.0;
	const double shrink = std::min(zoom, 1.0);
	const double magnify = std::max(zoom, 1.0);
	const double scaleX = static_cast<double>(backWidth_) / width;
	const double scaleY = static_cast<double>(backHeight_) / height;
	int outWidth, outHeight;
	if(config.scaling == "stretch")
	{
		outWidth = static_cast<int>(std::lround(backWidth_ * shrink));
		outHeight = static_cast<int>(std::lround(backHeight_ * shrink));
	}
	else
	{
		const double scale = (config.scaling == "fill" ? std::max(scaleX, scaleY) : std::min(scaleX, scaleY)) * shrink;
		outWidth = static_cast<int>(std::lround(width * scale));
		outHeight = static_cast<int>(std::lround(height * scale));
	}
	outWidth = std::clamp(Even(outWidth), 16, kMaxOutputWidth);
	outHeight = std::clamp(Even(outHeight), 16, kMaxOutputHeight);
	// A one pixel rounding gap would show as a line at the window edge. (The
	// picture is made at an even size: for a window of odd size the final pass
	// draws it over that one pixel more, one column or row shown twice, rather
	// than leave a black line.)
	const bool fullWidth = std::abs(outWidth - backWidth_) <= 2;
	const bool fullHeight = std::abs(outHeight - backHeight_) <= 2;
	if(fullWidth)
		outWidth = Even(backWidth_);
	if(fullHeight)
		outHeight = Even(backHeight_);
	const bool enlarged = magnify > 1.001;
	const int shownWidth = enlarged ? static_cast<int>(std::lround(outWidth * magnify)) : fullWidth ? backWidth_ : outWidth;
	const int shownHeight = enlarged ? static_cast<int>(std::lround(outHeight * magnify)) : fullHeight ? backHeight_ : outHeight;
	RECT dest{};
	dest.left = (backWidth_ - shownWidth) / 2;
	dest.top = (backHeight_ - shownHeight) / 2;
	dest.right = dest.left + shownWidth;
	dest.bottom = dest.top + shownHeight;

	UpdateColorMatrix(frame, tenBit);
	if(probing_)
		RunProbe(frame, width, height, tenBit);

	// ---- frame generation: does this picture go through it, and does it bring anything new?
	double intervalUs;
	{
		std::lock_guard lock(queueMutex_);
		intervalUs = arrivals_.IntervalUs();
	}
	// (the stream's rate as it was asked for: the one measured wanders a little)
	const double streamUs = config.streamFps > 0 ? 1.0e6 / config.streamFps : intervalUs;
	// "Too slow" was said of one choice of the user's (a level, an engine, an upscaler):
	// another is judged afresh.
	if(const uint32_t choices = fgChoices_; choices != fgChoiceSeen_)
	{
		fgChoiceSeen_ = choices;
		fgStepMore_ = 0;
		ForgetPlans();
		fgGivenUp_ = false;
		fgLateCycles_ = 0;
		if(motion_.Light())
		{
			motion_.SetLight(false);
			frameGen_.Reset();
			PauseRefreshes();
		}
	}
	bool generate = FrameGenAllowed(config);
	const int64_t index = generate ? PlaceInStream(frame) : 0;
	if(generate && fgLive_)
		timeline_.Arrived(index, static_cast<double>(lastTakenUs_));
	if(generate && config.frameGenCadence)
	{
		// A game slower than the stream has each of its pictures sent several times. The
		// copies are left alone: what is shown goes from one picture of the game to the next.
		if(fgLive_)
		{
			// (the refreshes that fall while the card is asked get their picture first)
			d3d.unlock();
			PictureReady();
			ServeRefreshes(NowUs() + static_cast<int64_t>(fgJudgeUs_));
			d3d.lock();
		}
		Brings brings = JudgePicture(frame, width, height, tenBit, index, d3d);
		if(brings == Brings::Still && RedrawDue())
			brings = Brings::New;
		if(brings != Brings::New)
		{
			if(brings == Brings::Still)
			{
				// (it takes the place of the newest one, the very same: what comes next goes from it)
				timeline_.Still(index);
				fgNewest_ = index;
				fgNewestCameUs_ = lastTakenUs_;
				fpsWindowFixed_ = true;
				// (nor is it a pause for what remembers the pictures before: they are this one)
				const int64_t now = NowUs();
				if(fgTurnUs_ != 0)
					fgTurnUs_ = lastMotionUs_ = now;
				if(lastDlssFrameUs_ != 0)
					lastDlssFrameUs_ = now;
			}
			CountRepeatedPicture();
			return;
		}
	}
	else if(cadenceOn_)
		StopCadence(); // switched off: give its surfaces back
	configDrawn_ = changes;
	if(generate)
	{
		// A display that shows no more pictures than the stream brings has nothing to
		// gain, unless the game is slower than both: a game at 30 on a display at 60.
		if(cadence_.Locked())
			fgSlowerUntilUs_ = entered + 5000000;
		generate = streamUs * (config.displayHz > 0 ? config.displayHz : 60) > 1.2e6 || entered < fgSlowerUntilUs_;
	}
	if(!generate)
		StopRefreshes();
	else if(fgLive_)
	{
		// (another display, faster or slower)
		if(const UINT queue = QueueFor(config); queue != queueLength_)
			SetQueue(queue, queue + 2);
		TurnPicture(d3d); // the picture on screen becomes the one before: this one is drawn over it
	}
	// (the time spent drawing: not the waits before it, for the display, for the decoder
	// to let go of the device, for the card to compare two pictures)
	const int64_t drawStart = NowUs();

	// ---- NVIDIA Reflex: the driver follows this picture from here to the display
	UpdateReflex(config);
	reflexBegun_ = (reflexFlags_ & PSR_NV_REFLEX_LOW_LATENCY) != 0;
	reflexPresentKeptUs_ = 0;
	// (the markers only feed the driver's own account of the picture, read for the
	// log. What was drawn before this point, for the probe or to tell the game's
	// cadence, is not in it; the pictures generated before this one are.)
	if(reflexBegun_ && reflexMarkers_)
	{
		reflexFrame_++;
		reflex_.Marker(PSR_NV_REFLEX_SIMULATION_START, reflexFrame_);
		reflex_.Marker(PSR_NV_REFLEX_SIMULATION_END, reflexFrame_);
		reflex_.Marker(PSR_NV_REFLEX_RENDERSUBMIT_START, reflexFrame_);
	}
	// (two seconds after it was asked for: what the driver made of the request. The
	// NVIDIA app can set the low latency mode otherwise for a program.)
	if(reflexCheckUs_ != 0 && entered >= reflexCheckUs_)
	{
		reflexCheckUs_ = 0;
		PsrNvReflexStatus status{};
		if(reflexBegun_ && reflex_.ReadStatus(status))
		{
			if(status.lowLatency)
				LogInfo("render", "NVIDIA Reflex: the driver confirms its low latency mode{}", status.fullscreenVrr ? " (variable refresh rate in use)" : "");
			else
				LogWarn("render", "NVIDIA Reflex: the driver keeps its low latency mode off (set otherwise for Distalink in the NVIDIA app?)");
		}
	}

	// ---- what goes to the display
	// An HDR10 stream keeps its values (PQ, BT.2020) from the conversion to the
	// display when that display is in HDR mode; otherwise it is converted to
	// SDR at the first stage, as before. An SDR stream stays SDR, unless RTX
	// Video HDR turns it into HDR after the upscaling. Whatever the case the
	// picture can be carried in 10 bits per colour instead of 8.
	// An HDR10 stream asked for its 10 bits alone (keepSdr) goes the SDR way,
	// whatever the display: converted at the first stage, then as an SDR stream.
	const bool hdrDisplay = (config.displayHdr || config.forceHdr) && config.hdrOutput != "off" && !hdrRefused_;
	bool hdrPass = sourceHdr_ && !config.keepSdr && hdrDisplay;
	// RTX Video HDR is one of NVIDIA's networks: none can be used while DLSS 5 is being started.
	// Where it is in use, that is waited for (the window would otherwise change its mode twice),
	// the decoder going on meanwhile; where it is not yet, it begins after.
	if(neural_.Loading() && hdr_.texture)
	{
		d3d.unlock();
		neural_.Wait();
		d3d.lock();
	}
	bool hdrMade = (!sourceHdr_ || config.keepSdr) && hdrDisplay && config.rtxHdr && RtxHdrReady() && !rtxHdrFailed_ && !neural_.Loading();
	const bool wantWide = !wideRefused_
			&& (config.outputDepth == "10" || (config.outputDepth == "auto" && (config.displayBits >= 10 || config.displayHdr)));
	bool wide = hdrPass || wantWide; // precision of the stages before the final pass
	if(!EnsureOutput(wide || hdrMade, hdrPass || hdrMade))
	{
		if(hdrPass || hdrMade)
		{
			// The display path does not take HDR after all: SDR, like on any other display.
			hdrRefused_ = true;
			hdrFailedNotice_ = true;
			hdrPass = hdrMade = false;
			wide = wantWide;
		}
		if(!EnsureOutput(wide, false))
		{
			wideRefused_ = true;
			wide = false;
			EnsureOutput(false, false);
		}
	}
	const bool hdrOut = hdrPass || hdrMade;
	const bool wideOut = wide || hdrOut;
	workFormat_ = wide ? kWideFormat : kNarrowFormat;
	// NVIDIA's upscalers write their result themselves, which a graphics card
	// may not allow for 10-bit pictures. RTX Video Super Resolution is made for
	// SDR pictures of either precision; an HDR10 one goes to the classic filter.
	const bool aiWritable = !wide || wideWritable_;
	vsrUsable_ = aiWritable && !hdrPass;
	dlssUsable_ = aiWritable && !hdrPass;

	// "Could not run" and "too slow" were said of one choice of the user's: another
	// (another technology, model or version, another enlargement before it) is
	// tried afresh.
	if(const uint32_t choices = temporalChoices_; choices != temporalChoiceSeen_)
	{
		temporalChoiceSeen_ = choices;
		temporalOff_ = false;
		temporalSlowFrames_ = 0;
		dlssFailed_ = false;
		neuralFailed_ = false;
		moduleFailed_ = false;
	}
	std::string method = EffectiveUpscaler(config, width, height, outWidth, outHeight);
	neuralUnfit_ = method != "dlss5" && RequestedUpscaler(config) == "dlss5" && !config.dlss5Folder.empty();
	// The driver path takes 8-bit SDR pictures straight from the GPU decoder.
	if(method == "vsr_driver" && (!hardware || tenBit || sourceHdr_ || wide))
		method = "lanczos";
	// At native size these filters sample the same texels that conversion just wrote.
	const bool useNativeRgb = outWidth == width && outHeight == height && !hdrMade && (method == "bilinear" || method == "nearest");
	if(!useNativeRgb && !EnsureTarget(scaled_, outWidth, outHeight, (VsrReady() || DlssReady()) && aiWritable, workFormat_))
		return;

	// The screenshots asked for are taken from the list once, here: what this picture
	// prepares and what it saves are then the same requests. One that this picture
	// cannot serve (it gives up before the end) goes back for the next.
	std::vector<ScreenshotRequest> shots;
	{
		std::lock_guard lock(stateMutex_);
		shots.swap(screenshots_);
	}
	struct ShotsBack
	{
		Renderer &renderer;
		std::vector<ScreenshotRequest> &left;
		~ShotsBack()
		{
			if(left.empty())
				return;
			std::lock_guard lock(renderer.stateMutex_);
			renderer.screenshots_.insert(renderer.screenshots_.begin(), std::make_move_iterator(left.begin()), std::make_move_iterator(left.end()));
			renderer.redrawPending_ = true;
		}
	} shotsBack{ *this, shots };

	motionThisFrame_ = false;
	motionBothSides_ = generate;

	bool wantSourceRgb = method != "vsr_driver" || config.compare || generate;
	for(const auto &request : shots)
		wantSourceRgb = wantSourceRgb || request.source;
	rgbNow_ = false;

	effectiveUpscaler_ = method;
	PollGpuTimer();
	PollGpu(sharedMotionTimer_);
	// (the upscaling time holds DLSS's motion estimate; the part of it made for
	// frame generation is taken off: it says nothing about DLSS)
	sharedMotionMs_ = (method == "dlss" || method == "dlss5" || method == "fsr" || method == "xess" || method == "d3d12copy") && motionBothSides_
			? std::min(sharedMotionTimer_.ms, upscaleGpuMs_) : 0.0;
	// DLSS, FSR and XeSS are made for games: pictures a game shifts by a fraction of
	// a pixel every time, with their depth and their exact motion. A video stream
	// has none of that, and on their own they give a less faithful picture than the
	// Lanczos filter (measured: see the README). What they do bring is steadiness
	// from one picture to the next. So the picture is enlarged first (RTX Video
	// Super Resolution when it is there, the Lanczos filter otherwise) and the
	// technology then runs at the picture's own size, over what was enlarged.
	// config.enlargeBefore says what enlarges ("off": the technology, by itself).
	const bool temporalMethod = method == "dlss" || method == "fsr" || method == "xess";
	const bool enlargeFirst = temporalMethod && config.enlargeBefore != "off" && config.debugView.empty();
	if(temporalMethod || method == "dlss5")
	{
		// Three seconds above the budget: this graphics card is too slow for it.
		// It is given up for the stream, and the application says so; what enlarges
		// before it stays.
		temporalSlowFrames_ = upscaleGpuMs_ - sharedMotionMs_ > TemporalBudgetMs() ? temporalSlowFrames_ + 1 : 0;
		if(temporalSlowFrames_ > 180)
		{
			temporalSlowFrames_ = 0;
			temporalOff_ = true;
			{
				std::lock_guard lock(stateMutex_);
				temporalSlowNotice_ = method;
			}
			LogWarn("render", "{} takes {:.1f} ms per picture on this graphics card: given up for this stream", method, upscaleGpuMs_ - sharedMotionMs_);
			if(method == "dlss")
				StopDlss();
			else if(method == "dlss5")
				StopNeural();
			else
				StopModuleUpscaler();
			if(!generate)
			{
				motion_.Release(); // (nothing else works from it)
				lastMotionUs_ = 0;
			}
			method = EffectiveUpscaler(config, width, height, outWidth, outHeight);
			if(method == "vsr_driver" && (!hardware || tenBit || sourceHdr_ || wide))
				method = "lanczos";
			effectiveUpscaler_ = method;
		}
	}
	else
		temporalSlowFrames_ = 0;

	ShaderParams params{};
	std::memcpy(params.yuvOffset, yuvOffset_, sizeof(params.yuvOffset));
	std::memcpy(params.yuvRow0, yuvRows_[0], sizeof(params.yuvRow0));
	std::memcpy(params.yuvRow1, yuvRows_[1], sizeof(params.yuvRow1));
	std::memcpy(params.yuvRow2, yuvRows_[2], sizeof(params.yuvRow2));

	// ---- the stream's own picture as RGB
	if(wantSourceRgb)
	{
		if(!LoadSource(frame, width, height, tenBit) || !EnsureTarget(rgb_, width, height, false, workFormat_))
			return;

		ShaderParams convert = params;
		convert.srcSize[0] = static_cast<float>(width);
		convert.srcSize[1] = static_cast<float>(height);
		convert.srcSize[2] = 1.0f / width;
		convert.srcSize[3] = 1.0f / height;
		convert.dstSize[0] = static_cast<float>(width);
		convert.dstSize[1] = static_cast<float>(height);
		convert.dstSize[2] = 1.0f / width;
		convert.dstSize[3] = 1.0f / height;
		// 4:2:0 chroma is sited on the left luma column: shift by half a luma texel.
		convert.misc[2] = frame->chroma_location == AVCHROMA_LOC_CENTER ? 0.0f : 0.5f / width;
		// An HDR10 stream: kept as it is for an HDR display, converted to SDR otherwise
		// (its highlights by what was measured of the pictures before this one).
		convert.misc[3] = !sourceHdr_ ? 0.0f : hdrPass ? 2.0f : 1.0f;
		if(sourceHdr_ && !hdrPass)
			MeasurePeak(width, height);
		else if(peakInUse_)
			ResetPeak();
		convert.dir[3] = static_cast<float>(width / 2);
		convert.extra[0] = static_cast<float>(height / 2);
		convert.extra[1] = kPs5SdrWhiteNits;
		convert.extra[2] = toneKnee_;
		convert.extra[3] = tonePeak_;
		RunPass(psConvert_.get(), sourceLuma_.get(), sourceChroma_.get(), rgb_.view.get(), width, height, convert);
		// What the encoder leaves is taken off here, before anything is made of the picture.
		// (The comparison side then shows the picture cleaned too: it compares enlargements.)
		if(config.cleanup != "off" && EnsureTarget(clean_, width, height, false, workFormat_))
		{
			ShaderParams clean = convert;
			// (measured on the test scene at 4 to 15 Mb/s, against the exact picture: 0.2, 0.3
			// and 0.35 dB nearer to it, for 3, 5 and 8 % of the finest detail; past that the
			// picture gets further away again)
			clean.look[0] = config.cleanup == "light" ? 0.04f : config.cleanup == "strong" ? 0.11f : 0.07f;
			// (kept as HDR10, the same detail is worth less than half as much in its values)
			if(hdrPass)
				clean.look[0] *= 0.45f;
			RunPass(psClean_.get(), rgb_.resource.get(), nullptr, clean_.view.get(), width, height, clean);
			std::swap(rgb_, clean_);
		}
		else if(config.cleanup == "off" && clean_.texture)
			clean_ = {};
		rgbNow_ = true;
		rgbHdr_ = hdrPass;
		relit_ = false;
	}

	// ---- upscaling
	if(method != "dlss" && dlssInUse_)
	{
		StopDlss(); // another method was chosen: give the video memory back
		// (the motion estimator's too, unless frame generation still works from it)
		if(!generate)
		{
			motion_.Release();
			lastMotionUs_ = 0;
		}
	}
	if(method != "dlss5" && (neuralInUse_ || neural_.Started()))
	{
		const bool used = neuralInUse_; // (rather than still being started)
		StopNeural();
		if(used && !generate)
		{
			motion_.Release();
			lastMotionUs_ = 0;
		}
	}
	// (decided again: the method may just have been given up above)
	const bool temporalNow = method == "dlss" || method == "fsr" || method == "xess";
	const bool moduleMethod = method == "fsr" || method == "xess" || method == "d3d12copy";
	if(!moduleMethod && moduleInUse_)
	{
		StopModuleUpscaler();
		if(!generate && method != "dlss")
		{
			motion_.Release();
			lastMotionUs_ = 0;
		}
	}
	// The same for the driver's scaler: its views keep the decoder's surfaces alive
	// (those of a decoder replaced since included, when decoding fell back to the
	// CPU) and the picture it last wrote to.
	if(method != "vsr_driver" && (videoProcessor_ || !vpInputViews_.empty()))
		ReleaseVideoProcessor();
	BeginGpuTimer();
	bool upscaled = useNativeRgb;
	// One of the three technologies made for games: either it enlarges by itself,
	// or (see above) another method does and it follows.
	const bool follows = temporalNow && enlargeFirst;
	const auto technologyFailed = [&] {
		// Not again on every frame: the next best method takes over.
		if(method == "dlss")
		{
			dlssFailed_ = true;
			StopDlss();
		}
		else if(method == "dlss5")
		{
			neuralFailed_ = true;
			StopNeural();
		}
		else
		{
			moduleFailed_ = true;
			StopModuleUpscaler();
		}
		{
			std::lock_guard lock(stateMutex_);
			technologyFailedNotice_ = method;
		}
		if(!generate)
		{
			motion_.Release(); // (nothing else works from it)
			lastMotionUs_ = 0;
		}
		const std::string asked = method;
		method = EffectiveUpscaler(config, width, height, outWidth, outHeight);
		if(method == "vsr_driver")
			method = "lanczos";
		effectiveUpscaler_ = method;
		LogWarn("render", "{} could not run; using {} instead", asked, method);
	};
	// DLSS 5 does not enlarge: it draws the picture received again, and what follows works from
	// what it made.
	bool neuralWaits = false;
	if(method == "dlss5")
	{
		const NeuralRender::State state = RunNeural(config, width, height, frame->pts);
		neuralWaits = state == NeuralRender::State::Loading;
		if(state == NeuralRender::State::Failed)
			technologyFailed();
	}
	// (nothing is asked of NVIDIA's other networks while it is being started: they would wait.
	// Only this thread starts it, and not while it draws.)
	const bool ngxBusy = neural_.Loading();
	neuralWaits_ = neuralWaits || ngxBusy;
	// (FSR and XeSS are set up for one size: while a window is being resized, a classic
	// filter draws instead. DLSS keeps to a few fixed enlargements and does not mind.)
	bool waitsForSize = false;
	if((temporalNow && !follows) || method == "d3d12copy")
	{
		waitsForSize = (method == "dlss" && ngxBusy) || ((method == "fsr" || method == "xess") && !TemporalSizeSettled(outWidth, outHeight));
		if(!waitsForSize)
		{
			upscaled = method == "dlss" ? RunDlss(config, width, height, outWidth, outHeight, frame->pts)
					: RunModuleUpscaler(config, method, width, height, outWidth, outHeight, frame->pts);
			if(!upscaled)
				technologyFailed();
			else if(temporalNow && config.debugView.empty() && EnlargePlain(width, height, temporal_))
				HoldToPicture(temporal_);
		}
	}

	// What the stages below draw: the method itself, or what enlarges before the
	// technology that follows.
	std::string spatial = method;
	if(waitsForSize || (ngxBusy && (method == "vsr_sdk" || method == "dlss5")))
		spatial = outWidth > width || outHeight > height ? "lanczos" : "bilinear";
	else if(follows || method == "dlss5")
	{
		const bool enlarging = outWidth > width || outHeight > height;
		const bool vsr = !ngxBusy && (method == "dlss5" || config.enlargeBefore == "auto") && VsrReady() && vsrUsable_ && !vsrSdkFailed_ && enlarging && outWidth <= 3840
				&& outHeight <= 2160;
		spatial = vsr ? "vsr_sdk" : enlarging ? "lanczos" : "bilinear";
	}
	if(spatial == "vsr_driver")
	{
		auto *texture = reinterpret_cast<ID3D11Texture2D *>(frame->data[0]);
		const UINT slice = static_cast<UINT>(reinterpret_cast<intptr_t>(frame->data[1]));
		upscaled = EnsureVideoProcessor(width, height, tenBit, outWidth, outHeight) && BlitVideoProcessor(texture, slice);
		if(!upscaled)
		{
			// Do not try again on every frame; the classic filter takes over.
			vsrFailed_ = true;
			spatial = "lanczos";
			effectiveUpscaler_ = spatial;
			if(!wantSourceRgb)
			{
				EndGpuTimer();
				return; // the next frame goes through the shader path
			}
		}
	}
	else if(spatial == "vsr_sdk")
	{
		const RECT inputRect{ 0, 0, width, height };
		const RECT outputRect{ 0, 0, outWidth, outHeight };
		upscaled = rtx_.Upscale(rgb_.texture.get(), inputRect, scaled_.texture.get(), outputRect, config.vsrQuality);
		if(!upscaled)
		{
			// The classic filter takes over, for this picture and the following ones.
			vsrSdkFailed_ = true;
			spatial = "lanczos";
		}
	}
	if(!upscaled)
	{
		ShaderParams scale = params;
		scale.srcSize[0] = static_cast<float>(width);
		scale.srcSize[1] = static_cast<float>(height);
		scale.srcSize[2] = 1.0f / width;
		scale.srcSize[3] = 1.0f / height;
		scale.dstSize[0] = static_cast<float>(outWidth);
		scale.dstSize[1] = static_cast<float>(outHeight);
		scale.dstSize[2] = 1.0f / outWidth;
		scale.dstSize[3] = 1.0f / outHeight;
		scale.dir[2] = 0.8f; // anti-ringing

		if(spatial == "nearest")
			RunPass(psNearest_.get(), rgb_.resource.get(), nullptr, scaled_.view.get(), outWidth, outHeight, scale);
		else if(spatial == "bicubic")
			RunPass(psBicubic_.get(), rgb_.resource.get(), nullptr, scaled_.view.get(), outWidth, outHeight, scale);
		else if((spatial == "lanczos" || spatial == "sharp") && EnsureTarget(temp_, outWidth, height, false, workFormat_))
		{
			// Horizontal, then vertical.
			scale.dir[0] = 1.0f;
			scale.dir[1] = 0.0f;
			RunPass(psLanczos_.get(), rgb_.resource.get(), nullptr, temp_.view.get(), outWidth, height, scale);
			ShaderParams vertical = scale;
			vertical.srcSize[0] = static_cast<float>(outWidth);
			vertical.srcSize[2] = 1.0f / outWidth;
			vertical.dir[0] = 0.0f;
			vertical.dir[1] = 1.0f;
			RunPass(psLanczos_.get(), temp_.resource.get(), nullptr, scaled_.view.get(), outWidth, outHeight, vertical);
		}
		else
			RunPass(psBilinear_.get(), rgb_.resource.get(), nullptr, scaled_.view.get(), outWidth, outHeight, scale);
	}
	if(follows && method == "dlss" && ngxBusy)
		upscalerStill_ = spatial; // (DLSS itself sits these pictures out)
	else if(follows)
	{
		// (a method that failed just above has already given way: `spatial` is what was drawn)
		if(RunTemporalPass(config, method, width, height, outWidth, outHeight, frame->pts))
			upscalerStill_ = spatial;
		else
		{
			technologyFailed();
			method = spatial;
			effectiveUpscaler_ = method;
			upscalerStill_.clear();
		}
	}
	else
	{
		// (while it waits for the window's size, the technology is still the method; so is
		// DLSS 5, whatever enlarged what it made)
		if(!waitsForSize && method != "dlss5" && !ngxBusy)
		{
			method = spatial;
			effectiveUpscaler_ = method;
		}
		upscalerStill_ = method == "dlss5" ? spatial : std::string();
		// (what the pass after the enlargement kept for itself, and what holds it to the picture)
		if(!temporalNow)
			temporal_ = held_ = plainStage_ = stirred_[0] = stirred_[1] = {};
		temporalMotion_ = {};
	}

	// ---- RTX Video HDR: the upscaled SDR picture becomes an HDR10 one
	if(hdrMade)
	{
		int peak = config.rtxHdrPeakNits > 0 ? config.rtxHdrPeakNits : config.displayPeakNits;
		if(peak <= 0)
			peak = 1000;
		const bool made = EnsureTarget(hdr_, outWidth, outHeight, true, kWideFormat)
				&& rtx_.ToHdr(scaled_.texture.get(), hdr_.texture.get(), outWidth, outHeight, config.rtxHdrContrast, config.rtxHdrSaturation,
						config.rtxHdrMiddleGray, peak);
		if(!made)
		{
			// Not again during this stream. This picture is given up: the next one
			// is drawn as an ordinary SDR picture again.
			rtxHdrFailed_ = true;
			hdrFailedNotice_ = true;
			rtx_.ReleaseHdr();
			EndGpuTimer();
			LogWarn("render", "RTX Video HDR could not run; the picture stays in SDR");
			return;
		}
	}
	else if(hdr_.texture)
	{
		// Switched off: give the network and its picture back.
		rtx_.ReleaseHdr();
		hdr_ = {};
	}
	EndGpuTimer();
	haveScaled_ = true;
	lastDestRect_ = dest;
	// What the final pass shows.
	Target &shown = useNativeRgb ? rgb_ : (hdrMade ? hdr_ : scaled_);
	// Level of SDR white inside an HDR10 picture: what Windows uses for the rest
	// of the screen, so that an SDR picture next to it looks the same.
	const float sdrWhiteNits = config.displaySdrWhiteNits > 0 ? static_cast<float>(config.displaySdrWhiteNits) : kSdrWhiteNits;

	// ---- what the final pass does for every picture shown
	const bool bars = dest.left > 0 || dest.top > 0 || dest.right < backWidth_ || dest.bottom < backHeight_;
	ShaderParams last = params;
	last.srcSize[0] = static_cast<float>(outWidth);
	last.srcSize[1] = static_cast<float>(outHeight);
	last.srcSize[2] = 1.0f / outWidth;
	last.srcSize[3] = 1.0f / outHeight;
	last.dstSize[0] = static_cast<float>(shownWidth);
	last.dstSize[1] = static_cast<float>(shownHeight);
	last.dstSize[2] = 1.0f / shownWidth;
	last.dstSize[3] = 1.0f / shownHeight;
	last.adjust[0] = static_cast<float>(config.brightness) / 50.0f * 0.25f;
	last.adjust[1] = 1.0f + static_cast<float>(config.contrast) / 50.0f * 0.5f;
	last.adjust[2] = 0.0f;
	last.adjust[3] = std::pow(2.0f, -static_cast<float>(config.gamma) / 50.0f);
	// (an HDR10 picture: the adjustments apply to its PQ values, which follow
	// the eye much like the gamma-coded values of an SDR picture do)
	ColorMatrix(config, hdrOut, last.yuvRow0, last.yuvRow1, last.yuvRow2);
	// Gradient smoothing: the threshold is a little under one step of an 8-bit
	// picture for "light", the reach is given in pixels of the stream. The
	// grain is about one step of what the display receives.
	std::memset(last.yuvOffset, 0, sizeof(last.yuvOffset));
	if(config.deband != "off" && !config.deband.empty())
	{
		const bool strong = config.deband == "strong";
		const float reach = static_cast<float>(outHeight) / static_cast<float>(height);
		last.yuvOffset[0] = config.deband == "light" ? 0.0035f : strong ? 0.0090f : 0.0055f;
		last.yuvOffset[1] = (strong ? 20.0f : 14.0f) * std::max(reach, 1.0f);
		last.yuvOffset[2] = (strong ? 1.5f : 1.0f) / (wideOut ? 1023.0f : 255.0f);
	}
	// The comparison side is the stream's own picture: SDR, while RTX Video HDR
	// makes the other side HDR.
	last.dir[0] = hdrMade ? 1.0f : 0.0f;
	last.dir[1] = hdrOut ? sdrWhiteNits : 0.0f;
	last.dir[2] = 0.0f;
	last.dir[3] = kSdrWhiteNits;
	float sharpen = static_cast<float>(std::clamp(config.sharpen, 0, 100)) / 100.0f;
	if(method == "sharp")
		sharpen = std::max(sharpen, 0.5f);
	last.misc[0] = sharpen;
	last.misc[1] = !config.compare ? -1.0f : stillShown_ ? std::clamp(config.compareSplit, 0.0f, 1.0f) : std::clamp(config.compareSplit, 0.02f, 0.98f);
	last.extra[2] = enlarged ? 1.0f : 0.0f;
	last.look[0] = static_cast<float>(std::clamp(config.shadows, -50, 50)) / 50.0f;
	last.look[1] = static_cast<float>(std::clamp(config.highlights, -50, 50)) / 50.0f;
	last.look[2] = static_cast<float>(std::clamp(config.vibrance, -50, 50)) / 50.0f;
	last.look[3] = static_cast<float>(std::clamp(config.clarity, 0, 100)) / 100.0f * 1.2f;
	// (a colour table is made for an ordinary picture: it says nothing of an HDR one)
	const bool tabled = !hdrOut && config.tableStrength > 0 && TableView(config.table) != nullptr;
	last.look2[0] = tabled ? static_cast<float>(std::clamp(config.tableStrength, 0, 100)) / 100.0f : 0.0f;
	last.look2[1] = tabled ? static_cast<float>(config.table->size) : 2.0f;
	last.look2[2] = static_cast<float>(std::clamp(config.grain, 0, 100)) / 100.0f;
	last.look2[3] = stillShown_ ? 1.0f : 0.0f;
	const D3D11_VIEWPORT viewport{ static_cast<float>(dest.left), static_cast<float>(dest.top), static_cast<float>(shownWidth),
		static_cast<float>(shownHeight), 0.0f, 1.0f };
	windowPass_ = WindowPass{ last, viewport, bars, config.compare, true };

	// ---- screenshots
	// An image file holds an ordinary 8-bit SDR picture, whatever the display
	// receives: an HDR10 picture is converted for it. (A ".raw" file, a
	// development aid, takes the values exactly as they go to the display.)
	const auto takeShots = [&](const Target &picture) {
		bool wantOutputShot = false, wantSourceShot = false, wantRaw = false;
		for(const auto &request : shots)
		{
			wantOutputShot = wantOutputShot || !request.source;
			wantSourceShot = wantSourceShot || request.source;
			wantRaw = wantRaw || (!request.source && IsRawShot(request.file));
		}
		shotReady_ = false;
		shotSourceReady_ = false;
		const DXGI_FORMAT shotFormat = wantRaw && wideOut ? kWideFormat : kNarrowFormat;
		const float toSdr = hdrOut && !wantRaw ? 1.0f : 0.0f;
		if(wantOutputShot && config.shotWindow)
		{
			// Development aid: the very pass that went to the window, into a picture of its size.
			if(EnsureTarget(shot_, Even(backWidth_), Even(backHeight_), false, shotFormat))
			{
				const float black[4] = { 0, 0, 0, 1 };
				context->ClearRenderTargetView(shot_.view.get(), black);
				ShaderParams shot = last;
				shot.adjust[2] = toSdr;
				DrawFinal(picture, config.compare ? Received() : nullptr, shot_.view.get(), shot_.width, shot_.height, shot, &viewport);
				shotReady_ = true;
			}
		}
		else if(wantOutputShot && EnsureTarget(shot_, outWidth, outHeight, false, shotFormat))
		{
			// The same final pass, at the picture's own size, whole (no zoom) and
			// without the comparison split.
			ShaderParams shot = last;
			shot.dstSize[0] = static_cast<float>(outWidth);
			shot.dstSize[1] = static_cast<float>(outHeight);
			shot.dstSize[2] = 1.0f / outWidth;
			shot.dstSize[3] = 1.0f / outHeight;
			shot.adjust[2] = toSdr;
			shot.extra[2] = 0.0f;
			shot.misc[1] = -1.0f;
			DrawFinal(picture, nullptr, shot_.view.get(), outWidth, outHeight, shot, nullptr);
			shotReady_ = true;
		}
		if(wantSourceShot && rgb_.texture && EnsureTarget(shotSource_, width, height, false, kNarrowFormat))
		{
			// The stream's own picture, untouched but for what an image file needs.
			ShaderParams plain{};
			plain.srcSize[0] = plain.dstSize[0] = static_cast<float>(width);
			plain.srcSize[1] = plain.dstSize[1] = static_cast<float>(height);
			plain.srcSize[2] = plain.dstSize[2] = 1.0f / width;
			plain.srcSize[3] = plain.dstSize[3] = 1.0f / height;
			plain.yuvRow0[0] = plain.yuvRow1[1] = plain.yuvRow2[2] = 1.0f;
			plain.adjust[1] = 1.0f;
			plain.adjust[2] = hdrPass ? 1.0f : 0.0f;
			plain.adjust[3] = 1.0f;
			plain.misc[1] = -1.0f;
			plain.dir[3] = kSdrWhiteNits;
			RunPass(psFinal_.get(), Received(), nullptr, shotSource_.view.get(), width, height, plain);
			shotSourceReady_ = true;
		}
		HandleScreenshot(shots);
	};
	// Development aid: every picture shown for the pictures of a series, each in
	// its own file (the picture's number is the one the test playback gave it).
	const int64_t seriesStep = std::max(config.shotSeriesStep, 1);
	const int64_t seriesOffset = frame->pts >= 0 ? frame->pts - config.shotSeriesFirst : -1;
	const bool series = !config.shotSeriesDir.empty() && config.shotSeriesCount > 0 && frame->pts >= 0 && seriesOffset >= 0 && seriesOffset % seriesStep == 0
			&& seriesOffset / seriesStep < config.shotSeriesCount;
	const auto seriesShot = [&](const Target &picture, int phase, int pictures, int pace) {
		wchar_t name[96];
		swprintf_s(name, L"p%05lld_j%d_n%d_r%d.raw", static_cast<long long>(frame->pts), phase, pictures, pace);
		shots.push_back(ScreenshotRequest{ std::filesystem::path(config.shotSeriesDir) / name, false, nullptr });
		takeShots(picture);
	};

	if(generate && !frameGen_.Ready() && !frameGen_.Init(device_->Device(), context))
	{
		fgFailed_ = true;
		generate = false;
		StopRefreshes();
		LogWarn("render", "Frame generation could not start on this graphics card");
	}
	int64_t drawEnd = 0;
	double generatedMs = 0.0; // what the generation takes the graphics card, per picture of the stream
	if(generate)
	{
		// ---- frame generation: this picture and the one before are what is gone from
		PollGpu(fgMotionTimer_);
		// The picture changed its coding (HDR10 <-> SDR: the display's HDR mode or RTX
		// Video HDR was switched): the one before can neither be compared with it nor
		// blended into it, even when both are held in the same format. After a pause (a
		// stream that stalled, a window that was hidden) what arrives no longer follows
		// from the picture kept either: the generator starts anew, whoever estimates the
		// motion (an upscaler that does it for both resets the motion alone, and what the
		// generator knew of the HUD would outlive the pause).
		const int64_t turnUs = NowUs();
		if((fgTurnUs_ != 0 && turnUs - fgTurnUs_ > 250000) || (fgHavePrevious_ && fgPreviousHdr_ != hdrOut))
		{
			if(!motionThisFrame_)
				motion_.Reset();
			frameGen_.Reset();
			fgHavePrevious_ = false;
		}
		fgTurnUs_ = turnUs;
		const bool pair = fgHavePrevious_ && fgPrevious_.texture && fgPrevious_.width == outWidth && fgPrevious_.height == outHeight && fgPrevious_.format == shown.format
				&& EnsureTarget(fgPicture_, outWidth, outHeight, false, shown.format);
		// What makes the pictures between the two: NVIDIA's network when it was chosen and
		// is ready (it takes a moment to load, and Distalink's own does it meanwhile).
		const bool networkThere = WantNetwork(config, shown);
		bool network = networkThere && pair;
		const double gapUs = streamUs * static_cast<double>(std::max<int64_t>(1, index - fgNewest_));
		const double displayUs = 1.0e6 / (config.displayHz > 0 ? config.displayHz : 60);
		if(pair)
			pairPace_.Add(static_cast<int>(std::clamp<int64_t>(index - fgNewest_, 1, 100)), timeline_.GapInUse(), turnUs);
		PairTimes times;
		times.gapUs = gapUs;
		times.nearUs = streamUs * pairPace_.Near();
		times.even = pairPace_.Even();
		times.shownUs = (fgPeriodUs_ > 0.0 ? fgPeriodUs_ : displayUs) * RefreshStep(config, streamUs);
		if(network)
		{
			vfgPictures_ = times.Between(gapUs);
			PlanNetwork(config, times);
			network = ReadyPair(shown, hdrMade ? nullptr : &rgb_, vfgFollows_);
		}
		// Distalink's own generator, which alone can go past the newest picture, and whose motion
		// tells where in the two real ones to look for what the network made: left out when neither
		// is needed.
		// (timed as one: the motion, unless an upscaler already had it estimated, and what
		// is worked out from it once for all the pictures to come)
		BeginGpu(fgMotionTimer_);
		if(PassTimer *timer = PassTimer::Get(device_->Device(), context))
			timer->Begin();
		// (what is made small, and finished: with the networks, all that goes with them)
		ownReady_ = false;
		finishing_ = network ? vfgDetail_ : !networkThere && config.debugView.empty() && ReadyOwnPair(shown, hdrMade ? nullptr : &rgb_, pair, times);
		ownFollows_ = ownReady_;
		if(!motionThisFrame_ && (!network || vfgDetail_ || config.frameGenBridge || config.frameGenCarry > 0.0))
		{
			lastMotionUs_ = turnUs;
			MotionEstimator::Result estimate;
			// (Distalink's own pictures: from the one they are made from, the motion of what is behind the
			// texts and the bars being the one wanted, not theirs; as it is for those made at once, which
			// have them. Always at that size, as long as that is the rule: the estimate starts anew
			// whenever the size of what it is given changes.)
			const bool reduced = ownReady_;
			// (RTX Video HDR: the one is HDR10, the other is not)
			if(hdrMade && reduced != motionReduced_)
				motion_.Reset();
			motionReduced_ = reduced;
			ID3D11ShaderResourceView *from = !reduced ? rgb_.resource.get() : finishing_ && screenOff_ ? guide_.CurrentView() : pairCurrent_.resource.get();
			const int fromWidth = reduced ? pairCurrent_.width : width, fromHeight = reduced ? pairCurrent_.height : height;
			if((motion_.Ready() || motion_.Init(device_->Device(), context)) && rgb_.resource && motion_.Estimate(from, fromWidth, fromHeight, estimate, true))
			{
				motionThisFrame_ = true;
				LoadExactMotion(frame->pts);
				if(series)
					SaveMotion(config.shotSeriesDir, frame->pts);
			}
			lastMotionPts_ = frame->pts;
		}
		else if(!motionThisFrame_)
			motion_.Reset(); // (the next one would be from this picture's place to one seen long before it)
		if(network)
		{
			screenOff_ = false;
			if(vfgDetail_ && motionThisFrame_)
				TakeScreenOff(vfgFollows_, gapUs);
		}
		if(motionThisFrame_)
			motionGapUs_ = gapUs;
		fgOwnMotion_ = pair && motionThisFrame_
				&& (finishing_ ? frameGen_.Begin(motion_.LastField(), screenOff_ ? guide_.BeforeView() : pairBefore_.resource.get(), screenOff_ ? guide_.CurrentView() : pairCurrent_.resource.get(),
									   pairCurrent_.width, pairCurrent_.height)
							   : frameGen_.Begin(motion_.LastField(), fgPrevious_.resource.get(), shown.resource.get(), outWidth, outHeight));
		if(PassTimer *timer = PassTimer::Get(device_->Device(), context))
			timer->End();
		EndGpu(fgMotionTimer_);
		if(fgOwnMotion_)
			vfgMotionMs_ = sharedMotionMs_ + fgMotionTimer_.ms;
		else if(network)
			screenOff_ = false; // (nothing to lay it back with)
		// (the network after that work was sent: it begins once the card has done it, and holds
		// this thread while it makes the picture half-way)
		context->Flush();
		vfgInUse_ = network && GiveNetworkPair(vfgFollows_, d3d);
		vfgFollows_ = vfgInUse_;
		const bool generating = vfgInUse_ || fgOwnMotion_;
		if(generating && std::exchange(madeByNetwork_, vfgInUse_) != vfgInUse_)
		{
			// (one of the network's and one of Distalink's own do not take the same)
			fgPictureTimer_.Forget();
			fgFinishedTimer_.Forget();
		}
		frameGen_.SetDebugView(config.debugView == "fg:vectors" ? 1 : config.debugView == "fg:sides" ? 2 : config.debugView == "fg:fixed" ? 3 : 0);

		if(!fgLive_)
		{
			fgBegunUs_ = drawStart;
			StartRefreshes(config, streamUs);
			timeline_.Arrived(index, static_cast<double>(lastTakenUs_));
		}
		lastShown_ = nullptr; // (see fgShown_)
		PictureBegun(shown, hdrOut, index, lastTakenUs_, generating);
		drawEnd = NowUs();
		d3d.unlock();
		ServeRefreshes(NowUs());

		// ---- (screenshots: this picture, or for a test one of those made around it)
		const double shownUs = std::max(1.0, fgPeriodUs_ * RefreshStep(config, streamUs)); // from one picture shown to the next
		const int gap = generating ? static_cast<int>(fgNewest_ - fgBefore_) : 1;
		const int perPicture = std::max(1, static_cast<int>(std::lround(gap * streamUs / shownUs)));
		if(!shots.empty() || series)
		{
			d3d.lock();
			const auto make = [&](float instant) {
				return MakePicture(instant, AskNetwork(instant));
			};
			if(!shots.empty())
			{
				const bool between = config.shotPhase > 0 && config.shotPhase < perPicture && generating;
				takeShots(between && make(static_cast<float>(config.shotPhase) / static_cast<float>(perPicture)) ? fgPicture_ : shown);
			}
			if(series)
			{
				for(int j = 1; j < perPicture && generating; j++)
				{
					if(make(static_cast<float>(j) / static_cast<float>(perPicture)))
						seriesShot(fgPicture_, j, perPicture, gap);
				}
				seriesShot(shown, 0, perPicture, gap);
				for(int j = 1; j < perPicture && fgOwnMotion_ && FrameGenerator::TestBeyond(); j++)
				{
					if(make(1.0f + static_cast<float>(j) / static_cast<float>(perPicture)))
						seriesShot(fgPicture_, perPicture + j, perPicture, gap);
				}
				// (and, with the last one, what the generation costs the graphics card)
				if(seriesOffset / seriesStep == config.shotSeriesCount - 1)
					LogInfo("render", "Frame generation timers: motion {:.2f} ms, one picture {:.2f} ms", fgMotionTimer_.ms, fgPictureMs_);
			}
			d3d.unlock();
		}
		if(generating)
			JudgePace(config, streamUs);
		generatedMs = (sharedMotionMs_ + fgMotionTimer_.ms + std::max(0.0, gap * streamUs / shownUs - 1.0) * MadePictureMs()
				+ (vfgInUse_ && vfgSide_ != Side::Whole ? vfgFinestMs_ : 0.0)) / gap;
	}
	else
	{
		// (nothing to do as a rule: a network that was still being loaded is given back once it is there)
		ReleaseNetworks();
		if(fgPrevious_.texture || frameGen_.Ready())
		{
			// Switched off: give the memory back, the generator's surfaces included, and
			// the motion estimator's unless an upscaler still works from it.
			frameGen_.Release();
			if(!dlssInUse_ && !neuralInUse_ && !moduleInUse_)
			{
				motion_.Release();
				lastMotionUs_ = 0;
			}
			// (the coarser field was for generation that could not keep the pace: an
			// upscaler alone gets the fine one back)
			motion_.SetLight(false);
			fgPrevious_ = {};
			fgPicture_ = {};
			ReleaseNetworkPictures();
			fgHavePrevious_ = false;
			fgTurnUs_ = 0;
		}
		// ---- without it: this picture, as soon as its turn comes
		if(!DrawToWindow(shown))
			return;
		lastShown_ = &shown;
		if(!shots.empty())
			takeShots(shown);
		if(series)
			seriesShot(shown, 0, 1, 1);
		drawEnd = NowUs();
		if(reflexBegun_ && reflexMarkers_)
			reflex_.Marker(PSR_NV_REFLEX_RENDERSUBMIT_END, reflexFrame_);
		if(!ShowPicture(config, frame->pts, entered, dueUs, intervalUs, d3d))
			return;
	}

	if(!stillShown_)
	{
		std::lock_guard keep(device_->Lock());
		if(backdrop_.texture || backdropBefore_.texture)
			ReleaseBackdrop(); // (the stream has its own pictures now)
		KeepOnTheWay();
	}

	// ---- statistics
	const int64_t now = NowUs();
	const double cpuMs = static_cast<double>(drawEnd - drawStart) / 1000.0;
	renderMs_ = renderMs_ <= 0.0 ? cpuMs : renderMs_ * 0.9 + cpuMs * 0.1;
	presented_++;
	fpsWindowFrames_++;
	fpsWindowNews_++;
	if(fpsWindowStartUs_ == 0)
	{
		fpsWindowStartUs_ = now;
		fgWindowFigures_ = timeline_.GetFigures();
	}
	else if(now - fpsWindowStartUs_ >= 1000000)
	{
		CloseFiguresWindow(now);
		const MotionTimeline::Figures figures = timeline_.GetFigures();
		const double refreshes = figures.refreshes > fgWindowFigures_.refreshes ? static_cast<double>(figures.refreshes - fgWindowFigures_.refreshes) : 0.0;
		fgCarried_ = refreshes > 0.0 ? static_cast<double>(figures.beyond - fgWindowFigures_.beyond) / refreshes : 0.0;
		fgFrozen_ = refreshes > 0.0 ? static_cast<double>(figures.frozen - fgWindowFigures_.frozen) / refreshes : 0.0;
		fgWindowFigures_ = figures;
		if(generate)
		{
			// (a refresh with nothing new to show, or one that did not get its picture in time)
			evenness_ = refreshes > 0.0 ? std::max(0.0, 1.0 - fgFrozen_ - static_cast<double>(fgMissed_ - fgWindowMissed_) / refreshes) : -1.0;
			fgWindowMissed_ = fgMissed_;
		}
		else
		{
			const DisplayPacer::Figures shownNow = pacer_.GetFigures();
			uint64_t all = 0, usual = 0, either = 0;
			// (a display that does not show a whole number of refreshes for each picture shows
			// them for one number or the next in turn: that is as even as it can be)
			const double each = streamUs * (config.displayHz > 0 ? config.displayHz : 60) / 1.0e6;
			const bool whole = std::fabs(each - std::round(each)) < 0.05;
			const size_t least = std::min(static_cast<size_t>(each), std::size(shownNow.stayed) - 1);
			for(size_t k = 0; k < std::size(shownNow.stayed); k++)
			{
				const uint64_t stayed = shownNow.stayed[k] >= evenFigures_.stayed[k] ? shownNow.stayed[k] - evenFigures_.stayed[k] : 0;
				all += stayed;
				usual = std::max(usual, stayed);
				if(k == least || k == least + 1)
					either += stayed;
			}
			if(!whole)
				usual = std::max(usual, either);
			evenness_ = all >= 20 ? static_cast<double>(usual) / static_cast<double>(all) : -1.0;
			evenFigures_ = shownNow;
		}
	}
	// (for NVIDIA Reflex's watch: the card's own work on a picture of the stream
	// against the time the stream gives it)
	reflexCardBusy_ = ReflexWatch::CardBusy((upscaleGpuMs_ + generatedMs) * 1000.0, intervalUs);
	upscalerActive_ = !(method == "vsr_driver" && vsrJudgedInactive_) && !neuralWaits_;

	double jitterUs;
	{
		std::lock_guard lock(queueMutex_);
		jitterUs = arrivals_.JitterUs();
	}
	std::lock_guard lock(stateMutex_);
	stats_.fps = fps_;
	stats_.displayFps = displayFps_ > 0 ? displayFps_ : fps_;
	stats_.frameGen = generate && fgPeriodUs_ > 0.0 ? streamUs / (fgPeriodUs_ * RefreshStep(config, streamUs)) : 1.0;
	stats_.frameGenDelayMs = generate ? timeline_.CostUs() / 1000.0 + fgMotionTimer_.ms + MadePictureMs() + (vfgInUse_ && vfgSide_ != Side::Whole ? vfgFinestMs_ : 0.0) : 0.0;
	stats_.frameGenGpuMs = generatedMs;
	stats_.frameGenCarried = generate ? fgCarried_ : 0.0;
	stats_.frameGenFrozen = generate ? fgFrozen_ : 0.0;
	stats_.frameGenEngine = !generate ? "" : vfgInUse_ ? "nvidia" : "distalink";
	stats_.displayDelayMs = displayDelayMs_;
	stats_.evenness = evenness_;
	// (the cadence found, or without one the pictures counted: 45 or so per second)
	stats_.gameFps = !generate ? 0.0 : cadence_.Following() ? 1.0e6 / (streamUs * cadence_.Ratio()) : gameFps_ < fps_ * 0.95 ? gameFps_ : 0.0;
	stats_.renderMs = renderMs_;
	stats_.upscaleMs = upscaleGpuMs_ - sharedMotionMs_;
	stats_.pacingDelayMs = jitterUs / 1000.0;
	stats_.framesPresented = presented_;
	stats_.picturesShown = shownPictures_;
	stats_.refreshesMissed = fgMissed_;
	stats_.sourceWidth = frame->width;
	stats_.sourceHeight = frame->height;
	stats_.outputWidth = outWidth;
	stats_.outputHeight = outHeight;
	stats_.sourceHdr = sourceHdr_;
	stats_.outputHdr = hdrOut;
	stats_.outputBits = wideOut ? 10 : 8;
	stats_.rtxHdr = hdrMade;
	stats_.upscaler = method;
	stats_.upscalerModel = method == "dlss" || method == "fsr" || method == "xess" ? upscalerModel_ : std::string();
	stats_.upscalerStill = method == "dlss" || method == "dlss5" || method == "fsr" || method == "xess" ? upscalerStill_ : std::string();
	stats_.upscalerActive = upscalerActive_;
	stats_.reflex = reflexFlags_ != 0;
}

/// Without frame generation: the picture just drawn into the window's next buffer goes to the
/// display. In step with it, at a refresh chosen for this picture (see DisplayPacer): the
/// graphics card starts on it now, and says when it has finished. The device is let go
/// meanwhile. false: this thread has something else to do (it is being stopped).
bool Renderer::ShowPicture(const RenderConfig &config, int64_t number, int64_t entered, int64_t dueUs, double intervalUs, std::unique_lock<std::recursive_mutex> &d3d)
{
	const bool evenPace = config.pacing != "latency";
	const double measuredUs = intervalUs;
	bool measured;
	{
		std::lock_guard lock(queueMutex_);
		measured = arrivals_.Measured();
	}
	intervalUs = pacer_.Steady(measured ? measuredUs : 0.0, config.streamFps > 0 ? 1.0e6 / config.streamFps : measuredUs);
	const double paceCapUs = evenPace ? std::max(2000.0, intervalUs * 0.75) : 2000.0;
	pacer_.SetReach(PaceOption("reach", DisplayPacer::ReachFor(config.pacing, config.displayHz > 0 ? 1.0e6 / config.displayHz : 0.0, intervalUs)));
	// When this thread is needed for the next picture of the stream: no picture is
	// kept back for a refresh beyond that (see DisplayPacer::Schedule). Nearly a
	// refresh after that picture is due, in fact: a turn that ends late by less
	// costs nothing, the next one has that much to spare when the work fits at all.
	// A whole refresh behind is one to win back: a picture is then shown a refresh
	// sooner, once, instead of every picture after it a refresh later.
	// (and how long after it could have this turn began: the thread was still busy)
	const double turnLateUs = dueUs != 0 ? static_cast<double>(std::max<int64_t>(0, entered - dueUs)) : 0.0;
	const int64_t turnLimitUs = (dueUs != 0 ? dueUs : entered) + static_cast<int64_t>(intervalUs + DisplayPacer::Slack(config.displayHz > 0 ? 1.0e6 / config.displayHz : 0.0));
	// (a display the pacer gave up is given another try after a while; another display, or
	// another mode of the same one, at once)
	const bool anotherDisplay = config.displayHz != std::exchange(paceDisplayHz_, config.displayHz);
	if(anotherDisplay)
	{
		backlog_.Reset();
		paceGaveUps_ = 0;
	}
	if(pacer_.Off() && (anotherDisplay || (paceRetryUs_ != 0 && NowUs() >= paceRetryUs_)))
	{
		paceRetryUs_ = 0;
		RestartPacer(0);
	}
	// (in step with the display, unless the pacer has given it up: pictures then go
	// exactly as they did without it)
	const bool inStep = config.vsync && frameLatencyWaitable_ != nullptr && PaceOption("lock", 1.0) > 0.0;
	const bool refreshPace = inStep && !pacer_.Off();
	// (without a refresh to aim at, V-Sync off or a display that waits for the pictures:
	// even times all the same, unless the shortest delay was asked for)
	const bool freePace = !refreshPace && evenPace && PaceOption("lock", 1.0) > 0.0;
	DisplayPacer::Clock clock;
	if(refreshPace)
		clock = ReadDisplayClock(NowUs(), config.displayHz);
	clock.free = freePace;
	// (a display that shows fewer pictures than come: no refresh to choose for each. The newest
	// is taken when the display has room, and shown as soon as it is ready. Its rate is the one
	// Windows gives for its mode while its clock says nothing.)
	const bool slowDisplay = inStep && pacer_.TooSlow(clock.valid ? clock.periodUs : config.displayHz > 0 ? 1.0e6 / config.displayHz : 0.0, intervalUs);
	// (not without the fence, which tells when a picture is ready. A clock that is missing for a
	// few pictures, as happens when the statistics start again, is not another way of showing
	// pictures: those go as soon as they are ready, and what the pacer knows is kept. Missing
	// for two seconds, it is.)
	const bool paced = (refreshPace || freePace) && !slowDisplay && (clock.free || clock.valid || clockMissing_ < kClockMissingMost) && EnsureDoneFence();
	if(paced)
	{
		ResetEvent(doneEvent_);
		context4_->Signal(doneFence_.get(), ++doneValue_);
		device_->Context()->Flush();
		if(FAILED(doneFence_->SetEventOnCompletion(doneValue_, doneEvent_)))
			SetEvent(doneEvent_);
	}
	// (what the pacer knew is of another way of showing pictures; one that has given
	// this display up stays so until it is given another try: see PacerGaveUp)
	if(paced && paceMode_ != 1)
		RestartPacer(1);
	else if(!paced && paceMode_ != 0 && !pacer_.Off())
		RestartPacer(0);
	d3d.unlock();
	// (a no-op when the room was already waited for, before this picture was taken; the
	// pacer does without: see TakeDueFrame)
	if(!paced)
		WaitForRoom(config);

	DisplayPacer::Plan plan;
	int64_t doneUs = 0;
	if(paced)
	{
		// (the graphics card tells when it has finished: an event, not a loop that asks)
		WaitDone();
		doneUs = NowUs();
		plan = pacer_.Schedule(std::max(doneUs, dueUs), intervalUs, clock, paceCapUs, turnLimitUs, turnLateUs, static_cast<double>(doneUs - entered));
		if(pacer_.TakeGaveUp())
			PacerGaveUp();
		// (to the timer's own accuracy, a few tenths of a millisecond, when the picture
		// goes to the same refresh for a while yet: no need to watch the clock for it)
		if(plan.latestUs - plan.presentAtUs >= 800)
			WaitAbout(plan.presentAtUs);
		else
			WaitUntil(plan.presentAtUs);
		if(!running_)
			return false;
	}
	// (without the pacer nothing makes up for pictures that wait on a display about as fast as the
	// stream: none is let wait)
	newestOnly_ = slowDisplay || (paced ? pacer_.Overloaded() : config.vsync && DisplayPacer::AsFast(config.displayHz > 0 ? 1.0e6 / config.displayHz : 0.0, intervalUs));
	// On a display about as fast as the stream, pictures that came at once wait one behind the
	// other, and all the next ones behind them: one is given up then (see Backlog).
	int inFront = 0;
	if(paced && config.vsync && !occluded_)
	{
		// (the display says that it has taken a picture within a fifth of a millisecond of the
		// refresh that took it, measured: right after a refresh, a little longer before the last
		// word on it, as long as this picture still makes its own. Later than that nothing is to
		// come before the next refresh, and waiting for that one would have it look as if nothing
		// ever waited.)
		const double now = static_cast<double>(NowUs());
		const bool justRefreshed = plan.latchUs > 0.0 && now - (plan.latchUs - clock.periodUs) < 2000.0;
		const double spareMs = (static_cast<double>(plan.latestUs) - now) / 1000.0 - 1.0;
		inFront = InFront(justRefreshed && backlog_.Near() ? static_cast<DWORD>(std::clamp(spareMs, 0.0, 5.0)) : 0);
		if(PaceOption("backlog", 1.0) > 0.0 && backlog_.GiveUp(inFront, now, clock))
		{
			dropped_++;
			if(TraceOn())
				LogInfo("render", "Given up: pictures were piling up in front of the display");
			return false;
		}
	}
	TracePresentation(number, number, 1.0, lastTakenUs_, plan.latchUs);
	Present(true);
	shownPictures_++;
	shownWindowPictures_++;
	if(paced)
	{
		// (the pacer is told of the presentation: the statistics later say where it went. Not of
		// one that waits behind another: it is shown a refresh later for that reason alone, and
		// would pass for the proof that it was handed over too late.)
		UINT count = 0;
		if(SUCCEEDED(swapChain_->GetLastPresentCount(&count)))
		{
			if(inFront == 0)
				pacer_.Presented(count, lastPresentAskedUs_);
			queuedPictures_[count % std::size(queuedPictures_)] = Queued{ count, 0.0, lastTakenUs_ };
		}
		if(lastPresentUs_ - rhythmReportUs_ > 60000000)
			ReportDisplayRhythm();
	}
	// (development aid: what the driver measured, every five seconds)
	if(reflexFlags_ != 0 && ReflexOptions().log > 0 && lastPresentUs_ - reflexReportUs_ > 5000000)
	{
		d3d.lock();
		ReportReflex();
		d3d.unlock();
	}
	// (development aid: when this picture came in, when the graphics card had done
	// with it, when it was handed to Windows and for which refresh: the times a tool
	// compares with what the screen showed)
	if(TraceOn())
	{
		UINT count = 0;
		swapChain_->GetLastPresentCount(&count);
		// (without the pacer, the display's readings are taken here, for the trace alone)
		if(!paced)
		{
			DXGI_FRAME_STATISTICS statistics{};
			if(SUCCEEDED(swapChain_->GetFrameStatistics(&statistics)))
			{
				traceSyncUs_ = CounterToExactUs(statistics.SyncQPCTime.QuadPart);
				traceSyncCount_ = statistics.SyncRefreshCount;
				tracePresentCount_ = statistics.PresentCount;
				tracePresentRefresh_ = statistics.PresentRefreshCount;
			}
		}
		LogInfo("render",
				"Shown: arrived {} entered {} done {} asked {} returned {} held {} latch {:.0f} vblank {:.0f} period {:.2f} gpu {:.2f} room {:.0f} interval {:.1f} "
				"number {} sync {:.0f} synccount {} told {} toldrefresh {} guard {:.0f} after {:.0f}",
				lastTakenUs_, entered, doneUs, lastPresentAskedUs_, lastPresentUs_, plan.held ? plan.presentAtUs - std::max(doneUs, dueUs) : 0, plan.latchUs,
				clock.refreshUs, clock.periodUs, upscaleGpuMs_, pacer_.GetFigures().roomUs, measuredUs, count, traceSyncUs_, traceSyncCount_, tracePresentCount_,
				tracePresentRefresh_, pacer_.GetFigures().guardUs, pacer_.GetFigures().afterUs);
	}
	return true;
}

std::string Renderer::FsrName() const
{
	std::lock_guard lock(stateMutex_);
	return fsrName_;
}

std::string Renderer::XessName() const
{
	std::lock_guard lock(stateMutex_);
	return xessName_;
}

// ---- DLSS

void Renderer::StopDlss()
{
	rtx_.ReleaseDlss();
	motion_.Reset();
	dlssInUse_ = false;
	lastDlssFrameUs_ = 0;
	upscalerModel_.clear();
	upscalerStill_.clear();
	dlssDepth_.reset();
	dlssDepthWidth_ = dlssDepthHeight_ = 0;
}

// ---- DLSS 5

NeuralRender::State Renderer::RunNeural(const RenderConfig &config, int width, int height, int64_t picture)
{
	const NeuralRender::State state = neural_.Where(config.dlss5Folder);
	if(state != NeuralRender::State::Ready)
		return state;
	// (the motion is the received pictures', estimated before this one is drawn again)
	MotionEstimator::Result motion;
	float frameMs = 0.0f;
	if(!EstimateForUpscaler(width, height, picture, motion, frameMs) || !EnsureTarget(received_, width, height, false, workFormat_))
		return NeuralRender::State::Failed;
	NeuralRender::Frame frame;
	frame.color = rgb_.texture.get();
	frame.motion = motion.texture;
	frame.output = received_.texture.get();
	frame.width = width;
	frame.height = height;
	frame.intensity = static_cast<float>(config.dlss5Intensity) / 100.0f;
	frame.style = config.dlss5Style;
	// (another style: at once, rather than little by little out of the pictures it remembers)
	frame.reset = motion.reset || neuralStyle_ != config.dlss5Style;
	neuralStyle_ = config.dlss5Style;
	if(!neural_.Render(frame))
		return NeuralRender::State::Failed;
	std::swap(rgb_, received_);
	relit_ = true;
	neuralInUse_ = true;
	return state;
}

void Renderer::StopNeural()
{
	neural_.Stop();
	LeaveNeural();
}

void Renderer::LeaveNeural()
{
	neuralWaits_ = false;
	received_ = {};
	relit_ = false;
	if(!neuralInUse_)
		return;
	neuralInUse_ = false;
	motion_.Reset();
	lastDlssFrameUs_ = 0;
	upscalerStill_.clear();
}

std::string Renderer::TakeTechnologyFailedNotice()
{
	std::lock_guard lock(stateMutex_);
	return std::exchange(technologyFailedNotice_, {});
}

std::string Renderer::TakeTemporalSlowNotice()
{
	std::lock_guard lock(stateMutex_);
	return std::exchange(temporalSlowNotice_, {});
}

bool Renderer::TemporalSizeSettled(int outWidth, int outHeight)
{
	const int64_t now = NowUs();
	if(outWidth != temporalWidth_ || outHeight != temporalHeight_)
	{
		temporalWidth_ = outWidth;
		temporalHeight_ = outHeight;
		temporalSizeUs_ = now;
	}
	if(now - temporalSizeUs_ >= kTemporalSettleUs)
		return true;
	temporalWaited_ = true;
	// (the motion is not asked for meanwhile, and what it is estimated from may be
	// shared with frame generation: it is not to be thrown away for this pause)
	if(lastDlssFrameUs_ != 0)
		lastDlssFrameUs_ = now;
	return false;
}

bool Renderer::EnsureDlssDepth(int width, int height)
{
	if(dlssDepth_ && dlssDepthWidth_ == width && dlssDepthHeight_ == height)
		return true;
	dlssDepth_.reset();
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R32_FLOAT;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	wil::com_ptr<ID3D11RenderTargetView> view;
	if(FAILED(device_->Device()->CreateTexture2D(&desc, nullptr, &dlssDepth_))
			|| FAILED(device_->Device()->CreateRenderTargetView(dlssDepth_.get(), nullptr, &view)))
	{
		dlssDepth_.reset();
		return false;
	}
	// A video has no depth: everything sits on one plane.
	const float plane[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
	device_->Context()->ClearRenderTargetView(view.get(), plane);
	dlssDepthWidth_ = width;
	dlssDepthHeight_ = height;
	return true;
}

bool Renderer::RunDlss(const RenderConfig &config, int width, int height, int outWidth, int outHeight, int64_t picture)
{
	MotionEstimator::Result motion;
	float frameMs = 0.0f;
	if(!EstimateForUpscaler(width, height, picture, motion, frameMs))
		return false;
	if(motion.reset && config.motionStats)
		LogInfo("motion", "new scene: the accumulated picture is dropped");

	if(config.motionStats && --motionStatsCountdown_ <= 0)
	{
		motionStatsCountdown_ = 7; // (odd: test clips often alternate between two sub-pixel positions)
		MotionEstimator::Summary summary;
		if(motion_.Summarize(summary))
		{
			LogInfo("motion", "median ({:+.2f}, {:+.2f}) px shared by {:.1f} %, mean ({:+.3f}, {:+.3f}), spread {:.3f}, still {:.1f} %, left {:.4f}",
					summary.medianX, summary.medianY, summary.agree * 100.0, summary.meanX, summary.meanY, summary.spread,
					summary.still * 100.0, summary.residual);
			if(summary.expected)
				LogInfo("motion", "error: mean {:.3f} px, {:.1f} % within 0.1 px, {:.1f} % within 0.25 px, bias ({:+.3f}, {:+.3f})",
						summary.errorMean, summary.within10 * 100.0, summary.within25 * 100.0, summary.biasX, summary.biasY);
		}
	}
	if(config.debugView.rfind("fixed:", 0) == 0)
	{
		// "fixed:<x>,<y>": hand DLSS this motion for every pixel instead of the estimate.
		float x = 0.0f, y = 0.0f;
		sscanf_s(config.debugView.c_str() + 6, "%f,%f", &x, &y);
		motion_.Overwrite(x, y);
	}
	if(config.debugView == "trust")
	{
		motion_.VisualizeTrust(scaled_.view.get(), outWidth, outHeight);
		dlssInUse_ = true;
		return true;
	}
	if(config.debugView.rfind("motion", 0) == 0)
	{
		// "motion" or "motion:<speed shown at full brightness>,<expected x>,<expected y>"
		float full = 16.0f, expectedX = 0.0f, expectedY = 0.0f;
		if(config.debugView.size() > 7)
			sscanf_s(config.debugView.c_str() + 7, "%f,%f,%f", &full, &expectedX, &expectedY);
		motion_.Visualize(scaled_.view.get(), outWidth, outHeight, full, expectedX, expectedY);
		dlssInUse_ = true;
		return true;
	}

	// DLSS is trained for a few enlargements (x1, x1.5, x2, x3). It always runs
	// at one of them, so that resizing the window never rebuilds the network;
	// a classic filter then covers what is left to the exact output size.
	const double ratio = std::max(static_cast<double>(outWidth) / width, static_cast<double>(outHeight) / height);
	int numerator = 1, denominator = 1;
	if(ratio > 2.25 && width * 3 <= 3840 && height * 3 <= 2160)
		numerator = 3;
	else if(ratio > 1.5 + 1e-3)
		numerator = 2;
	else if(ratio > 1.0 + 1e-3)
	{
		numerator = 3;
		denominator = 2;
	}
	const int targetWidth = Even(width * numerator / denominator);
	const int targetHeight = Even(height * numerator / denominator);
	const bool direct = targetWidth == outWidth && targetHeight == outHeight;
	if(!EnsureDlssDepth(width, height) || (!direct && !EnsureTarget(dlssOutput_, targetWidth, targetHeight, true, workFormat_)))
		return false;

	// (Re-sampling the picture at a sub-pixel position that changes every frame,
	// the "jitter" DLSS gets from a game, was tried: it helps a still picture a
	// little and costs more than it brings as soon as something moves.)

	// "auto": model M, the best picture for the least cost on a video (measured).
	char model = 'M';
	if(config.dlssModel == "k")
		model = 'K';
	else if(config.dlssModel == "l")
		model = 'L';
	else if(config.dlssModel == "m")
		model = 'M';

	DlssFrame frame;
	frame.color = rgb_.texture.get();
	frame.motion = motion.texture;
	frame.depth = dlssDepth_.get();
	frame.output = direct ? scaled_.texture.get() : dlssOutput_.texture.get();
	frame.inWidth = width;
	frame.inHeight = height;
	frame.outWidth = targetWidth;
	frame.outHeight = targetHeight;
	frame.model = model;
	frame.reset = motion.reset;
	frame.frameMs = frameMs;
	if(!rtx_.Dlss(frame))
		return false;
	dlssInUse_ = true;
	upscalerModel_ = std::string(1, rtx_.DlssModel());

	if(!direct)
	{
		ShaderParams scale{};
		scale.srcSize[0] = static_cast<float>(targetWidth);
		scale.srcSize[1] = static_cast<float>(targetHeight);
		scale.srcSize[2] = 1.0f / targetWidth;
		scale.srcSize[3] = 1.0f / targetHeight;
		scale.dstSize[0] = static_cast<float>(outWidth);
		scale.dstSize[1] = static_cast<float>(outHeight);
		scale.dstSize[2] = 1.0f / outWidth;
		scale.dstSize[3] = 1.0f / outHeight;
		scale.dir[2] = 0.8f; // anti-ringing
		if(outWidth > targetWidth && EnsureTarget(temp_, outWidth, targetHeight, false, workFormat_))
		{
			// Still larger than what DLSS produced: Lanczos, horizontal then vertical.
			scale.dir[0] = 1.0f;
			scale.dir[1] = 0.0f;
			RunPass(psLanczos_.get(), dlssOutput_.resource.get(), nullptr, temp_.view.get(), outWidth, targetHeight, scale);
			ShaderParams vertical = scale;
			vertical.srcSize[0] = static_cast<float>(outWidth);
			vertical.srcSize[2] = 1.0f / outWidth;
			vertical.dir[0] = 0.0f;
			vertical.dir[1] = 1.0f;
			RunPass(psLanczos_.get(), temp_.resource.get(), nullptr, scaled_.view.get(), outWidth, outHeight, vertical);
		}
		else
			RunPass(psBicubic_.get(), dlssOutput_.resource.get(), nullptr, scaled_.view.get(), outWidth, outHeight, scale);
	}
	return true;
}

bool Renderer::EstimateForUpscaler(int width, int height, int64_t picture, MotionEstimator::Result &motion, float &frameMs)
{
	if(!motion_.Ready() && !motion_.Init(device_->Device(), device_->Context()))
		return false;
	// After a pause, what arrives no longer follows from the last picture shown.
	const int64_t now = NowUs();
	frameMs = 0.0f;
	if(lastDlssFrameUs_ != 0)
	{
		frameMs = static_cast<float>(now - lastDlssFrameUs_) / 1000.0f;
		if(frameMs > 250.0f)
		{
			motion_.Reset();
			frameMs = 0.0f;
		}
	}
	lastDlssFrameUs_ = now;
	// (both sides of the motion when frame generation builds on this estimate too:
	// four times the work, which is frame generation's, not the upscaler's)
	if(motionBothSides_)
		BeginGpu(sharedMotionTimer_);
	const bool estimated = motion_.Estimate(rgb_.resource.get(), width, height, motion, motionBothSides_);
	if(motionBothSides_)
		EndGpu(sharedMotionTimer_);
	if(!estimated)
		return false;
	motionThisFrame_ = true;
	lastMotionUs_ = now;
	// (development aid: the exact motion of a test scene instead of the estimate.
	// When frame generation runs too, it does this itself and keeps the count.)
	if(!OracleDir().empty() && picture >= 0 && !motionBothSides_)
	{
		LoadExactMotion(picture);
		motion_.Refresh();
		lastMotionPts_ = picture;
	}
	return true;
}

void Renderer::StopModuleUpscaler()
{
	// (the module goes with its upscaler: it is only kept while a stream uses it)
	upscalers_.Shutdown();
	if(!moduleInUse_)
		return;
	motion_.Reset();
	moduleInUse_ = false;
	lastDlssFrameUs_ = 0;
	upscalerModel_.clear();
}

bool Renderer::StartModule()
{
	return upscalers_.Ready() || upscalers_.Init(device_->Device(), device_->Context());
}

bool Renderer::RunModuleUpscaler(const RenderConfig &config, const std::string &method, int width, int height, int outWidth, int outHeight,
		int64_t picture)
{
	if(!StartModule())
		return false;
	MotionEstimator::Result motion;
	float frameMs = 0.0f;
	if(!EstimateForUpscaler(width, height, picture, motion, frameMs))
		return false;
	const Upscalers::Technology technology = method == "fsr" ? Upscalers::Fsr : method == "xess" ? Upscalers::Xess : Upscalers::Copy;
	UpscalerFrame frame;
	frame.technology = technology;
	frame.color = rgb_.texture.get();
	frame.motion = motion.texture;
	frame.output = scaled_.texture.get();
	frame.inWidth = width;
	frame.inHeight = height;
	frame.outWidth = outWidth;
	frame.outHeight = outHeight;
	// (what was shown while it waited for the window's size is not what it remembers)
	frame.reset = motion.reset || temporalWaited_;
	temporalWaited_ = false;
	frame.frameMs = frameMs;
	frame.generation = config.fsrVersion == "3" ? 3 : 0;
	if(!upscalers_.Upscale(frame))
		return false;
	moduleInUse_ = true;
	upscalerModel_ = upscalers_.Name(technology);
	return true;
}

bool Renderer::RunTemporalPass(const RenderConfig &config, const std::string &method, int width, int height, int outWidth, int outHeight,
		int64_t picture)
{
	// A window being resized: the technology would be rebuilt at every size it goes
	// through (half a second each for some). It waits until the size has settled;
	// the enlarged picture is shown as it is meanwhile.
	if(!TemporalSizeSettled(outWidth, outHeight))
		return true;

	MotionEstimator::Result motion;
	float frameMs = 0.0f;
	if(!EstimateForUpscaler(width, height, picture, motion, frameMs))
		return false;
	// The motion was estimated on the stream's picture: brought to the size of the
	// enlarged one (its vectors keep their length: the technology is told the scale).
	// (made like scaled_, which it changes places with below: neither is then made
	// again for the next picture)
	if(!EnsureTarget(temporal_, outWidth, outHeight, scaled_.unorderedAccess, workFormat_)
			|| !EnsureTarget(temporalMotion_, outWidth, outHeight, false, DXGI_FORMAT_R16G16_FLOAT))
		return false;
	ShaderParams copy{};
	copy.srcSize[0] = static_cast<float>(width);
	copy.srcSize[1] = static_cast<float>(height);
	copy.srcSize[2] = 1.0f / width;
	copy.srcSize[3] = 1.0f / height;
	copy.dstSize[0] = static_cast<float>(outWidth);
	copy.dstSize[1] = static_cast<float>(outHeight);
	copy.dstSize[2] = 1.0f / outWidth;
	copy.dstSize[3] = 1.0f / outHeight;
	RunPass(psBilinear_.get(), motion.view, nullptr, temporalMotion_.view.get(), outWidth, outHeight, copy);
	const float scaleX = static_cast<float>(outWidth) / static_cast<float>(width);
	const float scaleY = static_cast<float>(outHeight) / static_cast<float>(height);
	// (what was shown while it waited is not what it remembers)
	const bool reset = motion.reset || temporalWaited_;
	temporalWaited_ = false;

	if(method == "dlss")
	{
		if(!EnsureDlssDepth(outWidth, outHeight))
			return false;
		// "auto": model M, the best picture for the least cost on a video (measured).
		char model = 'M';
		if(config.dlssModel == "k")
			model = 'K';
		else if(config.dlssModel == "l")
			model = 'L';
		DlssFrame frame;
		frame.color = scaled_.texture.get();
		frame.motion = temporalMotion_.texture.get();
		frame.depth = dlssDepth_.get();
		frame.output = temporal_.texture.get();
		frame.inWidth = frame.outWidth = outWidth;
		frame.inHeight = frame.outHeight = outHeight;
		frame.model = model;
		frame.reset = reset;
		frame.frameMs = frameMs;
		frame.motionScaleX = scaleX;
		frame.motionScaleY = scaleY;
		if(!rtx_.Dlss(frame))
			return false;
		dlssInUse_ = true;
		upscalerModel_ = std::string(1, rtx_.DlssModel());
	}
	else
	{
		const Upscalers::Technology technology = method == "fsr" ? Upscalers::Fsr : Upscalers::Xess;
		UpscalerFrame frame;
		frame.technology = technology;
		frame.color = scaled_.texture.get();
		frame.motion = temporalMotion_.texture.get();
		frame.output = temporal_.texture.get();
		frame.inWidth = frame.outWidth = outWidth;
		frame.inHeight = frame.outHeight = outHeight;
		frame.reset = reset;
		frame.frameMs = frameMs;
		frame.generation = config.fsrVersion == "3" ? 3 : 0;
		frame.motionScaleX = scaleX;
		frame.motionScaleY = scaleY;
		if(!StartModule() || !upscalers_.Upscale(frame))
			return false;
		moduleInUse_ = true;
		upscalerModel_ = upscalers_.Name(technology);
	}
	// What the technology wrote is the picture from here on, held to the one it was given.
	std::swap(scaled_, temporal_);
	HoldToPicture(temporal_);
	return true;
}

/// scaled_, which DLSS, FSR or XeSS made from several pictures, held to the picture of now (the
/// same size): see PSHold. Left as it is when there is no memory for it.
void Renderer::HoldToPicture(const Target &now)
{
	// ---- where something moves, or did a moment ago
	const int across = std::max(1, rgb_.width / 4), down = std::max(1, rgb_.height / 4);
	const bool anew = stirred_[0].width != across || stirred_[0].height != down;
	if(!EnsureTarget(held_, scaled_.width, scaled_.height, scaled_.unorderedAccess, scaled_.format) || !EnsureTarget(stirred_[0], across, down, false, DXGI_FORMAT_R8_UNORM)
			|| !EnsureTarget(stirred_[1], across, down, false, DXGI_FORMAT_R8_UNORM))
		return;
	if(anew)
	{
		const float nothing[4] = {};
		device_->Context()->ClearRenderTargetView(stirred_[0].view.get(), nothing);
		device_->Context()->ClearRenderTargetView(stirred_[1].view.get(), nothing);
	}
	{
		ShaderParams stir{};
		stir.dstSize[0] = static_cast<float>(across);
		stir.dstSize[1] = static_cast<float>(down);
		stir.dstSize[2] = 1.0f / stir.dstSize[0];
		stir.dstSize[3] = 1.0f / stir.dstSize[1];
		const Target &before = stirred_[stirredNow_];
		stirredNow_ ^= 1;
		RunPass(psStir_.get(), motion_.LastMotion(), before.resource.get(), stirred_[stirredNow_].view.get(), across, down, stir);
	}
	ShaderParams params{};
	params.srcSize[0] = params.dstSize[0] = static_cast<float>(scaled_.width);
	params.srcSize[1] = params.dstSize[1] = static_cast<float>(scaled_.height);
	params.srcSize[2] = params.dstSize[2] = 1.0f / static_cast<float>(scaled_.width);
	params.srcSize[3] = params.dstSize[3] = 1.0f / static_cast<float>(scaled_.height);
	// (measured on a walk whose every picture is known: what they left wrong goes from 0.2 to 0.02 %
	// of the picture, the detail they lost comes back, and a still picture stays as steady)
	params.extra[0] = 0.02f;
	params.extra[1] = 0.15f;
	params.extra[2] = 0.95f;
	params.extra[3] = 0.35f;
	RunPass(psHold_.get(), scaled_.resource.get(), now.resource.get(), held_.view.get(), held_.width, held_.height, params, nullptr, false, stirred_[stirredNow_].resource.get());
	std::swap(scaled_, held_);
}

/// The stream's picture brought to the size shown by the Lanczos filter, for nothing but to say
/// what is there (see HoldToPicture).
bool Renderer::EnlargePlain(int width, int height, Target &to)
{
	if(!EnsureTarget(to, scaled_.width, scaled_.height, scaled_.unorderedAccess, scaled_.format) || !EnsureTarget(plainStage_, scaled_.width, height, false, workFormat_))
		return false;
	ShaderParams scale{};
	scale.srcSize[0] = static_cast<float>(width);
	scale.srcSize[1] = static_cast<float>(height);
	scale.dstSize[0] = static_cast<float>(scaled_.width);
	scale.dstSize[1] = static_cast<float>(scaled_.height);
	for(int i = 0; i < 2; i++)
	{
		scale.srcSize[i + 2] = 1.0f / scale.srcSize[i];
		scale.dstSize[i + 2] = 1.0f / scale.dstSize[i];
	}
	scale.dir[0] = 1.0f;
	scale.dir[2] = 0.8f; // anti-ringing
	RunPass(psLanczos_.get(), rgb_.resource.get(), nullptr, plainStage_.view.get(), scaled_.width, height, scale);
	scale.srcSize[0] = scale.dstSize[0];
	scale.srcSize[2] = scale.dstSize[2];
	scale.dir[0] = 0.0f;
	scale.dir[1] = 1.0f;
	RunPass(psLanczos_.get(), plainStage_.resource.get(), nullptr, to.view.get(), scaled_.width, scaled_.height, scale);
	return true;
}

} // namespace psr
