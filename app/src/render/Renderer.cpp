#include "render/Renderer.h"

#include "app/MainThread.h"
#include "render/D3DDevice.h"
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
/// Pictures over which the arrival cadence is averaged (about half a second).
constexpr size_t kCadenceWindow = 33;
constexpr int kMaxOutputWidth = 7680;
constexpr int kMaxOutputHeight = 4320;

/// The picture's two precisions, both 32 bits per pixel: 8 bits per colour, or
/// 10 (four times finer steps, what an HDR10 picture needs and what spares an
/// SDR one a rounding after each stage).
constexpr DXGI_FORMAT kNarrowFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr DXGI_FORMAT kWideFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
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

/// "Automatic" with the lowest-latency pacing: the filter that gives a sharp
/// picture for next to nothing. Measured from 1080p to 4K on an RTX 5080, per
/// picture: 0.11 ms of graphics card for Lanczos, against 0.04 ms for the
/// bilinear filter (visibly softer: it was the choice here before) and 3.4 ms
/// for RTX Video Super Resolution, which "Automatic" keeps for the other
/// pacings. Whoever wants the AI upscalers with this pacing chooses them by name.
std::string_view RequestedUpscaler(const RenderConfig &config)
{
	// (development aid, --debug-view d3d12copy: the picture through the Direct3D 12
	// module and back, unchanged, to check the path FSR and XeSS take)
	if(config.debugView == "d3d12copy")
		return "d3d12copy";
	if(config.upscaler == "auto" && config.pacing == "latency")
		return "lanczos";
	return config.upscaler;
}

/// Development aid (DISTALINK_CADENCE=log): the display thread says in the log
/// what it takes each picture for, and which presentations held it for long.
bool TraceOn()
{
	static const bool on = [] {
		char text[16];
		size_t length = 0;
		return getenv_s(&length, text, sizeof(text), "DISTALINK_CADENCE") == 0 && length > 0 && std::string_view(text) == "log";
	}();
	return on;
}

