// Checks what plays a capture card (app/src/capture), without a card:
//  - what each kind of pixels becomes, colour by colour, and what is done with a picture cut short;
//  - the way through DirectShow, with a pretend card that Windows lists like a real one
//    (tests/fake_card.cpp, registered for the current user while the checks run);
//  - the way through Media Foundation, with a pretend source of pictures;
//  - the sound: what an output of Windows plays (silence), taken as a card's sound is.
// Nothing is opened but these: no camera, no microphone.
//
//   psr_capture_check                  all of it (or one part: pictures, directshow, mf, sound)
//   psr_capture_check --register       lists the pretend card until --unregister (runs of Distalink)
//   psr_capture_check --list           what Windows has: video sources, and the sound inputs of each (opens nothing)
//   psr_capture_check --speed          how long a picture takes to read, for the large formats
#include "capture/CaptureSound.h"
#include "capture/CaptureVideo.h"
#include "util/Log.h"
#include "util/Strings.h"

#include <windows.h>

#include <audioclient.h>
#include <dbghelp.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mmdeviceapi.h>
#include <wil/com.h>
#include <wrl/implements.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <format>
#include <tuple>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace psr;

namespace {

constexpr wchar_t kFakeName[] = L"Distalink Test Capture HDMI";
constexpr wchar_t kFakeClass[] = L"{6F3A1D52-5B1E-4C0B-9A55-0D1571A114CA}";

void Check(bool condition, const std::string &message)
{
	if(!condition)
		throw std::runtime_error(message);
}

double Seconds()
{
	using namespace std::chrono;
	return duration<double>(steady_clock::now().time_since_epoch()).count();
}

/// A crash says where.
LONG CALLBACK OnCrash(EXCEPTION_POINTERS *what)
{
	if(what->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION && what->ExceptionRecord->ExceptionCode != EXCEPTION_STACK_OVERFLOW)
		return EXCEPTION_CONTINUE_SEARCH;
	std::printf("Crash %08lx, thread %lu:\n", what->ExceptionRecord->ExceptionCode, GetCurrentThreadId());
	SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
	SymInitialize(GetCurrentProcess(), nullptr, TRUE);
	void *stack[24];
	const USHORT depth = CaptureStackBackTrace(0, 24, stack, nullptr);
	for(USHORT i = 0; i < depth; i++)
	{
		alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 256];
		auto *symbol = reinterpret_cast<SYMBOL_INFO *>(room);
		symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
		symbol->MaxNameLen = 255;
		IMAGEHLP_LINE64 line{ sizeof(line) };
		DWORD64 far64 = 0;
		DWORD off = 0;
		const bool named = SymFromAddr(GetCurrentProcess(), reinterpret_cast<DWORD64>(stack[i]), &far64, symbol);
		const bool placed = SymGetLineFromAddr64(GetCurrentProcess(), reinterpret_cast<DWORD64>(stack[i]), &off, &line);
		std::printf("  %s (%s:%lu)\n", named ? symbol->Name : "?", placed ? line.FileName : "?", placed ? line.LineNumber : 0);
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

// ------------------------------------------------------------------- the pretend card in Windows

std::wstring ClassKey()
{
	return std::wstring(L"Software\\Classes\\CLSID\\") + kFakeClass;
}

std::wstring InstanceKey()
{
	return std::wstring(L"Software\\Classes\\CLSID\\{860BB310-5D01-11d0-BD3B-00A0C911CE86}\\Instance\\") + kFakeClass;
}

void SetValue(const std::wstring &key, const wchar_t *name, const std::wstring &value)
{
	RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

void Unregister()
{
	RegDeleteTreeW(HKEY_CURRENT_USER, ClassKey().c_str());
	RegDeleteTreeW(HKEY_CURRENT_USER, InstanceKey().c_str());
}

void Register()
{
	wchar_t path[MAX_PATH] = {};
	GetModuleFileNameW(nullptr, path, MAX_PATH);
	std::wstring dll = path;
	dll = dll.substr(0, dll.find_last_of(L'\\') + 1) + L"distalink_fake_card.dll";
	Check(GetFileAttributesW(dll.c_str()) != INVALID_FILE_ATTRIBUTES, "distalink_fake_card.dll is not beside this program");
	SetValue(ClassKey(), nullptr, kFakeName);
	SetValue(ClassKey() + L"\\InprocServer32", nullptr, dll);
	SetValue(ClassKey() + L"\\InprocServer32", L"ThreadingModel", L"Both");
	SetValue(InstanceKey(), L"FriendlyName", kFakeName);
	SetValue(InstanceKey(), L"CLSID", kFakeClass);
	// (one output of pictures: what the enumerator wants to know of a filter it lists)
	const BYTE data[] = { 2, 0, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	RegSetKeyValueW(HKEY_CURRENT_USER, InstanceKey().c_str(), L"FilterData", REG_BINARY, data, sizeof(data));
}

void Pretend(const char *plan)
{
	SetEnvironmentVariableA("DISTALINK_FAKE_CARD", plan);
}

// ------------------------------------------------------------------- the pictures

struct Colour
{
	int y, u, v;
};

/// The bars of the pretend card (see fake_card.cpp).
constexpr Colour kBars[8] = { { 235, 128, 128 }, { 219, 16, 138 }, { 188, 154, 16 }, { 173, 42, 26 }, { 78, 214, 230 }, { 63, 102, 240 }, { 32, 240, 118 }, { 16, 128, 128 } };

Colour Sample(const AVFrame *frame, int x, int y)
{
	if(frame->format == AV_PIX_FMT_P010LE)
	{
		const auto *luma = reinterpret_cast<const uint16_t *>(frame->data[0] + static_cast<ptrdiff_t>(y) * frame->linesize[0]);
		const auto *chroma = reinterpret_cast<const uint16_t *>(frame->data[1] + static_cast<ptrdiff_t>(y / 2) * frame->linesize[1]);
		return { luma[x] >> 8, chroma[x & ~1] >> 8, chroma[(x & ~1) + 1] >> 8 };
	}
	const uint8_t *chroma = frame->data[1] + static_cast<ptrdiff_t>(y / 2) * frame->linesize[1] + (x & ~1);
	return { frame->data[0][static_cast<ptrdiff_t>(y) * frame->linesize[0] + x], chroma[0], chroma[1] };
}

/// Any colour as the red, green and blue it is shown as.
void Shown(const AVFrame *frame, const Colour &c, double rgb[3])
{
	const bool hd = frame->colorspace != AVCOL_SPC_SMPTE170M && frame->colorspace != AVCOL_SPC_BT470BG;
	const bool full = frame->color_range == AVCOL_RANGE_JPEG;
	const double kr = hd ? 0.2126 : 0.299, kb = hd ? 0.0722 : 0.114, kg = 1 - kr - kb;
	const double y = full ? c.y / 255.0 : (c.y - 16) / 219.0, u = (c.u - 128) / (full ? 255.0 : 224.0), v = (c.v - 128) / (full ? 255.0 : 224.0);
	rgb[0] = y + 2 * (1 - kr) * v;
	rgb[1] = y - 2 * kb * (1 - kb) / kg * u - 2 * kr * (1 - kr) / kg * v;
	rgb[2] = y + 2 * (1 - kb) * u;
}

void CheckBars(const AVFrame *frame, const std::string &what, double tolerance)
{
	AVFrame hdtv{};
	hdtv.colorspace = AVCOL_SPC_BT709;
	hdtv.color_range = AVCOL_RANGE_MPEG;
	for(int bar = 0; bar < 8; bar++)
	{
		const int x = frame->width * (bar * 2 + 1) / 16;
		double seen[3], wanted[3];
		Shown(frame, Sample(frame, x, frame->height / 2), seen);
		Shown(&hdtv, kBars[bar], wanted);
		for(int i = 0; i < 3; i++)
			Check(std::abs(seen[i] - wanted[i]) < tolerance, std::format("{}: bar {} is ({:.3f}, {:.3f}, {:.3f}) and should be ({:.3f}, {:.3f}, {:.3f})", what, bar,
																	  seen[0], seen[1], seen[2], wanted[0], wanted[1], wanted[2]));
	}
}

/// The bars in RGB, as a card would give them.
void CheckRgb()
{
	const int w = 640, h = 360;
	for(const CapturePixels pixels : { CapturePixels::Bgra, CapturePixels::Rgb24 })
	{
		const int each = pixels == CapturePixels::Bgra ? 4 : 3;
		const size_t line = (static_cast<size_t>(w) * each + 3) & ~static_cast<size_t>(3);
		std::vector<uint8_t> data(line * h);
		static constexpr uint8_t kRgb[8][3] = { { 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 }, { 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 0, 0, 0 } };
		for(int y = 0; y < h; y++)
			for(int x = 0; x < w; x++)
				for(int i = 0; i < 3; i++)
					data[static_cast<size_t>(h - 1 - y) * line + static_cast<size_t>(x) * each + i] = y < 8 ? 255 : kRgb[x * 8 / w][2 - i];
		CapturePicture picture;
		Check(picture.Open({ w, h, 60, 1, pixels }, {}), "RGB is refused");
		AVFrame *frame = picture.Convert(data.data(), data.size(), -static_cast<ptrdiff_t>(line));
		Check(frame != nullptr, "no picture from RGB");
		CheckBars(frame, CapturePixelsName(pixels), 0.02);
		Check(Sample(frame, w - 8, 2).y > 200 && Sample(frame, w - 8, h - 3).y < 30, "an RGB picture is upside down");
		// Its levels: all of them become 16 to 235, unless the user says that it is what they are.
		for(const auto &[word, black, white] : { std::tuple{ "auto", 30, 218 }, std::tuple{ "limited", 16, 235 }, std::tuple{ "full", 30, 218 } })
		{
			std::vector<uint8_t> greys(static_cast<size_t>(w) * h * each, 16);
			std::fill(greys.begin() + static_cast<std::ptrdiff_t>(greys.size() / 2), greys.end(), static_cast<uint8_t>(235));
			CapturePicture levels;
			Check(levels.Open({ w, h, 60, 1, pixels }, {}), "RGB is refused");
			levels.SetColours(word, "auto");
			AVFrame *seen = levels.Convert(greys.data(), greys.size(), w * each);
			Check(seen && std::abs(Sample(seen, 8, 2).y - black) <= 2 && std::abs(Sample(seen, 8, h - 3).y - white) <= 2 && seen->color_range == AVCOL_RANGE_MPEG,
					std::format("the levels of an RGB picture ({}): {} and {}", word, seen ? Sample(seen, 8, 2).y : -1, seen ? Sample(seen, 8, h - 3).y : -1));
			av_frame_free(&seen);
		}
		av_frame_free(&frame);
	}
}

void CheckCutShort()
{
	CapturePicture picture;
	std::vector<uint8_t> data(1920 * 1080 * 4, 0x80);
	for(const CapturePixels pixels : { CapturePixels::Nv12, CapturePixels::P010, CapturePixels::I420, CapturePixels::Yuy2, CapturePixels::Uyvy, CapturePixels::Bgra })
	{
		Check(picture.Open({ 1920, 1080, 60, 1, pixels }, {}), "a usual format is refused");
		const size_t whole = pixels == CapturePixels::P010 ? 1920 * 1080 * 3 : pixels == CapturePixels::Bgra ? 1920 * 1080 * 4 : pixels == CapturePixels::Nv12 || pixels == CapturePixels::I420 ? 1920 * 1080 * 3 / 2 : 1920 * 1080 * 2;
		AVFrame *frame = picture.Convert(data.data(), whole - 5000, 0);
		Check(!frame, std::format("a {} picture cut short is shown", CapturePixelsName(pixels)));
		frame = picture.Convert(data.data(), whole, 0);
		Check(frame != nullptr, std::format("a whole {} picture is refused", CapturePixelsName(pixels)));
		av_frame_free(&frame);
		Check(!picture.Convert(nullptr, 0, 0) && !picture.Convert(data.data(), whole, 100), "a picture that is none");
	}
	Check(picture.Open({ 1920, 1080, 60, 1, CapturePixels::Mjpeg }, {}), "MJPEG is refused");
	Check(!picture.Convert(data.data(), 50000, 0), "noise read as a compressed picture");
	Check(!picture.Open({ 1921, 1080, 60, 1, CapturePixels::Nv12 }, {}), "an odd width is taken");
}

/// 1088 lines written where 1080 are seen, the colours after all of them.
void CheckPadded()
{
	const int w = 1920, h = 1080, written = 1088;
	std::vector<uint8_t> data(static_cast<size_t>(w) * written * 3 / 2, 16);
	std::fill(data.begin() + static_cast<ptrdiff_t>(w) * written, data.end(), static_cast<uint8_t>(200));
	CapturePicture picture;
	Check(picture.Open({ w, h, 60, 1, CapturePixels::Nv12 }, {}), "NV12 is refused");
	AVFrame *frame = picture.Convert(data.data(), data.size(), 0);
	Check(frame && Sample(frame, 100, 0).u == 200 && Sample(frame, 100, h - 1).u == 200 && Sample(frame, 100, h - 1).y == 16, "the colours of a padded picture are taken from its last lines");
	av_frame_free(&frame);
}

void CheckColours()
{
	CapturePicture picture;
	std::vector<uint8_t> data(1920 * 1080 * 3, 0x80);
	const auto frameOf = [&](CapturePixels pixels, int height, const CaptureColours &said) {
		Check(picture.Open({ 1920, height, 60, 1, pixels }, said), "a usual format is refused");
		AVFrame *frame = picture.Convert(data.data(), static_cast<size_t>(1920) * height * (pixels == CapturePixels::P010 ? 3 : 2), 0);
		Check(frame != nullptr, "a usual picture is refused");
		return frame;
	};
	CaptureColours said;
	AVFrame *frame = frameOf(CapturePixels::Nv12, 1080, said);
	Check(frame->color_range == AVCOL_RANGE_MPEG && frame->colorspace == AVCOL_SPC_BT709 && frame->color_trc != AVCOL_TRC_SMPTE2084, "a card that says nothing: HD television's colours");
	av_frame_free(&frame);
	said.matrix = CaptureColours::Matrix::Bt2020;
	said.range = CaptureColours::Range::Full;
	frame = frameOf(CapturePixels::Yuy2, 1080, said);
	Check(frame->color_range == AVCOL_RANGE_JPEG && frame->colorspace == AVCOL_SPC_BT2020_NCL, "what the card says is not followed");
	av_frame_free(&frame);
	// What Windows says of any USB device that says nothing: only true of a small picture.
	said.matrix = CaptureColours::Matrix::Bt601;
	said.range = CaptureColours::Range::Limited;
	frame = frameOf(CapturePixels::Yuy2, 1080, said);
	Check(frame->color_range == AVCOL_RANGE_MPEG && frame->colorspace == AVCOL_SPC_BT709, "an HD picture is shown in the colours of television's old standard");
	av_frame_free(&frame);
	frame = frameOf(CapturePixels::Yuy2, 480, said);
	Check(frame->colorspace == AVCOL_SPC_SMPTE170M, "a small picture is not in its own colours");
	av_frame_free(&frame);
	said.range = CaptureColours::Range::Full;
	picture.SetColours("limited", "709");
	frame = frameOf(CapturePixels::Yuy2, 1080, said);
	Check(frame->color_range == AVCOL_RANGE_MPEG && frame->colorspace == AVCOL_SPC_BT709, "the user's word does not win");
	av_frame_free(&frame);
	// 10 bits: HDR, unless the user says it is the colours of an SDR picture.
	frame = frameOf(CapturePixels::P010, 1080, {});
	Check(frame->color_trc != AVCOL_TRC_SMPTE2084, "10 bits said to be BT.709 are shown as HDR");
	av_frame_free(&frame);
	picture.SetColours("auto", "auto");
	frame = frameOf(CapturePixels::P010, 1080, {});
	Check(frame->color_trc == AVCOL_TRC_SMPTE2084 && frame->colorspace == AVCOL_SPC_BT2020_NCL, "10 bits are not shown as HDR");
	av_frame_free(&frame);
}

// ------------------------------------------------------------------- what a card hands over

struct Seen
{
	std::mutex mutex;
	std::condition_variable there;
	CapturePicture picture;
	std::string range = "auto", matrix = "auto";
	CapturePlaces places;
	CaptureFormat format;
	AVFrame *last = nullptr;
	int pictures = 0;
	int unread = 0;
	int64_t place = -1;
	std::vector<double> times;
	uint32_t channels = 0, rate = 0;
	size_t soundFrames = 0;
	int loudest = 0;
	CaptureProblem lost = CaptureProblem::None;

	~Seen() { av_frame_free(&last); }

	CaptureVideo::Taker Taker()
	{
		CaptureVideo::Taker taker;
		taker.format = [this](const CaptureFormat &now, const CaptureColours &colours) {
			std::lock_guard lock(mutex);
			format = now;
			picture.Open(now, colours);
			places.Start(now.Fps());
		};
		taker.picture = [this](const uint8_t *data, size_t size, ptrdiff_t stride, int64_t timeUs) {
			std::lock_guard lock(mutex);
			place = places.Next(timeUs);
			times.push_back(Seconds());
			AVFrame *frame = picture.Convert(data, size, stride);
			if(!frame)
				unread++;
			else
			{
				pictures++;
				av_frame_free(&last);
				last = frame;
			}
			there.notify_all();
		};
		taker.soundFormat = [this](uint32_t c, uint32_t r) {
			std::lock_guard lock(mutex);
			channels = c;
			rate = r;
		};
		taker.sound = [this](const int16_t *pcm, size_t frames) {
			std::lock_guard lock(mutex);
			soundFrames += frames;
			for(size_t i = 0; i < frames * channels; i++)
				loudest = std::max(loudest, std::abs(static_cast<int>(pcm[i])));
		};
		taker.lost = [this](CaptureProblem why) {
			std::lock_guard lock(mutex);
			lost = why;
			there.notify_all();
		};
		return taker;
	}
};

/// Runs a card until it has given that many pictures, or stopped, or that long.
void Play(CaptureVideo &video, Seen &seen, int pictures, double seconds)
{
	const double until = Seconds() + seconds;
	while(Seconds() < until)
	{
		video.Poll();
		std::unique_lock lock(seen.mutex);
		if(seen.pictures >= pictures || seen.lost != CaptureProblem::None)
			return;
		seen.there.wait_for(lock, std::chrono::milliseconds(20));
	}
}

const CaptureDevice &FakeCard(std::vector<CaptureDevice> &devices)
{
	devices = ListCaptureDevices();
	const auto found = std::find_if(devices.begin(), devices.end(), [](const CaptureDevice &device) { return device.name == Narrow(kFakeName); });
	Check(found != devices.end(), "Windows does not list the pretend card");
	return *found;
}

void CheckDirectShow()
{
	std::vector<CaptureDevice> devices;
	Pretend("formats=1920x1080@60:NV12");
	const CaptureDevice device = FakeCard(devices);
	Check(device.card && device.path.empty() && !device.id.empty(), "the pretend card is not taken for a card");
	Check(FindCaptureDevice(devices, device.id, "") && !FindCaptureDevice(devices, "usb#vid_0fd9&pid_0001#1", "Nothing"), "a card is not found by its id");

	// Each kind of pixels, as shown.
	for(const char *kind : { "NV12", "I420", "YV12", "YUY2", "UYVY", "RGB32", "RGB24", "MJPEG", "P010" })
	{
		Pretend(std::format("formats=1280x720@60:{}", kind).c_str());
		CaptureProblem problem = CaptureProblem::None;
		const auto video = OpenCaptureCard(device, false, problem);
		Check(video && std::string(video->Way()) == "DirectShow", std::format("the card does not open ({})", kind));
		const auto format = BestCaptureFormat(video->Formats());
		Check(format && format->Id() == std::format("1280x720@60:{}", kind), std::format("the card's {} is not understood", kind));
		Seen seen;
		Check(video->Start(*format, false, seen.Taker()) == CaptureProblem::None, std::format("{} does not start", kind));
		Play(*video, seen, 10, 5);
		video->Close();
		Check(seen.pictures >= 10 && seen.unread == 0, std::format("{} pictures of {} in five seconds, {} unread", seen.pictures, kind, seen.unread));
		Check(seen.last->width == 1280 && seen.last->height == 720, "not the size asked for");
		if(std::string(kind) != "P010")
			CheckBars(seen.last, kind, std::string(kind) == "MJPEG" ? 0.05 : 0.02);
		else
			Check(Sample(seen.last, 40, 300).y == 235 && Sample(seen.last, 900, 300).v == 240, "P010 is not what the card sent");
	}
	std::printf("  every kind of pixels, through DirectShow\n");

	// Its pace, what is missing from it, its sound.
	Pretend("formats=3840x2160@60:NV12,1920x1080@120:NV12,1920x1080@60:YUY2,1920x1080@60:MJPEG;skip=50;sound=1");
	{
		CaptureProblem problem = CaptureProblem::None;
		const auto video = OpenCaptureCard(device, false, problem);
		Check(video && video->Formats().size() == 4 && video->HasSound(), "the card's offers are not all there");
		const auto fast = ChooseCaptureFormat(video->Formats(), "1920x1080@120:NV12");
		Check(fast && fast->RoundFps() == 120, "120 pictures per second are not offered");
		Seen seen;
		Check(video->Start(*fast, true, seen.Taker()) == CaptureProblem::None, "the card does not start with its sound");
		Play(*video, seen, 240, 5);
		video->Close();
		const double took = seen.times.back() - seen.times.front();
		const double rate = static_cast<double>(seen.place) / took;
		Check(seen.pictures >= 240 && std::abs(rate - 120.0) < 3.0, std::format("{:.1f} places per second instead of 120", rate));
		Check(seen.places.Missing() >= 4 && seen.places.Missing() <= 5, std::format("{} missing pictures seen, of one in fifty", seen.places.Missing()));
		Check(seen.channels == 2 && seen.rate == 48000 && std::abs(static_cast<double>(seen.soundFrames) / took - 48000.0) < 3000.0, "the card's sound does not come");
		Check(seen.loudest > 1400 && seen.loudest < 1600, "the card's sound is not what it plays");
		const int before = seen.pictures;
		Sleep(100);
		Check(seen.pictures == before, "pictures come after the end");
	}
	std::printf("  120 pictures per second, missing ones, sound with the pictures\n");

	// A driver that says more than it has: sizes it cannot do, and a rate it does not keep.
	Pretend("formats=1920x1080@60:NV12,1280x720@60:NV12;range=1;slow=30");
	{
		CaptureProblem problem = CaptureProblem::None;
		const auto video = OpenCaptureCard(device, false, problem);
		Check(video != nullptr, "the card does not open");
		const auto best = BestCaptureFormat(video->Formats());
		Check(best && best->Id() == "1920x1080@60:NV12", "a size the card does not list is chosen: " + (best ? best->Id() : std::string("none")));
		Check(ChooseCaptureFormat(video->Formats(), "1920x1080@30:NV12")->RoundFps() == 30, "the rates between the slowest and the fastest are not offered");
		Seen seen;
		Check(video->Start(*best, false, seen.Taker()) == CaptureProblem::None, "the card does not start");
		Play(*video, seen, 45, 5);
		video->Close();
		Check(seen.pictures >= 45 && seen.format.RoundFps() == 30 && seen.places.Missing() == 0, std::format("a card at 30 that was asked for 60 is taken for one at {}, {} missing", seen.format.RoundFps(), seen.places.Missing()));
	}
	std::printf("  a driver that says more than it has\n");

	// Unplugged, in use, taken again.
	Pretend("formats=1920x1080@60:NV12;lose=20");
	{
		CaptureProblem problem = CaptureProblem::None;
		const auto video = OpenCaptureCard(device, false, problem);
		Seen seen;
		Check(video && video->Start(video->Formats().front(), false, seen.Taker()) == CaptureProblem::None, "the card does not start");
		Play(*video, seen, 1000, 5);
		video->Close();
		Check(seen.lost == CaptureProblem::Gone && seen.pictures == 20, "an unplugged card is not seen as such");
	}
	Pretend("formats=1920x1080@60:NV12;busy=1");
	{
		CaptureProblem problem = CaptureProblem::None;
		const auto video = OpenCaptureCard(device, false, problem);
		Seen seen;
		Check(video && video->Start(video->Formats().front(), false, seen.Taker()) == CaptureProblem::InUse, "a card in use is not seen as such");
	}
	Pretend("formats=1920x1080@60:NV12");
	for(int i = 0; i < 15; i++)
	{
		CaptureProblem problem = CaptureProblem::None;
		const auto video = OpenCaptureCard(device, false, problem);
		Seen seen;
		Check(video && video->Start(video->Formats().front(), false, seen.Taker()) == CaptureProblem::None, "the card does not start again");
		Play(*video, seen, 2, 3);
		if(i % 2)
			video->Close(); // (else closed by its destruction)
		Check(seen.pictures >= 2, "nothing comes the next time");
	}
	std::printf("  unplugged, in use, taken again fifteen times\n");
}

// ------------------------------------------------------------------- a source of Media Foundation

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

/// Pictures at a steady pace, as a USB card gives them: NV12, one block per picture.
class FakeSource;

class FakeStream final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Microsoft::WRL::ChainInterfaces<IMFMediaStream, IMFMediaEventGenerator>>
{
public:
	HRESULT RuntimeClassInitialize(IMFMediaSource *source, IMFStreamDescriptor *descriptor)
	{
		source_ = source;
		descriptor_ = descriptor;
		return MFCreateEventQueue(&events_);
	}

	IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override { return events_->BeginGetEvent(callback, state); }
	IFACEMETHODIMP EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **event) override { return events_->EndGetEvent(result, event); }
	IFACEMETHODIMP GetEvent(DWORD flags, IMFMediaEvent **event) override { return events_->GetEvent(flags, event); }
	IFACEMETHODIMP QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT *with) override
	{
		return events_->QueueEventParamVar(type, extended, status, with);
	}
	IFACEMETHODIMP GetMediaSource(IMFMediaSource **out) override { return source_ ? source_.CopyTo(out) : MF_E_SHUTDOWN; }
	IFACEMETHODIMP GetStreamDescriptor(IMFStreamDescriptor **out) override { return descriptor_.CopyTo(out); }
	IFACEMETHODIMP RequestSample(IUnknown *token) override
	{
		{
			std::lock_guard lock(mutex_);
			asked_.push_back(token);
		}
		wake_.notify_all();
		return S_OK;
	}

	void Begin(int width, int height, double fps, int lose)
	{
		running_ = true;
		thread_ = std::thread([=, this] { Run(width, height, fps, lose); });
	}
	void End()
	{
		running_ = false;
		wake_.notify_all();
		if(thread_.joinable())
			thread_.join();
		events_->Shutdown();
		source_.Reset();
	}

private:
	void Run(int width, int height, double fps, int lose)
	{
		const DWORD bytes = static_cast<DWORD>(width * height * 3 / 2);
		const double start = Seconds();
		for(int64_t number = 0; running_; number++)
		{
			const double when = static_cast<double>(number) / fps;
			while(running_ && Seconds() - start < when)
				Sleep(1);
			if(lose && number == lose)
			{
				events_->QueueEventParamVar(MEError, GUID_NULL, MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED, nullptr);
				return;
			}
			ComPtr<IUnknown> token;
			{
				std::unique_lock lock(mutex_);
				// (nobody asks: that picture is lost, as with a real card)
				if(asked_.empty())
					continue;
				token = asked_.front();
				asked_.pop_front();
			}
			ComPtr<IMFMediaBuffer> buffer;
			ComPtr<IMFSample> sample;
			BYTE *data = nullptr;
			if(FAILED(MFCreateMemoryBuffer(bytes, &buffer)) || FAILED(MFCreateSample(&sample)) || FAILED(buffer->Lock(&data, nullptr, nullptr)))
				return;
			for(int x = 0; x < width; x++)
				data[x] = static_cast<BYTE>(kBars[x * 8 / width].y);
			for(int x = 0; x < width; x += 2)
			{
				data[width * height + x] = static_cast<BYTE>(kBars[x * 8 / width].u);
				data[width * height + x + 1] = static_cast<BYTE>(kBars[x * 8 / width].v);
			}
			for(int y = 1; y < height; y++)
				std::memcpy(data + static_cast<size_t>(y) * width, data, static_cast<size_t>(width));
			for(int y = 1; y < height / 2; y++)
				std::memcpy(data + static_cast<size_t>(height + y) * width, data + static_cast<size_t>(height) * width, static_cast<size_t>(width));
			buffer->Unlock();
			buffer->SetCurrentLength(bytes);
			sample->AddBuffer(buffer.Get());
			sample->SetSampleTime(static_cast<LONGLONG>(when * 1.0e7));
			sample->SetSampleDuration(static_cast<LONGLONG>(1.0e7 / fps));
			if(token)
				sample->SetUnknown(MFSampleExtension_Token, token.Get());
			events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
		}
	}

	ComPtr<IMFMediaEventQueue> events_;
	ComPtr<IMFMediaSource> source_;
	ComPtr<IMFStreamDescriptor> descriptor_;
	std::mutex mutex_;
	std::condition_variable wake_;
	std::deque<ComPtr<IUnknown>> asked_;
	std::atomic<bool> running_{ false };
	std::thread thread_;
};

class FakeSource final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Microsoft::WRL::ChainInterfaces<IMFMediaSource, IMFMediaEventGenerator>>
{
public:
	/// lose: unplugged after that many pictures.
	HRESULT RuntimeClassInitialize(int lose)
	{
		lose_ = lose;
		HRESULT hr = MFCreateEventQueue(&events_);
		std::vector<ComPtr<IMFMediaType>> types;
		struct
		{
			UINT32 w, h, rate, per;
			GUID kind;
		} const offers[] = { { 1920, 1080, 30, 1, MFVideoFormat_YUY2 }, { 1920, 1080, 60000, 1001, MFVideoFormat_NV12 }, { 1920, 1080, 60, 1, MFVideoFormat_NV12 },
			{ 3840, 2160, 60, 1, MFVideoFormat_MJPG }, { 1280, 720, 60, 1, MFVideoFormat_H264 } };
		for(const auto &offer : offers)
		{
			ComPtr<IMFMediaType> type;
			MFCreateMediaType(&type);
			type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
			type->SetGUID(MF_MT_SUBTYPE, offer.kind);
			MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, offer.w, offer.h);
			MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, offer.rate, offer.per);
			MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
			type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
			type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
			type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601); // (as Windows does for a USB device that says nothing)
			types.push_back(type);
		}
		std::vector<IMFMediaType *> raw;
		for(const auto &type : types)
			raw.push_back(type.Get());
		if(SUCCEEDED(hr))
			hr = MFCreateStreamDescriptor(0, static_cast<DWORD>(raw.size()), raw.data(), &descriptor_);
		ComPtr<IMFMediaTypeHandler> handler;
		if(SUCCEEDED(hr))
			hr = descriptor_->GetMediaTypeHandler(&handler);
		if(SUCCEEDED(hr))
			hr = handler->SetCurrentMediaType(raw[0]);
		if(SUCCEEDED(hr))
			hr = MFCreatePresentationDescriptor(1, descriptor_.GetAddressOf(), &presentation_);
		if(SUCCEEDED(hr))
			hr = presentation_->SelectStream(0);
		return hr;
	}

	IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override { return events_->BeginGetEvent(callback, state); }
	IFACEMETHODIMP EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **event) override { return events_->EndGetEvent(result, event); }
	IFACEMETHODIMP GetEvent(DWORD flags, IMFMediaEvent **event) override { return events_->GetEvent(flags, event); }
	IFACEMETHODIMP QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT *with) override
	{
		return events_->QueueEventParamVar(type, extended, status, with);
	}
	IFACEMETHODIMP GetCharacteristics(DWORD *out) override
	{
		*out = MFMEDIASOURCE_IS_LIVE;
		return S_OK;
	}
	IFACEMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor **out) override { return presentation_->Clone(out); }
	IFACEMETHODIMP Start(IMFPresentationDescriptor *presentation, const GUID *, const PROPVARIANT *) override
	{
		BOOL selected = FALSE;
		ComPtr<IMFStreamDescriptor> descriptor;
		ComPtr<IMFMediaTypeHandler> handler;
		ComPtr<IMFMediaType> type;
		HRESULT hr = presentation->GetStreamDescriptorByIndex(0, &selected, &descriptor);
		if(SUCCEEDED(hr))
			hr = descriptor->GetMediaTypeHandler(&handler);
		if(SUCCEEDED(hr))
			hr = handler->GetCurrentMediaType(&type);
		UINT32 width = 0, height = 0, rate = 0, per = 1;
		if(SUCCEEDED(hr))
			hr = MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height);
		if(SUCCEEDED(hr))
			hr = MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &rate, &per);
		if(SUCCEEDED(hr))
			hr = Microsoft::WRL::MakeAndInitialize<FakeStream>(&stream_, this, descriptor.Get());
		if(FAILED(hr))
			return hr;
		events_->QueueEventParamUnk(MENewStream, GUID_NULL, S_OK, stream_.Get());
		PROPVARIANT start{};
		start.vt = VT_I8;
		events_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &start);
		stream_->QueueEvent(MEStreamStarted, GUID_NULL, S_OK, &start);
		stream_->Begin(static_cast<int>(width), static_cast<int>(height), static_cast<double>(rate) / per, lose_);
		return S_OK;
	}
	IFACEMETHODIMP Stop() override { return S_OK; }
	IFACEMETHODIMP Pause() override { return S_OK; }
	IFACEMETHODIMP Shutdown() override
	{
		if(stream_)
			stream_->End();
		stream_.Reset();
		if(!down_.exchange(true))
			events_->Shutdown();
		return S_OK;
	}

private:
	int lose_ = 0;
	std::atomic<bool> down_{ false };
	ComPtr<IMFMediaEventQueue> events_;
	ComPtr<IMFStreamDescriptor> descriptor_;
	ComPtr<IMFPresentationDescriptor> presentation_;
	ComPtr<FakeStream> stream_;
};

void CheckMediaFoundation()
{
	Check(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)), "Media Foundation does not start");
	for(int turn = 0; turn < 6; turn++)
	{
		const int lose = turn == 5 ? 30 : 0;
		ComPtr<FakeSource> source;
		Check(SUCCEEDED(Microsoft::WRL::MakeAndInitialize<FakeSource>(&source, lose)), "the pretend source cannot be made");
		const auto video = MakeMediaFoundationCapture(source.Get());
		Check(video->Open({ "x", "x", "x", "x", true }) == CaptureProblem::None, "Media Foundation does not open the source");
		Check(video->Formats().size() == 4, std::format("{} formats read, of the four that can be", video->Formats().size()));
		const auto best = BestCaptureFormat(video->Formats());
		Check(best && best->Id() == "1920x1080@60:NV12", "not the best format");
		Seen seen;
		Check(video->Start(*best, false, seen.Taker()) == CaptureProblem::None, "Media Foundation does not start");
		Play(*video, seen, turn == 0 ? 120 : lose ? 1000 : 5, 5);
		video->Close();
		if(lose)
			Check(seen.lost == CaptureProblem::Gone && seen.pictures >= 25, "an unplugged USB card is not seen as such");
		else
			Check(seen.pictures >= (turn == 0 ? 120 : 5) && seen.unread == 0, std::format("{} pictures through Media Foundation", seen.pictures));
		CheckBars(seen.last, "Media Foundation", 0.02);
		if(turn == 0)
		{
			const double rate = static_cast<double>(seen.times.size() - 1) / (seen.times.back() - seen.times.front());
			Check(rate > 57.0 && rate < 62.0, std::format("{:.1f} pictures per second through Media Foundation", rate));
			Check(seen.places.Missing() <= 1, std::format("{} pictures missing through Media Foundation", seen.places.Missing()));
		}
	}
	MFShutdown();
}