/// Development aid (DISTALINK_PACE="name=value;name=value"): another tuning of the
/// display pacing for a test run.
double PaceOption(std::string_view name, double fallback)
{
	static const std::string text = [] {
		char buffer[256];
		size_t length = 0;
		if(getenv_s(&length, buffer, sizeof(buffer), "DISTALINK_PACE") != 0 || length == 0)
			return std::string();
		return std::string(buffer);
	}();
	size_t at = 0;
	while(at < text.size())
	{
		size_t end = text.find(';', at);
		if(end == std::string::npos)
			end = text.size();
		const std::string_view item(text.data() + at, end - at);
		const size_t equals = item.find('=');
		if(equals != std::string_view::npos && item.substr(0, equals) == name)
			return std::atof(std::string(item.substr(equals + 1)).c_str());
		at = end + 1;
	}
	return fallback;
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

/// A reading of the system's performance counter, in microseconds.
int64_t CounterToUs(int64_t counter)
{
	static LARGE_INTEGER frequency = [] {
		LARGE_INTEGER value;
		QueryPerformanceFrequency(&value);
		return value;
	}();
	return (counter / frequency.QuadPart) * 1000000 + (counter % frequency.QuadPart) * 1000000 / frequency.QuadPart;
}

int64_t NowUs()
{
	LARGE_INTEGER counter;
	QueryPerformanceCounter(&counter);
	return CounterToUs(counter.QuadPart);
}

/// The same reading with its fraction of a microsecond (the refreshes of a display
/// are told apart over hundreds of them).
double CounterToExactUs(int64_t counter)
{
	static const double perTick = [] {
		LARGE_INTEGER value;
		QueryPerformanceFrequency(&value);
		return 1.0e6 / static_cast<double>(value.QuadPart);
	}();
	return static_cast<double>(counter) * perTick;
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
	rtxPending_ = device_->Info().Nvidia() && RtxVideo::ModuleInstalled() && !rtxDataDir_.empty();
	rtxRequested_ = false;
	// (FSR and XeSS run on any graphics card: nothing here depends on its maker)
	upscalersPending_ = Upscalers::ModuleInstalled();
	upscalersRequested_ = false;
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
	fpsWindowStartUs_ = 0;
	fpsWindowFrames_ = 0;
	fps_ = 0;
	renderMs_ = 0;
	fgHavePrevious_ = false;
	fgFailed_ = false;
	fgCeiling_ = 6;
	fgLateCycles_ = 0;
	lastMotionUs_ = 0;
	shownWindowPictures_ = 0;
	displayFps_ = 0;
	vsrFailed_ = vsrSdkFailed_ = vsrJudgedInactive_ = false;
	dlssFailed_ = dlssInUse_ = false;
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
	CloseHandle(wakeEvent_);
	frameEvent_ = nullptr;
	wakeEvent_ = nullptr;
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
				|| config.enlargeBefore != config_.enlargeBefore || config.vsrQuality != config_.vsrQuality)
			temporalChoices_++;
		config_ = config;
		redrawPending_ = true;
	}
	const auto pacing = config.pacing == "smooth" ? Pacing::Smooth
			: config.pacing == "balanced" ? Pacing::Balanced : Pacing::Latency;
	{
		std::lock_guard lock(queueMutex_);
		if(pacing_ != pacing)
		{
			pacing_ = pacing;
			lastDueUs_ = 0;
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

void Renderer::SetStreaming(bool streaming)
{
	streaming_ = streaming;
	if(streaming)
		RequestStreamGraphics();
	else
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
	arrivals_.clear();
	lastArrivalUs_ = 0;
	lastDueUs_ = 0;
	jitterUs_ = 0;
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
		// The cadence is measured over the last half second, not gap by gap: a
		// software decoder (or a network hiccup) hands pictures over two or three
		// at a time, and gap by gap the estimate would swing between "no time at
		// all" and "twice too long", which is enough to make the schedule below
		// fall behind and pictures be dropped. A real pause is not a cadence.
		if(lastArrivalUs_ != 0 && now - lastArrivalUs_ > 100000)
			arrivals_.clear();
		arrivals_.push_back(now);
		while(arrivals_.size() > kCadenceWindow)
			arrivals_.pop_front();
		if(arrivals_.size() >= 4)
		{
			intervalUs_ = std::clamp(static_cast<double>(arrivals_.back() - arrivals_.front()) / static_cast<double>(arrivals_.size() - 1),
					4000.0, 100000.0);
		}
		if(lastArrivalUs_ != 0)
		{
			const double delta = static_cast<double>(now - lastArrivalUs_);
			if(delta < 100000.0)
				jitterUs_ = jitterUs_ * 0.95 + std::fabs(delta - intervalUs_) * 0.05;
		}
		lastArrivalUs_ = now;

		// How long a picture waits before being shown, to absorb irregular arrival,
		// and how many may wait at once. That limit is what bounds the delay when
		// pictures pile up: beyond it the oldest is given up. It leaves room for a
		// short burst (three pictures at once after a network hiccup, or from a
		// software decoder), which is then played out evenly while the schedule
		// below catches up, a tenth of the way at each picture.
		double delay = 0.0;
		size_t maxQueue = 1;
		if(pacing_ == Pacing::Balanced)
		{
			delay = std::min(jitterUs_ * 2.0, intervalUs_ * 0.5);
			maxQueue = 3;
		}
		else if(pacing_ == Pacing::Smooth)
		{
			delay = std::min(jitterUs_ * 4.0 + intervalUs_ * 0.25, intervalUs_ * 1.5);
			maxQueue = 4;
		}

		int64_t due = now;
		if(delay > 0.0)
		{
			const double ideal = static_cast<double>(now) + delay;
			if(lastDueUs_ == 0)
				due = static_cast<int64_t>(ideal);
			else
			{
				// Steady cadence, gently pulled back towards the target delay.
				double scheduled = static_cast<double>(lastDueUs_) + intervalUs_;
				const double error = ideal - scheduled;
				if(std::fabs(error) > intervalUs_ * 3.0)
					scheduled = ideal;
				else
					scheduled += error * 0.1;
				due = static_cast<int64_t>(scheduled);
				if(due < now)
					due = now;
			}
		}
		lastDueUs_ = due;

		queue_.push_back(QueuedFrame{ frame, now, due });
		TrimQueueLocked(maxQueue);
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
	{
		std::lock_guard lock(stateMutex_);
		vsync = config_.vsync;
	}
	std::unique_lock lock(queueMutex_);
	if(FrameWaitMsLocked() != 0)
		return nullptr;
	// Leave the picture in the queue until DXGI has room. The decoder can
	// replace it during the wait, or a disconnect can discard it altogether.
	// (Room is announced once per presentation: a picture that was taken and not
	// presented, a copy the game's cadence announced, leaves nothing to wait for,
	// and waiting all the same would hold the next pictures back.)
	// Not while pictures are generated: the graphics card then has the motion and
	// the first picture of the interval to work out, about a refresh's worth on a
	// fast display, and starts now, while the display takes the last picture. The
	// room is waited for before each presentation instead (see WaitForRoom, and
	// DrawFrame for what is done when the pictures fall behind the display).
	if(vsync && frameLatencyWaitable_ && presentedSinceWait_ && fgFactorInUse_ <= 1 && !deviceLost_ && !occluded_)
	{
		lock.unlock();
		WaitForSingleObject(frameLatencyWaitable_, 25);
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

// Return true when this stream needs optional technologies that have not been looked for yet.
bool Renderer::RequestStreamGraphics()
{
	if(!rtxPending_ && !upscalersPending_)
		return false;
	bool module, nvidia;
	{
		std::lock_guard lock(stateMutex_);
		const auto method = RequestedUpscaler(config_);
		module = method == "fsr" || method == "xess" || method == "d3d12copy";
		// (FSR and XeSS follow an enlargement that may be RTX Video Super Resolution's)
		nvidia = module || method == "auto" || method == "vsr_sdk" || method == "dlss"
				|| (config_.rtxHdr && config_.hdrOutput != "off" && (config_.displayHdr || config_.forceHdr));
	}
	// The module of FSR and XeSS brings a second graphics device and two large
	// libraries: only for a stream that uses one of them.
	bool waiting = false, asked = false;
	if(nvidia && rtxPending_)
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

void Renderer::PrepareStreamVsr()
{
	// Once per stream, as soon as it is known whether NVIDIA's SDK is there: the
	// stream may be what starts it, a turn after its own start (Xbox sessions say
	// they stream before they connect), and the network then still loads before
	// the first picture instead of holding it up.
	if(!prepareVsr_ || rtxPending_ || deviceLost_)
		return;
	prepareVsr_ = false;
	if(!streaming_ || !vsrSdkAvailable_)
		return;
	bool wanted;
	{
		std::lock_guard lock(stateMutex_);
		const auto method = RequestedUpscaler(config_);
		// (also what enlarges the picture before DLSS, FSR or XeSS)
		wanted = method == "auto" || method == "vsr_sdk"
				|| ((method == "dlss" || method == "fsr" || method == "xess") && config_.enlargeBefore == "auto");
	}
	if(wanted)
	{
		std::lock_guard d3d(device_->Lock());
		rtx_.PrepareVsr();
	}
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
	const bool rtxWanted = rtxPending_;
	const bool upscalersWanted = upscalersPending_;
	bool ready = false;
	for(int attempt = 0;; attempt++)
	{
		{
			std::lock_guard d3d(device_->Lock());
			if(!deviceLost_)
				ready = (swapChain_ || CreateSwapChain()) && CreatePipeline();
			rtxPending_ = ready && rtxWanted;
			upscalersPending_ = ready && upscalersWanted;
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
					rtxPending_ = false;
					upscalersPending_ = false;
					LogInfo("render", "This graphics card cannot be used with the upscalers of NVIDIA, AMD and Intel (no writable BGRA textures)");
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
		if(streamingNow && !preparedForStream_)
		{
			// A stream is starting. Frame pacing relies on waits being accurate to
			// the millisecond, whatever the rest of the application asked for.
			preparedForStream_ = true;
			timerPeriodSet_ = timeBeginPeriod(1) == TIMERR_NOERROR;
			KeepTimerResolution(true);
			// Its figures start from nothing (not from the end of the stream before).
			fpsWindowStartUs_ = 0;
			fpsWindowFrames_ = 0;
			fps_ = 0;
			renderMs_ = 0;
			shownWindowPictures_ = 0;
			displayFps_ = 0;
			fgCeiling_ = 6;
			fgLateCycles_ = 0;
			// (so do the counts it shows, and nothing of the stream before is reported
			// while this one has no picture drawn yet)
			presented_ = 0;
			shownPictures_ = 0;
			fgGivenUp_ = 0;
			fgWaitSumUs_ = 0;
			fgWaitCount_ = 0;
			fgMeasuredDelayMs_ = 0;
			fgCatchUpHold_ = 0;
			dropped_ = 0;
			cadenceDropped_ = 0;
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
		}

		DWORD waitMs = 1000;
		if(heldFrame_)
			waitMs = 0; // (a picture is already in hand)
		else if(streamingNow)
		{
			std::lock_guard lock(queueMutex_);
			waitMs = FrameWaitMsLocked();
		}
		if(waitMs != 0)
		{
			HANDLE handles[2] = { frameEvent_, wakeEvent_ };
			WaitForMultipleObjects(2, handles, FALSE, waitMs);
			if(!running_)
				break;
		}

		ApplyPendingResize();
		// Loading NGX also loads the feature libraries. The home screen only needs
		// the adapter and display. Do this once for a graphics page or an AI stream.
		// The same for the module of FSR and XeSS, on its own: see RequestStreamGraphics.
		const bool probeNvidia = rtxPending_ && rtxRequested_;
		const bool probeUpscalers = upscalersPending_ && upscalersRequested_;
		if(!deviceLost_ && (probeNvidia || probeUpscalers))
		{
			{
				std::lock_guard d3d(device_->Lock());
				if(probeNvidia && rtx_.Init(device_->Device(), device_->Context(), rtxDataDir_))
				{
					vsrSdkAvailable_ = rtx_.VsrAvailable();
					dlssAvailable_ = rtx_.DlssAvailable();
					rtxHdrAvailable_ = rtx_.HdrAvailable() && wideWritable_;
				}
				if(probeUpscalers && upscalers_.Init(device_->Device(), device_->Context()))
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
			}
			if(probeNvidia)
				rtxPending_ = false;
			if(probeUpscalers)
				upscalersPending_ = false;
			if(capabilitiesChanged_)
				MainThread::Post(capabilitiesChanged_);
		}
		PrepareStreamVsr();

		// (first the picture the last turn took from the queue itself, if any: see
		// SkipRepeatedPictures. One held without being judged, of another size or
		// coding, is judged when it is drawn.)
		AVFrame *frame = heldFrame_ ? heldFrame_ : streaming_ ? TakeDueFrame() : nullptr;
		const bool held = frame != nullptr && frame == heldFrame_;
		const bool judged = held && heldJudged_;
		heldFrame_ = nullptr;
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
					shownWindowPictures_ = 0;
				}
				DrawFrame(frame, judged);
			}
			else
			{
				wasHidden_ = true;
				FailScreenshots(); // nothing is drawn for a window that is not shown
				// (nor is the graphics card kept at its highest clock for it)
				PauseReflex();
				// (whoever watches the stream still gets its picture)
				if(probing_)
					ProbeHidden(frame);
				// A picture of the stream the game's cadence never sees: counted all the
				// same (as one never seen, see JudgePicture), the cadence is counted in
				// pictures of the stream.
				if(cadenceOn_)
					cadenceUnseen_++;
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
				device_->Context()->OMSetRenderTargets(0, nullptr, nullptr);
				ReleaseVideoProcessor();
				StopDlss();
				StopModuleUpscaler();
				frameGen_.Release();
				motion_.Release();
				// (the next stream starts with the fine motion field again)
				motion_.SetLight(false);
				ReleaseSizeDependent();
				rtx_.ReleaseVsr();
				lastMotionUs_ = 0;
				rtx_.ReleaseHdr();
				rtxHdrFailed_ = false;
				// The next stream may ask the display path again.
				wideRefused_ = false;
				hdrRefused_ = false;
				dlssFailed_ = false;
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
			if(redraw)
				DrawIdle();
		}
		else
			ExpireFigures(); // (no picture this turn: a stream that stalls shows as such)
	}

	if(heldFrame_)
		av_frame_free(&heldFrame_);
	StopReflex();
	{
		std::lock_guard d3d(device_->Lock());
		reflex_.Close();
		ReleaseVideoProcessor();
		StopDlss();
		StopModuleUpscaler();
		frameGen_.Release();
		motion_.Release();
		motion_.SetLight(false);
		ReleaseSizeDependent();
		rtx_.Shutdown();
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
			ApplyColorSpace();
			return false;
		}
		outputWide_ = wide;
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
	temp_ = {};
	scaled_ = {};
	hdr_ = {};
	shot_ = {};
	shotSource_ = {};
	shotReady_ = false;
	shotSourceReady_ = false;
	dlssOutput_ = {};
	temporal_ = {};
	temporalMotion_ = {};
	dlssDepth_.reset();
	dlssDepthWidth_ = dlssDepthHeight_ = 0;
	fgPrevious_ = {};
	fgPicture_ = {};
	fgHavePrevious_ = false;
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
		device_->Context()->ClearRenderTargetView(target, color);
	}
	Present();
}

void Renderer::Present(bool own)
{
	bool vsync;
	{
		std::lock_guard lock(stateMutex_);
		vsync = config_.vsync;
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
	HRESULT hr = swapChain_->Present(vsync ? 1 : 0, tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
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
	// (development aid: a presentation that holds the thread for long is what a
	// picture given up, or a hitch in the pictures shown, usually comes from)
	if(lastPresentUs_ - asked > 10000 && TraceOn())
		LogInfo("render", "Presentation took {:.1f} ms", static_cast<double>(lastPresentUs_ - asked) / 1000.0);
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
	// (the driver was found holding the stream's pictures back: see ReflexWatch)
	if(reflexHeld_)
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
		// (the picture that waits: the one this turn took ahead, or the queue's)
		const int64_t dueUs = heldFrame_ ? lastTakenDueUs_ : NextDueUs();
		double intervalUs;
		{
			std::lock_guard lock(queueMutex_);
			intervalUs = intervalUs_;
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

/// What tells when the graphics card has finished a picture: a fence it signals
/// (Direct3D 11.4, Windows 10 version 1703). false: not on this system; pictures
/// are then shown as soon as they are ready, as they always were.
bool Renderer::EnsureDoneFence()
{
	if(doneFailed_)
		return false;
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
		pacer_.Shown(statistics.PresentCount, off >= -kOnGridUs ? refreshClock_.Snap(syncUs) : syncUs, periodUs, std::fabs(off) <= kOnGridUs);
	}
	return clock;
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
			"on screen{}; {} of {} checked were shown at another refresh than meant; room {:.2f} ms, limits {:.2f} and {:.2f} ms, rhythm taken anew {} times",
			now.pictures - before.pictures, now.held - before.held, now.late - before.late, now.cut - before.cut, stayed[usual], all, usual,
			others.empty() ? std::string() : " (" + others + ")", (now.missed - before.missed) + (now.early - before.early), now.checked - before.checked,
			now.roomUs / 1000.0, now.guardUs / 1000.0, now.afterUs / 1000.0, now.anew - before.anew);
	rhythmReported_ = now;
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
	if(++doneTimeouts_ >= 3)
	{
		doneFailed_ = true;
		LogWarn("render", "The graphics card does not say when it has finished a picture: pictures are shown as soon as they are ready");
	}
	return false;
}

void Renderer::WaitForRoom(bool vsync)
{
	// In step with the display, one presentation waits at a time: the next is made
	// once the display has taken it. (What is presented meanwhile would wait behind
	// it all the same, and count as shown before it is.)
	if(vsync && frameLatencyWaitable_ && presentedSinceWait_ && !deviceLost_ && !occluded_)
	{
		WaitForSingleObject(frameLatencyWaitable_, 25);
		presentedSinceWait_ = false;
	}
}

bool Renderer::NextPictureDue()
{
	std::lock_guard lock(queueMutex_);
	return !queue_.empty() && queue_.front().dueUs <= NowUs() + 500;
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
	peakFollowed_ = 1.0;
	peakFollowedUs_ = 0;
	toneKnee_ = tonePeak_ = 1.0f;
	toneLoggedUs_ = 0;
	toneLoggedKnee_ = 1.0f;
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

int Renderer::FrameGenFactor(const RenderConfig &config, double intervalUs) const
{
	// Never more than the display shows, nor than this graphics card proved able
	// to produce in time during this stream. Not while comparing methods side by
	// side or looking at a development view: those are about one picture.
	int factor = std::clamp(config.frameGen, 1, 6);
	if(config.displayHz > 0)
	{
		// (by the rate the stream was asked for: the rate measured wanders a little,
		// and the number of pictures must not change with it)
		const double perPicture = config.streamFps > 0 ? static_cast<double>(config.displayHz) / config.streamFps
															   : config.displayHz * intervalUs / 1.0e6;
		factor = std::min(factor, static_cast<int>(std::floor(perPicture + 0.05)));
	}
	factor = std::clamp(std::min(factor, fgCeiling_), 1, 6);
	const bool fgView = config.debugView.rfind("fg", 0) == 0;
	if(config.compare || fgFailed_ || (!config.debugView.empty() && !fgView))
		factor = 1;
	return factor;
}

bool Renderer::IssueMeasure(AVFrame *frame, int width, int height, bool tenBit, int skipped)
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
	// (every answer still awaited holds one of the copies: none left, no measurement)
	if(cadenceReadCount_ >= static_cast<int>(std::size(cadenceReads_)))
		return false;
	CadenceRead &read = cadenceReads_[(cadenceReadFirst_ + cadenceReadCount_) % static_cast<int>(std::size(cadenceReads_))];
	if(!read.staging)
	{
		D3D11_TEXTURE2D_DESC desc{};
		cadenceGrid_.texture->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if(FAILED(device_->Device()->CreateTexture2D(&desc, nullptr, &read.staging)))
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
	context->CopyResource(read.staging.get(), cadenceGrid_.texture.get());
	read.skipped = skipped;
	read.unmeasured = cadenceUnmeasured_;
	read.unmeasuredSkipped = cadenceUnmeasuredSkipped_;
	read.guess = CadenceDetector::Kind::New;
	read.guessed = false;
	cadenceUnmeasured_ = 0;
	cadenceUnmeasuredSkipped_ = 0;
	cadenceReadCount_++;
	return true;
}

int Renderer::ReadMeasure(double &change, CadenceRead &entry)
{
	if(cadenceReadCount_ <= 0)
		return 0;
	ID3D11DeviceContext *context = device_->Context();
	CadenceRead &read = cadenceReads_[cadenceReadFirst_];
	D3D11_MAPPED_SUBRESOURCE mapped{};
	// Never a wait for the graphics card: what is not ready is read at the next picture.
	const HRESULT hr = context->Map(read.staging.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
	if(hr == DXGI_ERROR_WAS_STILL_DRAWING)
		return 0;
	entry.skipped = read.skipped;
	entry.unmeasured = read.unmeasured;
	entry.unmeasuredSkipped = read.unmeasuredSkipped;
	entry.guess = read.guess;
	entry.guessed = read.guessed;
	cadenceReadFirst_ = (cadenceReadFirst_ + 1) % static_cast<int>(std::size(cadenceReads_));
	cadenceReadCount_--;
	if(FAILED(hr))
		return -1;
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
	context->Unmap(read.staging.get(), 0);
	if(count <= 0)
		return -1;
	change = sum / count;
	return 1;
}

CadenceDetector::Kind Renderer::JudgePicture(AVFrame *frame, int width, int height, bool tenBit)
{
	// What is done with this picture cannot wait for the graphics card to say how
	// much it differs from the one before: reading an answer back means waiting
	// for everything asked of the card before it, a presentation in step with the
	// display included, which can be a whole refresh of the display. So the
	// question is asked now and the answer read one or two pictures later; in
	// the meantime the picture is taken for what the cadence says it should be.
	// A cadence is regular by nature: the guess is right picture after picture,
	// and the answers, late as they are, tell when it stops being so.
	cadenceOn_ = true;
	const bool wasLocked = cadence_.Locked();

	// ---- the answers that are ready, oldest first (the order is the cadence)
	for(;;)
	{
		double change = 0;
		CadenceRead entry;
		const int answer = ReadMeasure(change, entry);
		if(answer == 0)
			break;
		// (the pictures never seen before those that could not be measured are told
		// with the first of them: lost along with its measurement, they would leave
		// the count of pictures of the stream short)
		for(int i = 0; i < entry.unmeasured; i++)
			cadence_.Missed(i == 0 ? entry.unmeasuredSkipped : 0);
		const bool locked = cadence_.Locked();
		const CadenceDetector::Kind truth = answer > 0 ? cadence_.Feed(change, entry.skipped) : cadence_.Missed(entry.skipped);
		// (the guess that costs something: a new picture taken for a copy, left out
		// and only shown with the next one)
		if(answer > 0 && entry.guessed && locked)
		{
			cadenceGuesses_++;
			if(entry.guess == CadenceDetector::Kind::Repeat && truth == CadenceDetector::Kind::New)
				cadenceWrongGuesses_++;
		}
	}

	// ---- this picture: asked now
	// Pictures the queue gave up since the last one judged (they came while this
	// thread was busy), and those that went to a window that is not shown, were
	// never seen: the detector is told how many, the cadence is counted in
	// pictures of the stream.
	const uint64_t dropped = dropped_.load();
	const int skipped = cadenceHavePrevious_
			? static_cast<int>(std::min<uint64_t>(dropped - cadenceDropped_ + static_cast<uint64_t>(cadenceUnseen_), 1000))
			: 0;
	cadenceDropped_ = dropped;
	cadenceUnseen_ = 0;
	cadenceSkipped_ += skipped;
	const bool issued = IssueMeasure(frame, width, height, tenBit, skipped);
	if(!issued)
	{
		cadenceUnmeasured_++;
		// (its pictures never seen are kept for the next measurement, see above)
		cadenceUnmeasuredSkipped_ += skipped;
		cadenceMissed_++;
	}
	// After pictures that were never seen, which picture is a copy of which is not
	// known until the answers about the next ones are in: those are all drawn, as
	// they come, like the pictures of a stream without a cadence.
	if(skipped > 0)
		cadenceUnsure_ = cadence_.Ratio() + 1;

	// ---- what the cadence says it is, counting on from the last picture answered
	// (not while the picture the cadence announced has failed to come: a fixed
	// screen, a game that misses pictures. Every picture is then drawn as it
	// comes, at the usual pace, until the game moves again.)
	CadenceDetector::Kind kind = CadenceDetector::Kind::New;
	const bool unsure = cadenceUnsure_ > 0;
	if(unsure)
		cadenceUnsure_--;
	cadenceFollowing_ = cadence_.Following() && !unsure;
	if(cadenceFollowing_)
	{
		int steps[64];
		int count = 0;
		const auto step = [&](int before) {
			if(count < static_cast<int>(std::size(steps)))
				steps[count++] = before;
		};
		for(int i = 0; i < cadenceReadCount_; i++)
		{
			const CadenceRead &read = cadenceReads_[(cadenceReadFirst_ + i) % static_cast<int>(std::size(cadenceReads_))];
			for(int j = 0; j < read.unmeasured; j++)
				step(j == 0 ? read.unmeasuredSkipped : 0);
			step(read.skipped);
		}
		for(int j = 0; j < cadenceUnmeasured_; j++)
			step(j == 0 ? cadenceUnmeasuredSkipped_ : 0);
		kind = cadence_.Predict(steps, count);
		if(issued)
		{
			CadenceRead &mine = cadenceReads_[(cadenceReadFirst_ + cadenceReadCount_ - 1) % static_cast<int>(std::size(cadenceReads_))];
			mine.guess = kind;
			mine.guessed = true;
		}
	}

	const int64_t now = NowUs();
	const bool locked = cadence_.Locked();
	// Development aid: what each picture was taken for.
	if(TraceOn())
	{
		LogInfo("render", "Cadence: picture {} taken for {} ({}{}), came {:.1f} ms ago, {:.1f} ms after the last presentation, {} answer(s) awaited, {} never seen before it{}",
				cadencePictures_, kind == CadenceDetector::Kind::Repeat ? "a copy" : "new", locked ? "cadence known" : "no cadence",
				locked && !cadence_.Following() ? ", overdue" : "", static_cast<double>(now - lastTakenUs_) / 1000.0,
				static_cast<double>(now - lastPresentUs_) / 1000.0, cadenceReadCount_, skipped, cadenceInLoop_ ? ", during a generation" : "");
	}
	cadencePictures_++;
	cadenceLateSum_ += cadenceReadCount_;
	if(cadence_.Following())
		cadenceLockedPictures_++;
	if(locked != wasLocked || locked != cadenceWasLocked_)
	{
		cadenceWasLocked_ = locked;
		if(locked)
			cadenceLocks_++;
		// (a stream that keeps changing its mind is told once every few seconds)
		if(now - cadenceLogUs_ > 3000000)
		{
			cadenceLogUs_ = now;
			if(locked)
			{
				LogInfo("render", "Frame generation follows the game: one new picture in {} (new pictures differ by {:.3f}, repeated ones by {:.4f})",
						cadence_.Ratio(), cadence_.NewLevel(), cadence_.RepeatLevel());
			}
			else
				LogInfo("render", "Frame generation follows the stream again: {}", cadence_.LostBecause());
		}
	}
	// Once a minute: how it went (what a report about a real stream is read from).
	if(cadenceReportUs_ == 0)
		cadenceReportUs_ = now;
	else if(now - cadenceReportUs_ > 60000000)
		ReportCadence();
	return kind;
}

void Renderer::ReportCadence()
{
	if(cadencePictures_ > 0)
	{
		LogInfo("render",
				"Game cadence: followed for {} of {} pictures ({} time(s)); {} of {} guesses wrong; {} pictures never seen, {} not measured; answers {:.1f} picture(s) late on average",
				cadenceLockedPictures_, cadencePictures_, cadenceLocks_, cadenceWrongGuesses_, cadenceGuesses_, cadenceSkipped_, cadenceMissed_,
				static_cast<double>(cadenceLateSum_) / cadencePictures_);
	}
	cadenceReportUs_ = NowUs();
	cadenceMissed_ = cadencePictures_ = cadenceLockedPictures_ = cadenceLocks_ = cadenceSkipped_ = 0;
	cadenceGuesses_ = cadenceWrongGuesses_ = 0;
	cadenceLateSum_ = 0;
}

bool Renderer::ExpectedRepeat(CadenceDetector::Kind kind) const
{
	// A copy the cadence announces: one after each new picture for a game at 30
	// pictures per second in a 60 per second stream. (Only those are ever
	// announced: when the game misses a picture or shows a fixed screen, the
	// pictures keep being drawn at the pace of the cadence, new or not.)
	return kind == CadenceDetector::Kind::Repeat && cadenceFollowing_;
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

AVFrame *Renderer::TakeWaitingFrame()
{
	std::lock_guard lock(queueMutex_);
	if(queue_.empty() || !streaming_ || !running_ || queue_.front().dueUs > NowUs() + 500)
		return nullptr;
	AVFrame *frame = queue_.front().frame;
	lastTakenUs_ = queue_.front().arrivalUs;
	lastTakenDueUs_ = queue_.front().dueUs;
	queue_.pop_front();
	return frame;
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
	const double seconds = static_cast<double>(now - fpsWindowStartUs_) / 1.0e6;
	fps_ = fpsWindowFrames_ / seconds;
	displayFps_ = shownWindowPictures_ / seconds;
	fpsWindowFrames_ = 0;
	shownWindowPictures_ = 0;
	fpsWindowStartUs_ = now;
	std::lock_guard lock(stateMutex_);
	stats_.fps = fps_;
	stats_.displayFps = displayFps_ > 0 ? displayFps_ : fps_;
}

bool Renderer::SkipRepeatedPictures(int width, int height, bool tenBit, int format)
{
	while(AVFrame *next = TakeWaitingFrame())
	{
		// (a stream that changes size or coding: nothing to compare, and not this
		// turn's business. Its planes are not even loaded the way this picture's are:
		// judged with this picture's precision, a software picture would be copied
		// with the wrong number of bytes per sample.)
		const bool sameKind = Even(next->width) == width && Even(next->height) == height && next->format == format
				&& TenBitFrame(next) == tenBit;
		cadenceInLoop_ = true;
		const CadenceDetector::Kind kind = sameKind ? JudgePicture(next, width, height, tenBit) : CadenceDetector::Kind::New;
		cadenceInLoop_ = false;
		if(sameKind && ExpectedRepeat(kind))
		{
			CountRepeatedPicture();
			ForgetSource(next);
			av_frame_free(&next);
			continue;
		}
		heldFrame_ = next;
		heldKind_ = kind;
		// One of another kind is judged when it is drawn (it is not counted yet), and
		// which of the pictures after it are copies is not known until the answers
		// about them are in: those are drawn as they come.
		heldJudged_ = sameKind;
		if(!sameKind)
			cadenceUnsure_ = cadence_.Ratio() + 1;
		return false;
	}
	return true;
}

void Renderer::StopCadence()
{
	// (the end of a stream, or of the option: what it did is worth a line)
	ReportCadence();
	cadence_.Reset();
	cadenceLuma_[0] = {};
	cadenceLuma_[1] = {};
	cadenceGrid_ = {};
	for(CadenceRead &read : cadenceReads_)
		read = {};
	cadenceReadFirst_ = cadenceReadCount_ = 0;
	cadenceUnmeasured_ = 0;
	cadenceUnmeasuredSkipped_ = 0;
	cadenceUnseen_ = 0;
	cadenceUnsure_ = 0;
	cadenceFollowing_ = false;
	cadenceHavePrevious_ = false;
	cadenceOn_ = false;
	cadenceWasLocked_ = false;
	cadenceRatio_ = 1;
	gameFps_ = 0;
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
		bool blend)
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
	context->Draw(3, 0);
	context->PSSetShaderResources(0, 2, none);
	ID3D11RenderTargetView *noTarget = nullptr;
	context->OMSetRenderTargets(1, &noTarget, nullptr);
}

std::string Renderer::EffectiveUpscaler(const RenderConfig &config, int sourceWidth, int sourceHeight, int outWidth, int outHeight) const
{
	const bool enlarging = outWidth > sourceWidth || outHeight > sourceHeight;
	const bool withinVsrLimits = outWidth <= 3840 && outHeight <= 2160;
	// (vsrUsable_, dlssUsable_: whether they can take this frame's kind of picture)
	const bool sdk = vsrSdkAvailable_ && vsrUsable_ && !vsrSdkFailed_ && enlarging && withinVsrLimits;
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
		const bool dlss = dlssAvailable_ && dlssUsable_ && !dlssFailed_ && !temporalOff_ && outWidth >= sourceWidth && outHeight >= sourceHeight
				&& sourceWidth >= 320 && sourceHeight >= 180;
		if(dlss)
			return "dlss";
		wanted = withoutTechnology;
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

void Renderer::DrawFrame(AVFrame *frame, bool judged)
{
	RenderConfig config;
	{
		std::lock_guard lock(stateMutex_);
		config = config_;
	}
	const int64_t entered = NowUs(); // (this turn begins: its whole length judges the graphics card, see below)

	std::unique_lock d3d(device_->Lock());
	// (the time spent drawing: not the wait for the display above, nor the one for
	// the decoder to let go of the device)
	const int64_t drawStart = NowUs();
	const int64_t dueUs = lastTakenDueUs_; // when this picture was to be shown (the turn may take others from the queue)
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

	// ---- frame generation: how many pictures for each picture of the stream
	double intervalUs;
	{
		std::lock_guard lock(queueMutex_);
		intervalUs = intervalUs_;
	}
	int fgFactor = FrameGenFactor(config, intervalUs);

	// ---- and does this picture bring anything new?
	// A game slower than the stream has each of its pictures sent several times.
	// Once that cadence is known, the copies are left alone (the generation of
	// the pictures before them is still running, or the original is on screen)
	// and the pictures generated are spread over the whole picture of the game.
	cadenceRatio_ = 1;
	if(fgFactor > 1 && config.frameGenCadence)
	{
		const CadenceDetector::Kind kind = judged ? heldKind_ : JudgePicture(frame, width, height, tenBit);
		if(ExpectedRepeat(kind))
		{
			CountRepeatedPicture();
			return;
		}
		if(cadenceFollowing_ && kind == CadenceDetector::Kind::New)
			cadenceRatio_ = cadence_.Ratio();
		gameFps_ = cadence_.Following() ? 1.0e6 / (intervalUs * cadence_.Ratio()) : 0.0;
	}
	else if(cadenceOn_)
		StopCadence(); // switched off: give its surfaces back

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
	bool hdrMade = (!sourceHdr_ || config.keepSdr) && hdrDisplay && config.rtxHdr && rtxHdrAvailable_ && !rtxHdrFailed_;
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
		moduleFailed_ = false;
	}
	std::string method = EffectiveUpscaler(config, width, height, outWidth, outHeight);
	// The driver path takes 8-bit SDR pictures straight from the GPU decoder.
	if(method == "vsr_driver" && (!hardware || tenBit || sourceHdr_ || wide))
		method = "lanczos";
	// At native size these filters sample the same texels that conversion just wrote.
	const bool useNativeRgb = outWidth == width && outHeight == height && !hdrMade && (method == "bilinear" || method == "nearest");
	if(!useNativeRgb && !EnsureTarget(scaled_, outWidth, outHeight, (vsrSdkAvailable_ || dlssAvailable_) && aiWritable, workFormat_))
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
	motionBothSides_ = fgFactor > 1;

	bool wantSourceRgb = method != "vsr_driver" || config.compare || fgFactor > 1;
	for(const auto &request : shots)
		wantSourceRgb = wantSourceRgb || request.source;

	effectiveUpscaler_ = method;
	PollGpuTimer();
	PollGpu(sharedMotionTimer_);
	// (the upscaling time holds DLSS's motion estimate; the part of it made for
	// frame generation is taken off: it says nothing about DLSS)
	sharedMotionMs_ = (method == "dlss" || method == "fsr" || method == "xess" || method == "d3d12copy") && motionBothSides_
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
	if(temporalMethod)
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
			else
				StopModuleUpscaler();
			if(fgFactor <= 1)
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
	}

	// ---- upscaling
	if(method != "dlss" && dlssInUse_)
	{
		StopDlss(); // another method was chosen: give the video memory back
		// (the motion estimator's too, unless frame generation still works from it)
		if(fgFactor <= 1)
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
		if(fgFactor <= 1 && method != "dlss")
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
		else
		{
			moduleFailed_ = true;
			StopModuleUpscaler();
		}
		{
			std::lock_guard lock(stateMutex_);
			technologyFailedNotice_ = method;
		}
		if(fgFactor <= 1)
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
	// (FSR and XeSS are set up for one size: while a window is being resized, a classic
	// filter draws instead. DLSS keeps to a few fixed enlargements and does not mind.)
	bool waitsForSize = false;
	if((temporalNow && !follows) || method == "d3d12copy")
	{
		waitsForSize = (method == "fsr" || method == "xess") && !TemporalSizeSettled(outWidth, outHeight);
		if(!waitsForSize)
		{
			upscaled = method == "dlss" ? RunDlss(config, width, height, outWidth, outHeight, frame->pts)
					: RunModuleUpscaler(config, method, width, height, outWidth, outHeight, frame->pts);
			if(!upscaled)
				technologyFailed();
		}
	}

	// What the stages below draw: the method itself, or what enlarges before the
	// technology that follows.
	std::string spatial = method;
	if(waitsForSize)
		spatial = outWidth > width || outHeight > height ? "lanczos" : "bilinear";
	else if(follows)
	{
		const bool enlarging = outWidth > width || outHeight > height;
		const bool vsr = config.enlargeBefore == "auto" && vsrSdkAvailable_ && vsrUsable_ && !vsrSdkFailed_ && enlarging && outWidth <= 3840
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
	if(follows)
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
		// (while it waits for the window's size, the technology is still the method)
		if(!waitsForSize)
		{
			method = spatial;
			effectiveUpscaler_ = method;
		}
		upscalerStill_.clear();
		// (what the pass after the enlargement kept for itself)
		temporal_ = {};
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
	const Target &shown = useNativeRgb ? rgb_ : (hdrMade ? hdr_ : scaled_);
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
	last.misc[1] = config.compare ? std::clamp(config.compareSplit, 0.02f, 0.98f) : -1.0f;
	last.extra[2] = enlarged ? 1.0f : 0.0f;
	D3D11_VIEWPORT viewport{ static_cast<float>(dest.left), static_cast<float>(dest.top), static_cast<float>(shownWidth),
		static_cast<float>(shownHeight), 0.0f, 1.0f };

	// The final pass of one picture into the window's next buffer.
	const auto drawToWindow = [&](const Target &picture) -> bool {
		auto *backTarget = WindowTarget();
		if(!backTarget)
			return false;
		if(bars)
		{
			const float black[4] = { 0, 0, 0, 1 };
			context->ClearRenderTargetView(backTarget, black);
		}
		last.extra[3] = static_cast<float>(shownPictures_ % 61);
		RunPass(psFinal_.get(), picture.resource.get(), config.compare ? rgb_.resource.get() : nullptr, backTarget, backWidth_,
				backHeight_, last, &viewport);
		return true;
	};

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
				RunPass(psFinal_.get(), picture.resource.get(), config.compare ? rgb_.resource.get() : nullptr, shot_.view.get(), shot_.width,
						shot_.height, shot, &viewport);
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
			RunPass(psFinal_.get(), picture.resource.get(), nullptr, shot_.view.get(), outWidth, outHeight, shot);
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
			RunPass(psFinal_.get(), rgb_.resource.get(), nullptr, shotSource_.view.get(), width, height, plain);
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
	const auto seriesShot = [&](const Target &picture, int phase, int pictures) {
		wchar_t name[96];
		swprintf_s(name, L"p%05lld_j%d_n%d_r%d.raw", static_cast<long long>(frame->pts), phase, pictures, cadenceRatio_);
		shots.push_back(ScreenshotRequest{ std::filesystem::path(config.shotSeriesDir) / name, false, nullptr });
		takeShots(picture);
	};

	// ---- frame generation: the pictures between the previous one and this one
	// They are shown first, at even intervals, and this picture last: that is
	// the delay generation costs, (factor - 1) / factor of a picture of the stream.
	bool generating = false;
	MotionEstimator::Field field;
	if(fgFactor > 1 && !frameGen_.Ready() && !frameGen_.Init(device_->Device(), context))
	{
		fgFailed_ = true;
		fgFactor = 1;
		LogWarn("render", "Frame generation could not start on this graphics card");
	}
	PollGpu(fgMotionTimer_);
	PollGpu(fgPictureTimer_);
	if(fgFactor > 1)
	{
		// The picture changed its coding (HDR10 <-> SDR: the display's HDR mode or RTX
		// Video HDR was switched): the one before can neither be compared with it nor
		// blended into it, even when both are held in the same format.
		const bool sameCoding = fgPreviousHdr_ == hdrOut;
		// After a pause (a stream that stalled, a window that was hidden) what arrives
		// no longer follows from the picture kept: the generator starts anew, whoever
		// estimates the motion (an upscaler that does it for both resets the motion
		// alone, and what the generator knew of the HUD would outlive the pause).
		const int64_t turnUs = NowUs();
		if(fgTurnUs_ != 0 && turnUs - fgTurnUs_ > 250000)
		{
			frameGen_.Reset();
			fgHavePrevious_ = false;
		}
		fgTurnUs_ = turnUs;
		// (timed as one: the motion, unless DLSS already had it estimated, and what
		// the generator works out from it once for the whole interval)
		BeginGpu(fgMotionTimer_);
		const bool ownMotion = !motionThisFrame_;
		if(ownMotion)
		{
			// (after a pause, what arrives no longer follows from the last picture)
			const int64_t nowUs = NowUs();
			if((lastMotionUs_ != 0 && nowUs - lastMotionUs_ > 250000) || (fgHavePrevious_ && !sameCoding))
			{
				motion_.Reset();
				frameGen_.Reset();
				fgHavePrevious_ = false;
			}
			lastMotionUs_ = nowUs;
			MotionEstimator::Result estimate;
			if((motion_.Ready() || motion_.Init(device_->Device(), context)) && rgb_.resource
					&& motion_.Estimate(rgb_.resource.get(), width, height, estimate, true))
			{
				motionThisFrame_ = true;
				LoadExactMotion(frame->pts);
			}
		}
		field = motion_.LastField();
		generating = motionThisFrame_ && fgHavePrevious_ && sameCoding && fgPrevious_.texture && fgPrevious_.width == outWidth
				&& fgPrevious_.height == outHeight && fgPrevious_.format == shown.format
				&& EnsureTarget(fgPicture_, outWidth, outHeight, false, shown.format)
				&& frameGen_.Begin(field, fgPrevious_.resource.get(), shown.resource.get(), outWidth, outHeight);
		EndGpu(fgMotionTimer_);
		if(ownMotion)
		{
			if(motionThisFrame_ && series)
				SaveMotion(config.shotSeriesDir, frame->pts);
			lastMotionPts_ = frame->pts;
		}
	}

	const int64_t cycleStart = NowUs();
	const double slotUs = intervalUs / fgFactor;
	// Pictures shown for this one: the factor, times the pictures of the stream a
	// picture of the game lasts when the game's own cadence is followed (the slot
	// stays the same: the same pictures per second, spread over a longer interval).
	const int perPicture = fgFactor > 1 ? fgFactor * cadenceRatio_ : 1;
	// The first picture of an interval cannot be on screen before the graphics card
	// has made it: this picture's upscaling, the motion, the generator's set-up and
	// that first picture (each one measured). Presented at once, it comes that much
	// late and then stays on screen for less than the others: a hitch at every
	// interval, and one that grows with the work (4 ms where it used to be 1). The
	// whole interval is therefore shifted by that time, and every picture is shown
	// for as long as the others. Within what is left before the next picture of the
	// stream, though:
	//  - in step with the display, each presentation takes one refresh, and the
	//    display sets the pace itself when it shows as many pictures as it has
	//    refreshes (each presentation waits for the one before to be taken: see
	//    WaitForRoom). The shift only fills the slots that are longer than a
	//    refresh, by what they have more;
	//  - otherwise, six tenths of a slot at most.
	const double refreshUs = config.displayHz > 0 ? 1.0e6 / config.displayHz : 0.0;
	double headRoomUs = slotUs * 0.6;
	if(config.vsync)
		headRoomUs = refreshUs > 0.0 ? std::max(0.0, slotUs - refreshUs) : 0.0;
	// (what the first picture of the interval takes the graphics card)
	const double firstUs = (upscaleGpuMs_ + fgMotionTimer_.ms + fgPictureTimer_.ms) * 1000.0;
	// (the display sets the pace: the pictures asked for leave it less than a quarter of a refresh to spare per interval)
	const bool displayPaced = generating && config.vsync && frameLatencyWaitable_ && refreshUs > 0.0 && perPicture * (slotUs - refreshUs) < refreshUs * 0.25;
	// Every picture shown, generated or not, at a refresh chosen for it (see
	// DisplayPacer). Left to their slots alone, pictures that should each stay two
	// refreshes on a 240 Hz display stay one, then three (measured: one in ten, and
	// nearly one in two when the upscaling is long). The first picture of an
	// interval gets its refresh from the stream's rhythm, like a picture of the
	// stream shown without generation; the others follow it by the refreshes their
	// slots make, whatever their own luck. Each is handed over once the graphics
	// card has made it and the refresh before its own has gone by: a refresh ahead,
	// so that an interval whose work is long (the first picture made after more
	// than a slot) still shows evenly, a little later, where its slots alone would
	// have bunched the pictures. Not when the display sets the pace itself: each
	// presentation then waits for the one before to be taken, which already is a
	// refresh each.
	//
	// It only works out when the interval's work leaves the time for it: the first
	// picture made, then its refresh waited for, then the last picture handed over a
	// refresh before its own, all before the next picture of the stream is there.
	// Past that (a long upscaling with a small factor: RTX Video Super Resolution
	// then DLSS at x2), every interval would run into the next and pictures of the
	// stream would be lost: the slots are kept there, uneven as they are. (Measured
	// on what the card last took, with some slack between the two answers so that
	// they do not alternate.)
	const double paceCapUs = config.pacing == "latency" ? 2000.0 : config.pacing == "smooth" ? intervalUs * 0.5 : std::max(2000.0, intervalUs * 0.25);
	// The refreshes from the first picture of an interval to its last one: what the
	// slots make, rounded once and for all (the cadence is measured, and a slot of
	// exactly a refresh and a half must not count for one refresh now and two then).
	const auto refreshesAfterFirst = [&](int k, double periodUs) { return std::floor(k * slotUs / periodUs + 0.45); };
	if(generating && refreshUs > 0.0)
	{
		// (in whole refreshes, and with the limits the pacer has in use right now: see
		// DisplayPacer::WorkThatFits)
		const double fitsUs = pacer_.WorkThatFits(intervalUs * cadenceRatio_, refreshUs, refreshesAfterFirst(perPicture - 1, refreshUs));
		if(firstUs < fitsUs - 500.0)
			fgPaceFits_ = true;
		else if(firstUs > fitsUs + 500.0)
			fgPaceFits_ = false;
	}
	// When this thread is needed for the next picture of the stream: no picture is
	// kept back for a refresh beyond that (see DisplayPacer::Schedule). Nearly a
	// refresh after that picture is due, in fact: a turn that ends late by less
	// costs nothing, the next one has that much to spare when the work fits at all
	// (the rule with frame generation and a long upscaling: see WorkThatFits). A
	// whole refresh behind is one to win back: a picture is then shown a refresh
	// sooner, once, instead of every picture after it a refresh later.
	// (and how long after it could have this turn began: the thread was still busy with the pictures before)
	const double turnLateUs = dueUs != 0 ? static_cast<double>(std::max<int64_t>(0, entered - dueUs)) : 0.0;
	const int64_t turnLimitUs = (dueUs != 0 ? dueUs : entered)
			+ static_cast<int64_t>(intervalUs * (generating ? cadenceRatio_ : 1) + DisplayPacer::Slack(refreshUs));
	// (a display the pacer gave up is given another try after a while)
	if(pacer_.Off() && paceRetryUs_ != 0 && NowUs() >= paceRetryUs_)
	{
		paceRetryUs_ = 0;
		RestartPacer(0);
	}
	// (not once the pacer has given this display up: pictures then go exactly as
	// they did without it; nor without the display's clock, nor without the fence)
	const bool paceWanted = config.vsync && frameLatencyWaitable_ != nullptr && PaceOption("lock", 1.0) > 0.0 && !pacer_.Off();
	// (a clock that is missing for a few pictures, as happens when the statistics
	// start again, is not another way of showing pictures: those go as soon as they
	// are ready, and what the pacer knows is kept. Missing for two seconds, it is.)
	DisplayPacer::Clock shownClock;
	const bool shownWanted = generating && !displayPaced && fgPaceFits_ && paceWanted;
	if(shownWanted)
		shownClock = ReadDisplayClock(NowUs(), config.displayHz);
	const bool pacedShown = shownWanted && (shownClock.valid || clockMissing_ < kClockMissingMost) && EnsureDoneFence();
	int64_t heldUs = 0; // time pictures were kept back for their refresh: not the graphics card's doing
	// (what the pacer knew of the stream's pictures shown as they are is of another rhythm)
	if(pacedShown && paceMode_ != 2)
		RestartPacer(2);
	const int64_t headUs = generating ? static_cast<int64_t>(std::min(firstUs, headRoomUs)) : 0;
	// In step with the display, a picture is handed over once the graphics card has
	// made it (it says so itself: see EnsureDoneFence), never on the strength of how
	// long that usually takes. Called with the picture drawn and the device held;
	// the caller then sends the work to the card.
	bool doneArmed = false;
	const auto armDone = [&] {
		doneArmed = pacedShown && EnsureDoneFence();
		if(!doneArmed)
			return;
		ResetEvent(doneEvent_);
		context4_->Signal(doneFence_.get(), ++doneValue_);
		if(FAILED(doneFence_->SetEventOnCompletion(doneValue_, doneEvent_)))
			SetEvent(doneEvent_);
	};
	// (the same once the picture's work has been sent to the card, the device let go)
	const auto waitDone = [&] {
		if(doneArmed)
			WaitDone();
		doneArmed = false;
	};
	// Waits until the k-th picture shown for this one (0: the first) is to be handed
	// over: its slot, or, in step with the display, the instant that makes its refresh.
	double firstLatchUs = 0.0; // the refresh of the interval's first picture (0: none was chosen)
	double lastLatchUs = 0.0;  // ...and of the one last handed over
	// atOnce: the interval was cut short, this picture is shown as soon as can be.
	const auto waitForRefresh = [&](int k, bool atOnce = false) {
		const int64_t slotAtUs = atOnce ? NowUs() : cycleStart + headUs + static_cast<int64_t>(k * slotUs);
		if(!pacedShown)
		{
			WaitUntil(slotAtUs);
			return;
		}
		waitDone();
		DisplayPacer::Plan shownPlan;
		if(k > 0)
		{
			// (the statistics are read before each presentation: they tell of one
			// presentation at a time, and every picture shown is to be told of)
			const DisplayPacer::Clock again = ReadDisplayClock(NowUs(), config.displayHz);
			if(again.valid)
				shownClock = again;
		}
		const int64_t ready = NowUs();
		if(k == 0)
		{
			// (the stream's own cadence, the game's when it is followed: one such picture per picture of the game)
			shownPlan = pacer_.Schedule(ready, intervalUs * cadenceRatio_, shownClock, paceCapUs, turnLimitUs, turnLateUs);
			if(pacer_.TakeGaveUp())
				PacerGaveUp();
			firstLatchUs = shownPlan.latchUs;
			// (no refresh chosen, a picture that strays: its slot, as without the pacer)
			if(shownPlan.latchUs <= 0.0 && !shownPlan.cut)
				WaitUntil(slotAtUs);
		}
		else if(firstLatchUs > 0.0 && lastLatchUs > 0.0 && shownClock.valid)
		{
			// The refresh its slot makes after the first one's, and at least one after
			// the last one's (that very one when the interval was cut short).
			const double wanted = atOnce ? 0.0 : firstLatchUs + refreshesAfterFirst(k, shownClock.periodUs) * shownClock.periodUs;
			const double least = lastLatchUs + shownClock.periodUs;
			shownPlan = pacer_.Follow(std::max(wanted, least), ready, shownClock, turnLimitUs, least);
		}
		else
		{
			// (its slot, and no later than this thread can wait)
			WaitUntil(std::min(slotAtUs, std::max(turnLimitUs, ready)));
			shownPlan = pacer_.Follow(0.0, NowUs(), shownClock);
		}
		if(shownPlan.latestUs - shownPlan.presentAtUs >= 800)
			WaitAbout(shownPlan.presentAtUs);
		else
			WaitUntil(shownPlan.presentAtUs);
		// (kept back for its refresh: that wait is the display's rhythm, not the card's work)
		if(shownPlan.latchUs > 0.0)
		{
			lastLatchUs = shownPlan.latchUs;
			heldUs += std::max<int64_t>(0, NowUs() - ready);
		}
	};
	// (the pacer is told of each presentation: the statistics later say where it went)
	const auto tellPacer = [&] {
		UINT number = 0;
		if(SUCCEEDED(swapChain_->GetLastPresentCount(&number)))
			pacer_.Presented(number, lastPresentAskedUs_);
	};
	int64_t waitedUs = 0; // time spent outside the drawing itself (waiting for a slot, presenting)
	int picturesShown = 0;
	bool shotsTaken = false;
	bool rushed = false; // the interval was cut short: the next picture of the stream was already there
	bool rushedLate = false; // ...and it had not come early: the generated pictures were late
	// An interval is cut short after its k-th generated picture because the next
	// picture of the stream is there (due at `next`). That picture came early (two
	// at once from the network, a game that changes its cadence), or it came at its
	// time and the generated pictures were late: only then is the card too slow.
	// (When those times are not known: was the next generated picture already well
	// past its slot?)
	const auto cutShortLate = [&](int k, int64_t next) {
		if(dueUs == 0 || next == 0)
			return NowUs() - (cycleStart + headUs + static_cast<int64_t>(k * slotUs)) > static_cast<int64_t>(slotUs * 0.75);
		return static_cast<double>(next - dueUs) > intervalUs * cadenceRatio_ * 0.75;
	};
	// Pictures shown for this one this time: one fewer when the display sets the
	// pace and the pictures have fallen a refresh behind. That is a display showing
	// as many pictures as it has refreshes: each presentation waits for the one
	// before to be taken, and nothing brings the pictures back once they are late
	// (a picture of the stream that came late, a stream a hair faster than the
	// display): every picture after is shown a refresh later than it could be, then
	// two, until the next picture of the stream is there before the interval ends.
	// So the room for the interval's first presentation is waited for here, the
	// graphics card already at work: when it comes after the first picture could
	// have been made, had the work begun when this picture of the stream was due,
	// a refresh is being lost, and one picture fewer, evenly spread over the
	// interval, wins it back. (By less than a refresh and a quarter, not again for
	// half a second: a guess that was wrong must not cost a picture at every
	// interval.)
	int pictures = perPicture;
	if(generating && config.vsync && frameLatencyWaitable_)
	{
		const int64_t handed = NowUs();
		context->Flush();
		d3d.unlock();
		WaitForRoom(true);
		const int64_t room = NowUs();
		d3d.lock();
		// (the wait for the decoder to let go of the device is no drawing time either)
		waitedUs += NowUs() - handed;
		// (how long after the first picture could have been ready the display has room for it)
		const double spare = dueUs != 0 ? static_cast<double>(room - dueUs) - firstUs - 400.0 : 0.0;
		if(fgCatchUpHold_ > 0)
			fgCatchUpHold_--;
		const bool fewer = displayPaced && pictures > 1 && (spare > refreshUs * 1.25 || (spare > refreshUs * 0.25 && fgCatchUpHold_ == 0));
		if(fewer)
		{
			pictures--;
			fgCatchUpHold_ = 30;
		}
		if(TraceOn() && displayPaced)
			LogInfo("render", "Pace: the display has room {:.2f} ms after this picture was due (work handed over at {:.2f} ms, first picture {:.2f} ms): {:.2f} ms to spare{}",
					static_cast<double>(room - dueUs) / 1000.0, static_cast<double>(handed - dueUs) / 1000.0, firstUs / 1000.0, spare / 1000.0,
					fewer ? ", one picture fewer" : "");
	}
	if(generating)
	{
		frameGen_.SetDebugView(config.debugView == "fg:vectors" ? 1 : config.debugView == "fg:sides" ? 2 : config.debugView == "fg:fixed" ? 3 : 0);
		for(int j = 1; j < pictures; j++)
		{
			// (one of them is timed: they all cost the same)
			if(j == 1)
				BeginGpu(fgPictureTimer_);
			const bool made = frameGen_.Generate(static_cast<float>(j) / static_cast<float>(pictures), fgPicture_.view.get());
			if(j == 1)
				EndGpu(fgPictureTimer_);
			if(!made || !drawToWindow(fgPicture_))
				break;
			if(config.shotPhase == j && !shots.empty())
			{
				takeShots(fgPicture_);
				shotsTaken = true;
			}
			if(series)
				seriesShot(fgPicture_, j, pictures);
			const int64_t unlocked = NowUs();
			// (the graphics card starts on it now, not when it is presented; handing
			// the work over is counted with the presentation, as it always was)
			armDone();
			context->Flush();
			d3d.unlock();
			// The first one as soon as it can be ready, the others one slot after the
			// other; in step with the display, once it has taken the one before (the
			// graphics card is at work on this one meanwhile).
			waitForRefresh(j - 1);
			WaitForRoom(config.vsync);
			Present();
			if(pacedShown)
				tellPacer();
			picturesShown++;
			shownPictures_++;
			if(deviceLost_ || !running_)
				return;
			d3d.lock();
			waitedUs += NowUs() - unlocked;
			// Never behind the stream: when its next picture is already waiting (this
			// one came late, the network delivered two at once), the in-between
			// pictures left are given up and this picture is shown at once.
			if(cadenceRatio_ > 1)
			{
				// Following the game's cadence, the pictures that wait are expected:
				// copies of the one these lead to. They are taken and left alone, at
				// every slot (left in the queue, a copy would be pushed out by the
				// next picture and counted as a picture shown late). Anything else
				// cuts the interval short, like any picture that waits.
				if(NextPictureDue() && !SkipRepeatedPictures(width, height, tenBit, frame->format) && j + 1 < pictures)
				{
					rushed = true;
					// (the picture that cut it short was just taken: see SkipRepeatedPictures)
					rushedLate = cutShortLate(j, lastTakenDueUs_);
					break;
				}
			}
			else if(j + 1 < pictures && NextPictureDue())
			{
				rushed = true;
				rushedLate = cutShortLate(j, NextDueUs());
				break;
			}
		}
	}

	// (for the figures: the pictures of this interval that were not shown)
	if(generating)
		fgGivenUp_ += static_cast<uint64_t>(perPicture - 1 - picturesShown);
	if(!drawToWindow(shown))
		return;
	if(!shotsTaken && !shots.empty())
		takeShots(shown);
	if(series)
	{
		seriesShot(shown, 0, pictures);
		// (and, with the last one, what the generation costs the graphics card)
		if(seriesOffset / seriesStep == config.shotSeriesCount - 1)
			LogInfo("render", "Frame generation timers: motion {:.2f} ms, one picture {:.2f} ms", fgMotionTimer_.ms, fgPictureTimer_.ms);
	}
	// What the next interval starts from: this picture as shown, and its motion.
	if(fgFactor > 1)
	{
		if(frameGen_.Ready())
			frameGen_.End();
		if(EnsureTarget(fgPrevious_, outWidth, outHeight, false, shown.format))
		{
			context->CopyResource(fgPrevious_.texture.get(), shown.texture.get());
			fgHavePrevious_ = true;
			fgPreviousHdr_ = hdrOut;
		}
		else
			fgHavePrevious_ = false;
	}
	else if(fgHavePrevious_ || fgPrevious_.texture)
	{
		// Switched off: give the memory back, the generator's surfaces included, and
		// the motion estimator's unless DLSS still works from it.
		frameGen_.Release();
		if(!dlssInUse_ && !moduleInUse_)
		{
			motion_.Release();
			lastMotionUs_ = 0;
		}
		// (the coarser field was for generation that could not keep the pace: DLSS
		// alone gets the fine one back)
		motion_.SetLight(false);
		fgPrevious_ = {};
		fgPicture_ = {};
		fgHavePrevious_ = false;
	}
	const int64_t drawEnd = NowUs();
	if(reflexBegun_ && reflexMarkers_)
		reflex_.Marker(PSR_NV_REFLEX_RENDERSUBMIT_END, reflexFrame_);
	// In step with the display, each picture is shown at a refresh chosen for it
	// (see DisplayPacer): the graphics card starts on it now, and will say when it
	// has finished. (With frame generation the pictures of an interval got theirs
	// above, one after the other.)
	DisplayPacer::Clock clock;
	const bool streamWanted = fgFactor <= 1 && paceWanted;
	if(streamWanted)
		clock = ReadDisplayClock(NowUs(), config.displayHz);
	const bool paced = streamWanted && (clock.valid || clockMissing_ < kClockMissingMost) && EnsureDoneFence();
	if(paced)
	{
		ResetEvent(doneEvent_);
		context4_->Signal(doneFence_.get(), ++doneValue_);
		context->Flush();
		if(FAILED(doneFence_->SetEventOnCompletion(doneValue_, doneEvent_)))
			SetEvent(doneEvent_);
	}
	// (what the pacer knew is of another way of showing pictures; one that has given
	// this display up stays so until it is given another try: see PacerGaveUp)
	if(paced && paceMode_ != 1)
		RestartPacer(1);
	else if(!paced && !pacedShown && paceMode_ != 0 && !pacer_.Off())
		RestartPacer(0);
	if(pacedShown)
		armDone();
	if(generating)
		context->Flush();
	d3d.unlock();

	if(generating)
	{
		// A graphics card that cannot produce the pictures in time shows them late
		// and bunched: after a second and a half of that, one picture fewer. Late is
		// an interval cut short although the next picture of the stream came at its
		// time (counted as on time, a card too slow to reach the end of an interval
		// would never be given fewer pictures to make), one that had to give a
		// picture up to stay with the display, a turn that lasts longer, from its
		// beginning to the moment the display has room for its last presentation,
		// than the stream gives it (the turn's own length, not the time since its
		// picture was due: a picture of the stream that came late, or the wait behind
		// the interval before, is not the card's doing), or work that takes the card
		// nearly as long as the stream gives it.
		// (cut short: this picture at once, whatever its slot)
		waitForRefresh(pictures - 1, rushed);
		WaitForRoom(config.vsync);
		// (Against the stream's own rate when it is known: pictures that come more
		// slowly because the decoder waits for this very thread must not hide it.)
		const double streamUs = config.streamFps > 0 ? std::min(intervalUs, 1.0e6 / config.streamFps) : intervalUs;
		// (without the time its pictures were kept back for their refresh: that is the
		// display's rhythm, not work the card was late with)
		const double turnUs = static_cast<double>(NowUs() - entered - heldUs);
		// And the card's own account of its work for one picture of the stream, this
		// picture's upscaling included: nearly all the time the stream gives it, and
		// it cannot keep up, whatever this thread sees of it (presentations are
		// accepted before the card has finished; what backs up is the decoder, whose
		// pictures then come more slowly).
		const double cardUs = (upscaleGpuMs_ + (fgMotionTimer_.ms + (perPicture - 1) * fgPictureTimer_.ms) / cadenceRatio_) * 1000.0;
		const bool late = cardUs > streamUs * 0.92
				|| (rushed ? rushedLate : pictures < perPicture || turnUs > streamUs * cadenceRatio_ + std::min(1000.0, streamUs / fgFactor * 0.25));
		if(TraceOn())
			LogInfo("render", "Pace: this turn lasted {:.2f} ms of the {:.2f} ms the stream gives it, the card's work {:.2f} ms per picture of the stream{}",
					turnUs / 1000.0, streamUs * cadenceRatio_ / 1000.0, cardUs / 1000.0, late ? " (late)" : "");
		fgLateCycles_ = late ? fgLateCycles_ + 1 : std::max(0, fgLateCycles_ - 2);
		if(fgLateCycles_ > 90)
		{
			fgLateCycles_ = 0;
			if(!motion_.Light())
			{
				// First a motion field half as fine: less than half the work for about
				// the same pictures. (DLSS, when it runs, gets its motion from it too.)
				d3d.lock();
				motion_.SetLight(true);
				frameGen_.Reset();
				fgHavePrevious_ = false;
				d3d.unlock();
				LogInfo("render", "Frame generation x{} does not fit in the time between two pictures on this graphics card: a coarser motion field from now on",
						fgFactor);
			}
			else
			{
				fgCeiling_ = fgFactor - 1;
				fgSlowNotice_ = true;
				LogWarn("render", "Frame generation x{} does not fit in the time between two pictures on this graphics card: x{} from now on",
						fgFactor, fgCeiling_);
			}
		}
	}
	// (a no-op when the room was already waited for: before this picture was taken, or just above)
	WaitForRoom(config.vsync);
	// How long after its time this picture of the stream is presented: what the
	// generation really adds to the delay (measured, each interval; smoothed for
	// the figure shown).
	if(generating && dueUs != 0)
	{
		const int64_t waited = std::clamp<int64_t>(NowUs() - dueUs, 0, 250000);
		fgWaitSumUs_ += waited;
		fgWaitCount_++;
		const double ms = static_cast<double>(waited) / 1000.0;
		fgMeasuredDelayMs_ = fgMeasuredDelayMs_ <= 0.0 ? ms : fgMeasuredDelayMs_ * 0.95 + ms * 0.05;
		if(TraceOn())
			LogInfo("render", "Pace: presented {:.2f} ms after its time, after {} of {} generated pictures{}", ms, picturesShown, perPicture - 1, rushed ? " (cut short)" : "");
	}
	else if(!generating)
		fgMeasuredDelayMs_ = 0.0;

	// ---- in step with the display: this picture's refresh, and when to hand it over
	DisplayPacer::Plan plan;
	int64_t doneUs = 0;
	if(paced)
	{
		// (the graphics card tells when it has finished: an event, not a loop that asks)
		WaitDone();
		doneUs = NowUs();
		// The room the stream's irregularity may take: the least with the pacing
		// made for the shortest delay, more with the others (which already wait).
		plan = pacer_.Schedule(std::max(doneUs, dueUs), intervalUs, clock, paceCapUs, turnLimitUs, turnLateUs);
		if(pacer_.TakeGaveUp())
			PacerGaveUp();
		// (to the timer's own accuracy, a few tenths of a millisecond, when the picture
		// goes to the same refresh for a while yet: no need to watch the clock for it)
		if(plan.latestUs - plan.presentAtUs >= 800)
			WaitAbout(plan.presentAtUs);
		else
			WaitUntil(plan.presentAtUs);
		if(!running_)
			return;
	}
	Present(true);
	picturesShown++;
	shownPictures_++;
	if(paced || pacedShown)
	{
		tellPacer();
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
	// compares with what the screen showed. With frame generation: the same for the
	// stream's own picture, the last one shown of its interval.)
	if(TraceOn())
	{
		UINT number = 0;
		swapChain_->GetLastPresentCount(&number);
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
				clock.refreshUs, clock.periodUs, upscaleGpuMs_, pacer_.GetFigures().roomUs, intervalUs, number, traceSyncUs_, traceSyncCount_, tracePresentCount_,
				tracePresentRefresh_, pacer_.GetFigures().guardUs, pacer_.GetFigures().afterUs);
	}

	// ---- statistics
	const int64_t now = NowUs();
	// (without the presentations, which wait for the display when V-Sync is on,
	// nor the waits between generated pictures)
	const double cpuMs = static_cast<double>(drawEnd - drawStart - waitedUs) / 1000.0;
	renderMs_ = renderMs_ <= 0.0 ? cpuMs : renderMs_ * 0.9 + cpuMs * 0.1;
	presented_++;
	fpsWindowFrames_++;
	shownWindowPictures_ += picturesShown;
	if(fpsWindowStartUs_ == 0)
		fpsWindowStartUs_ = now;
	else if(now - fpsWindowStartUs_ >= 1000000)
	{
		fps_ = fpsWindowFrames_ * 1000000.0 / static_cast<double>(now - fpsWindowStartUs_);
		displayFps_ = shownWindowPictures_ * 1000000.0 / static_cast<double>(now - fpsWindowStartUs_);
		fpsWindowFrames_ = 0;
		shownWindowPictures_ = 0;
		fpsWindowStartUs_ = now;
	}
	fgFactorInUse_ = generating ? fgFactor : 1;
	// (for NVIDIA Reflex's watch: the card's own work on a picture of the stream
	// against the time the stream gives it)
	reflexCardBusy_ = ReflexWatch::CardBusy(
			(upscaleGpuMs_ + (generating ? (fgMotionTimer_.ms + (perPicture - 1) * fgPictureTimer_.ms) / cadenceRatio_ : 0.0)) * 1000.0, intervalUs);
	// What the generation adds to the delay: as measured above (it depends on what
	// the display takes, not only on the schedule), or, before anything is
	// measured, the slots before this picture and the shift of the interval.
	fgDelayMs_ = !generating ? 0.0 : fgMeasuredDelayMs_ > 0.0 ? fgMeasuredDelayMs_ : (static_cast<double>(headUs) + (perPicture - 1) * slotUs) / 1000.0;
	upscalerActive_ = !(method == "vsr_driver" && vsrJudgedInactive_);

	double jitterUs;
	{
		std::lock_guard lock(queueMutex_);
		jitterUs = jitterUs_;
	}
	std::lock_guard lock(stateMutex_);
	stats_.fps = fps_;
	stats_.displayFps = displayFps_ > 0 ? displayFps_ : fps_;
	stats_.frameGen = fgFactorInUse_;
	stats_.frameGenDelayMs = fgDelayMs_;
	// (per picture of the stream: a picture of the game is several of them)
	stats_.frameGenGpuMs = generating ? (sharedMotionMs_ + fgMotionTimer_.ms + (perPicture - 1) * fgPictureTimer_.ms) / cadenceRatio_ : 0.0;
	stats_.gameFps = fgFactor > 1 ? gameFps_ : 0.0;
	stats_.renderMs = renderMs_;
	stats_.upscaleMs = upscaleGpuMs_ - sharedMotionMs_;
	stats_.pacingDelayMs = jitterUs / 1000.0;
	stats_.framesPresented = presented_;
	stats_.picturesShown = shownPictures_;
	stats_.picturesGivenUp = fgGivenUp_;
	stats_.frameGenWaitUs = fgWaitSumUs_;
	stats_.frameGenWaits = fgWaitCount_;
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
	stats_.upscalerStill = method == "dlss" || method == "fsr" || method == "xess" ? upscalerStill_ : std::string();
	stats_.upscalerActive = upscalerActive_;
	stats_.reflex = reflexFlags_ != 0;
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
	// What the technology wrote is the picture from here on.
	std::swap(scaled_, temporal_);
	return true;
}

} // namespace psr