// ------------------------------------------------------------------- the sound

void CheckSound()
{
	// An output of Windows that plays silence meanwhile: what it plays is then a sound input like any other.
	const auto enumerator = wil::CoCreateInstanceNoThrow<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator));
	wil::com_ptr<IMMDevice> device;
	wil::com_ptr<IAudioClient> client;
	wil::com_ptr<IAudioRenderClient> render;
	wil::unique_cotaskmem_string id;
	wil::unique_cotaskmem_ptr<WAVEFORMATEX> mix;
	HRESULT hr = enumerator ? enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device) : E_FAIL;
	if(SUCCEEDED(hr))
		hr = device->GetId(&id);
	if(SUCCEEDED(hr))
		hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.put_void());
	if(SUCCEEDED(hr))
		hr = client->GetMixFormat(wil::out_param(mix));
	if(SUCCEEDED(hr))
		hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, mix.get(), nullptr);
	if(SUCCEEDED(hr))
		hr = client->GetService(IID_PPV_ARGS(&render));
	if(FAILED(hr))
	{
		std::printf("  no sound output here (%s): not checked\n", HresultText(hr).c_str());
		return;
	}
	UINT32 room = 0;
	client->GetBufferSize(&room);
	const auto silence = [&] {
		UINT32 filled = 0;
		BYTE *data = nullptr;
		if(SUCCEEDED(client->GetCurrentPadding(&filled)) && filled < room && SUCCEEDED(render->GetBuffer(room - filled, &data)))
			render->ReleaseBuffer(room - filled, AUDCLNT_BUFFERFLAGS_SILENT);
	};
	silence();
	client->Start();

	std::atomic<size_t> frames{ 0 };
	std::atomic<uint32_t> rate{ 0 }, channels{ 0 };
	CaptureSound sound;
	sound.Open(Narrow(id.get()), { [&](uint32_t c, uint32_t r) { channels = c; rate = r; }, [&](const int16_t *, size_t n) { frames += n; } }, { .played = true });
	double start = 0;
	size_t before = 0;
	const double until = Seconds() + 4;
	while(Seconds() < until && !sound.Failed())
	{
		silence();
		Sleep(20);
		if(start == 0 && frames > 0)
		{
			start = Seconds();
			before = frames;
		}
		if(start != 0 && Seconds() - start > 1.0)
			break;
	}
	const double took = Seconds() - start;
	const double each = static_cast<double>(frames - before) / took;
	Check(!sound.Failed() && start != 0, "the sound does not come");
	Check(channels >= 1 && rate >= 8000 && std::abs(each - rate) < rate * 0.05, std::format("{:.0f} samples per second instead of {}", each, rate.load()));
	sound.Close();
	const size_t last = frames;
	Sleep(50);
	Check(frames == last, "sound comes after the end");
	client->Stop();
	sound.Open("no such input", { [](uint32_t, uint32_t) {}, [](const int16_t *, size_t) {} }, {});
	for(int i = 0; i < 100 && !sound.Failed(); i++)
		Sleep(10);
	Check(sound.Failed(), "an input that is not there does not fail");
}

void Speed()
{
	struct Case
	{
		CaptureFormat format;
		size_t bytes;
	};
	for(const Case &one : { Case{ { 1920, 1080, 60, 1, CapturePixels::Nv12 }, 1920 * 1080 * 3 / 2 }, Case{ { 1920, 1080, 60, 1, CapturePixels::Yuy2 }, 1920 * 1080 * 2 },
				 Case{ { 3840, 2160, 60, 1, CapturePixels::Nv12 }, 3840 * 2160 * 3 / 2 }, Case{ { 3840, 2160, 60, 1, CapturePixels::P010 }, 3840 * 2160 * 3 },
				 Case{ { 3840, 2160, 60, 1, CapturePixels::Yuy2 }, 3840 * 2160 * 2 }, Case{ { 3840, 2160, 60, 1, CapturePixels::Bgra }, 3840 * 2160 * 4 } })
	{
		std::vector<std::vector<uint8_t>> data(4, std::vector<uint8_t>(one.bytes, 0x55));
		CapturePicture picture;
		picture.Open(one.format, {});
		AVFrame *held[3] = {};
		double worst = 0, sum = 0;
		constexpr int kTurns = 200;
		for(int i = 0; i < kTurns; i++)
		{
			const double start = Seconds();
			AVFrame *frame = picture.Convert(data[static_cast<size_t>(i) % 4].data(), one.bytes, 0);
			const double took = (Seconds() - start) * 1000.0;
			sum += took;
			if(i > 10)
				worst = std::max(worst, took);
			av_frame_free(&held[i % 3]);
			held[i % 3] = frame;
		}
		for(AVFrame *&frame : held)
			av_frame_free(&frame);
		std::printf("%-22s %.2f ms on average, %.2f at worst\n", one.format.Id().c_str(), sum / kTurns, worst);
	}
	for(const char *plan : { "formats=1920x1080@60:MJPEG", "formats=3840x2160@60:MJPEG" })
	{
		Pretend(plan);
		std::vector<CaptureDevice> devices;
		CaptureProblem problem = CaptureProblem::None;
		const auto video = OpenCaptureCard(FakeCard(devices), false, problem);
		Seen seen;
		video->Start(video->Formats().front(), false, seen.Taker());
		Play(*video, seen, 100, 8);
		video->Close();
		std::printf("%-22s %.2f ms on average (%d pictures)\n", seen.format.Id().c_str(), seen.picture.AverageMs(), seen.pictures);
	}
}

} // namespace

int main(int count, char **args)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	AddVectoredExceptionHandler(1, OnCrash);
	const std::string what = count > 1 ? args[1] : "";
	if(what == "--unregister")
	{
		Unregister();
		return 0;
	}
	if(FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
		return 1;
	int result = 0;
	try
	{
		if(what == "--list")
		{
			for(const CaptureDevice &device : ListCaptureDevices())
			{
				std::printf("%s%s\n  %s\n", device.name.c_str(), device.card ? " (capture card)" : "", device.id.c_str());
				for(const CaptureSoundInput &input : ListCaptureSounds(device))
					std::printf("    %s %s\n", input.ofCard ? "its own:" : "        ", input.name.c_str());
			}
			return 0;
		}
		if(what.empty() || what[0] == '-' || what == "directshow")
			Register();
		if(what == "--register")
			return 0;
		if(what == "--speed")
			Speed();
		else
		{
			const auto part = [&](const char *name) { return what.empty() || what == name; };
			if(part("pictures"))
			{
				CheckRgb();
				CheckCutShort();
				CheckPadded();
				CheckColours();
				std::printf("Capture card picture checks passed\n");
			}
			if(part("directshow"))
			{
				CheckDirectShow();
				std::printf("DirectShow checks passed\n");
			}
			if(part("mf"))
			{
				CheckMediaFoundation();
				std::printf("Media Foundation checks passed\n");
			}
			if(part("sound"))
			{
				CheckSound();
				std::printf("Capture sound checks passed\n");
			}
		}
	}
	catch(const std::exception &e)
	{
		std::fprintf(stderr, "Capture check failed: %s\n", e.what());
		for(const LogLine &line : Log::Tail(6))
			std::fprintf(stderr, "  [%s] %s\n", line.source.c_str(), line.message.c_str());
		result = 1;
	}
	if(what.empty() || what[0] == '-' || what == "directshow")
		Unregister();
	CoUninitialize();
	return result;
}
