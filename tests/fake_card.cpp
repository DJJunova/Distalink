// A pretend capture card: a DirectShow source, as the driver of an internal card is one, for
// testing capture cards without any (distalink_fake_card.dll). Registered for the current user
// (tests/capture_check.cpp does it and undoes it), Windows lists it among the others.
//
// What it pretends is read from DISTALINK_FAKE_CARD when it is created:
//   formats=3840x2160@60:NV12,1920x1080@120:NV12   what it offers
//   sound=1        its sound comes with its pictures (a quiet tone, or nothing with sound=2)
//   lose=N         it is unplugged after N pictures
//   hush=N:M       after N pictures, nothing for M milliseconds (the console changes its picture)
//   skip=N         one picture in N never comes
//   busy=1         another program has it
//   room=N         its USB port has no room for a picture of more than N lines (Windows says it
//                  the way it says that another program has the card)
//   range=1        it says it can be set to any rate from 24, and to sizes it does not have
//   slow=N         whatever rate it is asked for, it gives N pictures per second (and says so)
//   refuse=X       it does not start in these pixels ("NV12")
//   once=1         one picture, then nothing
//   hang=1         its driver never answers once it is opened
//
// Its pictures: BT.709 bars (white, yellow, cyan, green, magenta, red, blue, black), and under
// them a white bar that goes 8 points to the right at each picture.
#include <windows.h>

#include <dshow.h>
#include <dvdmedia.h>
#include <ks.h>
#include <ksmedia.h>
#include <wil/com.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

// {6F3A1D52-5B1E-4C0B-9A55-0D1571A114CA}
static constexpr GUID CLSID_FakeCard = { 0x6f3a1d52, 0x5b1e, 0x4c0b, { 0x9a, 0x55, 0x0d, 0x15, 0x71, 0xa1, 0x14, 0xca } };

namespace {

std::atomic<long> g_objects{ 0 };

struct Offer
{
	int width = 0, height = 0;
	double fps = 0;
	std::string pixels;
};

struct Plan
{
	std::vector<Offer> offers;
	int sound = 0;
	int lose = 0;
	int hushAt = 0, hushMs = 0;
	int skip = 0;
	bool busy = false;
	int room = 0;
	bool range = false;
	int slow = 0;
	std::string refuse;
	bool once = false;
	bool hang = false;
};

Plan ReadPlan()
{
	Plan plan;
	char text[2048] = "formats=1920x1080@60:NV12";
	GetEnvironmentVariableA("DISTALINK_FAKE_CARD", text, sizeof(text));
	std::string all = text;
	size_t at = 0;
	while(at < all.size())
	{
		const size_t end = std::min(all.find(';', at), all.size());
		const std::string one = all.substr(at, end - at);
		at = end + 1;
		const size_t equal = one.find('=');
		if(equal == std::string::npos)
			continue;
		const std::string key = one.substr(0, equal), value = one.substr(equal + 1);
		if(key == "formats")
		{
			size_t from = 0;
			while(from < value.size())
			{
				const size_t comma = std::min(value.find(',', from), value.size());
				Offer offer;
				char pixels[16] = {};
				if(sscanf_s(value.substr(from, comma - from).c_str(), "%dx%d@%lf:%15s", &offer.width, &offer.height, &offer.fps, pixels, 16u) == 4)
				{
					offer.pixels = pixels;
					plan.offers.push_back(offer);
				}
				from = comma + 1;
			}
		}
		else if(key == "sound")
			plan.sound = std::atoi(value.c_str());
		else if(key == "lose")
			plan.lose = std::atoi(value.c_str());
		else if(key == "hush")
			sscanf_s(value.c_str(), "%d:%d", &plan.hushAt, &plan.hushMs);
		else if(key == "skip")
			plan.skip = std::atoi(value.c_str());
		else if(key == "busy")
			plan.busy = value == "1";
		else if(key == "room")
			plan.room = std::atoi(value.c_str());
		else if(key == "range")
			plan.range = value == "1";
		else if(key == "slow")
			plan.slow = std::atoi(value.c_str());
		else if(key == "refuse")
			plan.refuse = value;
		else if(key == "once")
			plan.once = value == "1";
		else if(key == "hang")
			plan.hang = value == "1";
	}
	return plan;
}

GUID SubtypeOf(const std::string &pixels)
{
	if(pixels == "RGB32")
		return MEDIASUBTYPE_RGB32;
	if(pixels == "RGB24")
		return MEDIASUBTYPE_RGB24;
	const std::string code = pixels == "MJPEG" ? "MJPG" : pixels;
	GUID guid = MEDIASUBTYPE_YUY2;
	std::memcpy(&guid.Data1, code.data(), 4);
	return guid;
}

size_t BytesOf(const Offer &offer)
{
	const size_t points = static_cast<size_t>(offer.width) * offer.height;
	if(offer.pixels == "NV12" || offer.pixels == "I420" || offer.pixels == "YV12")
		return points * 3 / 2;
	if(offer.pixels == "P010")
		return points * 3;
	if(offer.pixels == "RGB32")
		return points * 4;
	if(offer.pixels == "RGB24")
		return ((static_cast<size_t>(offer.width) * 3 + 3) & ~static_cast<size_t>(3)) * offer.height;
	return points * 2;
}

void FreeType(AM_MEDIA_TYPE *type)
{
	if(!type)
		return;
	CoTaskMemFree(type->pbFormat);
	CoTaskMemFree(type);
}

AM_MEDIA_TYPE *VideoType(const Offer &offer)
{
	auto *type = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
	auto *header = static_cast<VIDEOINFOHEADER *>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
	*type = {};
	*header = {};
	type->majortype = MEDIATYPE_Video;
	type->subtype = SubtypeOf(offer.pixels);
	type->bFixedSizeSamples = offer.pixels != "MJPEG";
	type->bTemporalCompression = FALSE;
	type->lSampleSize = static_cast<ULONG>(BytesOf(offer));
	type->formattype = FORMAT_VideoInfo;
	type->cbFormat = sizeof(VIDEOINFOHEADER);
	type->pbFormat = reinterpret_cast<BYTE *>(header);
	header->AvgTimePerFrame = static_cast<REFERENCE_TIME>(1.0e7 / offer.fps);
	header->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	header->bmiHeader.biWidth = offer.width;
	header->bmiHeader.biHeight = offer.height;
	header->bmiHeader.biPlanes = 1;
	header->bmiHeader.biBitCount = offer.pixels == "RGB32" ? 32 : offer.pixels == "RGB24" ? 24 : offer.pixels == "YUY2" || offer.pixels == "UYVY" ? 16 : 12;
	header->bmiHeader.biCompression = offer.pixels.starts_with("RGB") ? BI_RGB : type->subtype.Data1;
	header->bmiHeader.biSizeImage = type->lSampleSize;
	return type;
}

AM_MEDIA_TYPE *AudioType()
{
	auto *type = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
	auto *wave = static_cast<WAVEFORMATEX *>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
	*type = {};
	*wave = { WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0 };
	type->majortype = MEDIATYPE_Audio;
	type->subtype = MEDIASUBTYPE_PCM;
	type->bFixedSizeSamples = TRUE;
	type->lSampleSize = 4;
	type->formattype = FORMAT_WaveFormatEx;
	type->cbFormat = sizeof(WAVEFORMATEX);
	type->pbFormat = reinterpret_cast<BYTE *>(wave);
	return type;
}

// ------------------------------------------------------------------- the picture

struct Colour
{
	uint8_t y, u, v, r, g, b;
};

/// 100 % bars in BT.709, 16 to 235.
constexpr Colour kBars[8] = {
	{ 235, 128, 128, 255, 255, 255 },
	{ 219, 16, 138, 255, 255, 0 },
	{ 188, 154, 16, 0, 255, 255 },
	{ 173, 42, 26, 0, 255, 0 },
	{ 78, 214, 230, 255, 0, 255 },
	{ 63, 102, 240, 255, 0, 0 },
	{ 32, 240, 118, 0, 0, 255 },
	{ 16, 128, 128, 0, 0, 0 },
};

/// The card's picture in the format it is asked for: the bars once, the moving part each time.
class Painter
{
public:
	explicit Painter(const Offer &offer) : offer_(offer), still_(BytesOf(offer))
	{
		if(offer.pixels == "MJPEG")
			Compress();
		else
			for(int y = 0; y < offer.height; y++)
				Line(still_.data(), y, -1);
	}

	~Painter()
	{
		avcodec_free_context(&encoder_);
	}

	/// How many bytes were written.
	size_t Paint(uint8_t *out, size_t room, int64_t number)
	{
		if(offer_.pixels == "MJPEG")
		{
			const std::vector<uint8_t> &jpeg = jpegs_[static_cast<size_t>(number) % jpegs_.size()];
			std::memcpy(out, jpeg.data(), std::min(room, jpeg.size()));
			return std::min(room, jpeg.size());
		}
		std::memcpy(out, still_.data(), std::min(room, still_.size()));
		const int first = offer_.height * 3 / 4 & ~1, last = std::min(offer_.height, first + 64);
		for(int y = first; y < last; y++)
			Line(out, y, static_cast<int>(number * 8 % (offer_.width - 32)) & ~1);
		return still_.size();
	}

private:
	const Colour &At(int x, int y, int bar) const
	{
		if(y >= offer_.height * 3 / 4)
			return bar >= 0 && x >= bar && x < bar + 32 ? kBars[0] : kBars[7];
		return kBars[x * 8 / offer_.width];
	}

	void Line(uint8_t *out, int y, int bar) const
	{
		const int w = offer_.width, h = offer_.height;
		const std::string &pixels = offer_.pixels;
		if(pixels == "NV12" || pixels == "I420" || pixels == "YV12")
		{
			for(int x = 0; x < w; x++)
				out[static_cast<size_t>(y) * w + x] = At(x, y, bar).y;
			if(y & 1)
				return;
			for(int x = 0; x < w; x += 2)
			{
				const Colour &c = At(x, y, bar);
				if(pixels == "NV12")
				{
					uint8_t *at = out + static_cast<size_t>(w) * h + static_cast<size_t>(y / 2) * w + x;
					at[0] = c.u;
					at[1] = c.v;
					continue;
				}
				uint8_t *planes = out + static_cast<size_t>(w) * h;
				const size_t quarter = static_cast<size_t>(w / 2) * (h / 2), place = static_cast<size_t>(y / 2) * (w / 2) + x / 2;
				planes[place + (pixels == "I420" ? 0 : quarter)] = c.u;
				planes[place + (pixels == "I420" ? quarter : 0)] = c.v;
			}
		}
		else if(pixels == "P010")
		{
			// (10 bits in the high part of 16; as HDR10 it is far from the bars' own colours, and is not looked at)
			auto *deep = reinterpret_cast<uint16_t *>(out);
			for(int x = 0; x < w; x++)
				deep[static_cast<size_t>(y) * w + x] = static_cast<uint16_t>(At(x, y, bar).y << 8);
			if((y & 1) == 0)
			{
				for(int x = 0; x < w; x += 2)
				{
					uint16_t *at = deep + static_cast<size_t>(w) * h + static_cast<size_t>(y / 2) * w + x;
					at[0] = static_cast<uint16_t>(At(x, y, bar).u << 8);
					at[1] = static_cast<uint16_t>(At(x, y, bar).v << 8);
				}
			}
		}
		else if(pixels == "YUY2" || pixels == "UYVY")
		{
			uint8_t *at = out + static_cast<size_t>(y) * w * 2;
			const int luma = pixels == "YUY2" ? 0 : 1;
			for(int x = 0; x < w; x += 2, at += 4)
			{
				at[luma] = At(x, y, bar).y;
				at[luma + 2] = At(x + 1, y, bar).y;
				at[1 - luma] = At(x, y, bar).u;
				at[3 - luma] = At(x, y, bar).v;
			}
		}
		else
		{
			// (from the bottom up, as Windows has it)
			const int each = pixels == "RGB32" ? 4 : 3;
			const size_t line = (static_cast<size_t>(w) * each + 3) & ~static_cast<size_t>(3);
			uint8_t *at = out + static_cast<size_t>(h - 1 - y) * line;
			for(int x = 0; x < w; x++, at += each)
			{
				const Colour &c = At(x, y, bar);
				at[0] = c.b;
				at[1] = c.g;
				at[2] = c.r;
			}
		}
	}

	/// A few pictures, compressed once for all: a real card has a chip for it.
	void Compress()
	{
		const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
		encoder_ = avcodec_alloc_context3(codec);
		encoder_->width = offer_.width;
		encoder_->height = offer_.height;
		encoder_->time_base = { 1, 60 };
		encoder_->pix_fmt = AV_PIX_FMT_YUVJ422P;
		encoder_->flags |= AV_CODEC_FLAG_QSCALE;
		encoder_->global_quality = 3 * FF_QP2LAMBDA;
		avcodec_open2(encoder_, codec, nullptr);
		AVFrame *frame = av_frame_alloc();
		frame->width = offer_.width;
		frame->height = offer_.height;
		frame->format = AV_PIX_FMT_YUVJ422P;
		frame->quality = encoder_->global_quality;
		av_frame_get_buffer(frame, 0);
		AVPacket *packet = av_packet_alloc();
		for(int64_t number = 0; number < 24; number++)
		{
			av_frame_make_writable(frame);
			const int bar = static_cast<int>(number * 8);
			for(int y = 0; y < offer_.height; y++)
			{
				for(int x = 0; x < offer_.width; x++)
				{
					// (a JPEG is BT.601 with all its levels)
					const Colour &c = At(x, y, bar);
					frame->data[0][static_cast<ptrdiff_t>(y) * frame->linesize[0] + x] = static_cast<uint8_t>(std::lround(0.299 * c.r + 0.587 * c.g + 0.114 * c.b));
					if(x & 1)
						continue;
					frame->data[1][static_cast<ptrdiff_t>(y) * frame->linesize[1] + x / 2] = static_cast<uint8_t>(std::clamp(std::lround(128 - 0.168736 * c.r - 0.331264 * c.g + 0.5 * c.b), 0l, 255l));
					frame->data[2][static_cast<ptrdiff_t>(y) * frame->linesize[2] + x / 2] = static_cast<uint8_t>(std::clamp(std::lround(128 + 0.5 * c.r - 0.418688 * c.g - 0.081312 * c.b), 0l, 255l));
				}
			}
			frame->pts = number;
			if(avcodec_send_frame(encoder_, frame) >= 0 && avcodec_receive_packet(encoder_, packet) >= 0)
			{
				jpegs_.emplace_back(packet->data, packet->data + packet->size);
				av_packet_unref(packet);
			}
		}
		av_packet_free(&packet);
		av_frame_free(&frame);
	}

	Offer offer_;
	std::vector<uint8_t> still_;
	std::vector<std::vector<uint8_t>> jpegs_;
	AVCodecContext *encoder_ = nullptr;
};

// ------------------------------------------------------------------- the filter

template <typename Interface>
class Counted : public Interface
{
public:
	Counted() { g_objects++; }
	virtual ~Counted() { g_objects--; }
	STDMETHODIMP_(ULONG) AddRef() override { return ++count_; }
	STDMETHODIMP_(ULONG) Release() override
	{
		const ULONG left = --count_;
		if(left == 0)
			delete this;
		return left;
	}

private:
	std::atomic<ULONG> count_{ 1 };
};

class Types final : public Counted<IEnumMediaTypes>
{
public:
	Types(std::vector<Offer> offers, bool audio, size_t at) : offers_(std::move(offers)), audio_(audio), at_(at) {}
	STDMETHODIMP QueryInterface(REFIID id, void **out) override
	{
		*out = id == IID_IUnknown || id == IID_IEnumMediaTypes ? static_cast<IEnumMediaTypes *>(this) : nullptr;
		if(!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP Next(ULONG wanted, AM_MEDIA_TYPE **out, ULONG *fetched) override
	{
		ULONG given = 0;
		for(; given < wanted && at_ < Count(); at_++, given++)
			out[given] = audio_ ? AudioType() : VideoType(offers_[at_]);
		if(fetched)
			*fetched = given;
		return given == wanted ? S_OK : S_FALSE;
	}
	STDMETHODIMP Skip(ULONG count) override
	{
		at_ += count;
		return at_ < Count() ? S_OK : S_FALSE;
	}
	STDMETHODIMP Reset() override
	{
		at_ = 0;
		return S_OK;
	}
	STDMETHODIMP Clone(IEnumMediaTypes **out) override
	{
		*out = new Types(offers_, audio_, at_);
		return S_OK;
	}

private:
	size_t Count() const { return audio_ ? 1 : offers_.size(); }
	std::vector<Offer> offers_;
	bool audio_;
	size_t at_;
};

class Card;

class Pin final : public IPin, public IAMStreamConfig, public IKsPropertySet
{
public:
	Pin(Card *card, bool audio) : card_(card), audio_(audio) {}

	STDMETHODIMP QueryInterface(REFIID id, void **out) override;
	STDMETHODIMP_(ULONG) AddRef() override;
	STDMETHODIMP_(ULONG) Release() override;

	STDMETHODIMP Connect(IPin *to, const AM_MEDIA_TYPE *type) override;
	STDMETHODIMP ReceiveConnection(IPin *, const AM_MEDIA_TYPE *) override { return E_UNEXPECTED; }
	STDMETHODIMP Disconnect() override
	{
		const bool was = static_cast<bool>(to_);
		to_.reset();
		input_.reset();
		allocator_.reset();
		return was ? S_OK : S_FALSE;
	}
	STDMETHODIMP ConnectedTo(IPin **out) override
	{
		*out = nullptr;
		if(!to_)
			return VFW_E_NOT_CONNECTED;
		to_.copy_to(out);
		return S_OK;
	}
	STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE *) override { return E_NOTIMPL; }
	STDMETHODIMP QueryPinInfo(PIN_INFO *out) override;
	STDMETHODIMP QueryDirection(PIN_DIRECTION *out) override
	{
		*out = PINDIR_OUTPUT;
		return S_OK;
	}
	STDMETHODIMP QueryId(LPWSTR *out) override
	{
		const wchar_t *name = audio_ ? L"Audio" : L"Capture";
		*out = static_cast<LPWSTR>(CoTaskMemAlloc((wcslen(name) + 1) * 2));
		wcscpy_s(*out, wcslen(name) + 1, name);
		return S_OK;
	}
	STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE *) override { return S_OK; }
	STDMETHODIMP EnumMediaTypes(IEnumMediaTypes **out) override;
	STDMETHODIMP QueryInternalConnections(IPin **, ULONG *) override { return E_NOTIMPL; }
	STDMETHODIMP EndOfStream() override { return E_UNEXPECTED; }
	STDMETHODIMP BeginFlush() override { return E_UNEXPECTED; }
	STDMETHODIMP EndFlush() override { return E_UNEXPECTED; }
	STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return E_UNEXPECTED; }

	STDMETHODIMP SetFormat(AM_MEDIA_TYPE *type) override { return audio_ || Take(type) ? S_OK : VFW_E_INVALIDMEDIATYPE; }
	STDMETHODIMP GetFormat(AM_MEDIA_TYPE **out) override;
	STDMETHODIMP GetNumberOfCapabilities(int *count, int *size) override;
	STDMETHODIMP GetStreamCaps(int index, AM_MEDIA_TYPE **type, BYTE *caps) override;

	STDMETHODIMP Set(REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD) override { return E_NOTIMPL; }
	STDMETHODIMP Get(REFGUID set, DWORD id, LPVOID, DWORD, LPVOID data, DWORD size, DWORD *returned) override
	{
		if(set != AMPROPSETID_Pin || id != AMPROPERTY_PIN_CATEGORY || size < sizeof(GUID))
			return E_PROP_ID_UNSUPPORTED;
		*static_cast<GUID *>(data) = PIN_CATEGORY_CAPTURE;
		*returned = sizeof(GUID);
		return S_OK;
	}
	STDMETHODIMP QuerySupported(REFGUID, DWORD, DWORD *) override { return E_NOTIMPL; }

	bool Take(const AM_MEDIA_TYPE *type);
	const std::string &Pixels() const { return chosen_.pixels; }
	int Lines() const { return chosen_.height; }
	void Begin();
	void End();

private:
	void Run();
	void RunSound();

	Card *card_;
	bool audio_;
	Offer chosen_;
	wil::com_ptr<IPin> to_;
	wil::com_ptr<IMemInputPin> input_;
	wil::com_ptr<IMemAllocator> allocator_;
	std::thread thread_;
	std::atomic<bool> running_{ false };
};

class Card final : public Counted<IBaseFilter>
{
public:
	Card() : plan(ReadPlan()), video(this, false), audio(this, true) {}

	STDMETHODIMP QueryInterface(REFIID id, void **out) override
	{
		*out = id == IID_IUnknown || id == IID_IPersist || id == IID_IMediaFilter || id == IID_IBaseFilter ? static_cast<IBaseFilter *>(this) : nullptr;
		if(!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP GetClassID(CLSID *out) override
	{
		*out = CLSID_FakeCard;
		return S_OK;
	}
	STDMETHODIMP Stop() override
	{
		state_ = State_Stopped;
		video.End();
		audio.End();
		return S_OK;
	}
	STDMETHODIMP Pause() override
	{
		if(plan.busy)
			return HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES);
		state_ = State_Paused;
		return S_OK;
	}
	STDMETHODIMP Run(REFERENCE_TIME) override
	{
		if(plan.busy || (plan.room > 0 && video.Lines() > plan.room))
			return HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES);
		if(!plan.refuse.empty() && video.Pixels() == plan.refuse)
			return E_FAIL;
		state_ = State_Running;
		video.Begin();
		audio.Begin();
		return S_OK;
	}
	STDMETHODIMP GetState(DWORD, FILTER_STATE *out) override
	{
		*out = state_;
		return state_ == State_Paused ? VFW_S_CANT_CUE : S_OK;
	}
	STDMETHODIMP SetSyncSource(IReferenceClock *) override { return S_OK; }
	STDMETHODIMP GetSyncSource(IReferenceClock **out) override
	{
		*out = nullptr;
		return S_OK;
	}
	STDMETHODIMP EnumPins(IEnumPins **out) override;
	STDMETHODIMP FindPin(LPCWSTR, IPin **) override { return VFW_E_NOT_FOUND; }
	STDMETHODIMP QueryFilterInfo(FILTER_INFO *out) override
	{
		wcscpy_s(out->achName, L"Fake card");
		out->pGraph = graph;
		if(graph)
			graph->AddRef();
		return S_OK;
	}
	STDMETHODIMP JoinFilterGraph(IFilterGraph *to, LPCWSTR) override
	{
		graph = to;
		return S_OK;
	}
	STDMETHODIMP QueryVendorInfo(LPWSTR *) override { return E_NOTIMPL; }

	const Plan plan;
	Pin video;
	Pin audio;
	IFilterGraph *graph = nullptr;

private:
	std::atomic<FILTER_STATE> state_{ State_Stopped };
};

class Pins final : public Counted<IEnumPins>
{
public:
	Pins(Card *card, ULONG at) : card_(card), at_(at) {}
	STDMETHODIMP QueryInterface(REFIID id, void **out) override
	{
		*out = id == IID_IUnknown || id == IID_IEnumPins ? static_cast<IEnumPins *>(this) : nullptr;
		if(!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP Next(ULONG wanted, IPin **out, ULONG *fetched) override
	{
		ULONG given = 0;
		for(; given < wanted && at_ < Count(); at_++, given++)
		{
			Pin &pin = at_ == 0 ? card_->video : card_->audio;
			pin.AddRef();
			out[given] = &pin;
		}
		if(fetched)
			*fetched = given;
		return given == wanted ? S_OK : S_FALSE;
	}
	STDMETHODIMP Skip(ULONG count) override
	{
		at_ += count;
		return at_ < Count() ? S_OK : S_FALSE;
	}
	STDMETHODIMP Reset() override
	{
		at_ = 0;
		return S_OK;
	}
	STDMETHODIMP Clone(IEnumPins **out) override
	{
		*out = new Pins(card_.get(), at_);
		return S_OK;
	}

private:
	ULONG Count() const { return card_->plan.sound ? 2 : 1; }
	wil::com_ptr<Card> card_;
	ULONG at_;
};

STDMETHODIMP Card::EnumPins(IEnumPins **out)
{
	if(plan.hang)
		Sleep(INFINITE);
	*out = new Pins(this, 0);
	return S_OK;
}

STDMETHODIMP Pin::QueryInterface(REFIID id, void **out)
{
	*out = nullptr;
	if(id == IID_IUnknown || id == IID_IPin)
		*out = static_cast<IPin *>(this);
	else if(id == IID_IAMStreamConfig)
		*out = static_cast<IAMStreamConfig *>(this);
	else if(id == IID_IKsPropertySet)
		*out = static_cast<IKsPropertySet *>(this);
	else
		return E_NOINTERFACE;
	AddRef();
	return S_OK;
}

STDMETHODIMP_(ULONG) Pin::AddRef()
{
	return card_->AddRef();
}

STDMETHODIMP_(ULONG) Pin::Release()
{
	return card_->Release();
}

STDMETHODIMP Pin::QueryPinInfo(PIN_INFO *out)
{
	out->pFilter = card_;
	card_->AddRef();
	out->dir = PINDIR_OUTPUT;
	wcscpy_s(out->achName, audio_ ? L"Audio" : L"Capture");
	return S_OK;
}

STDMETHODIMP Pin::EnumMediaTypes(IEnumMediaTypes **out)
{
	*out = new Types(card_->plan.offers, audio_, 0);
	return S_OK;
}

STDMETHODIMP Pin::GetFormat(AM_MEDIA_TYPE **out)
{
	*out = audio_ ? AudioType() : VideoType(chosen_.width ? chosen_ : card_->plan.offers.front());
	return S_OK;
}

STDMETHODIMP Pin::GetNumberOfCapabilities(int *count, int *size)
{
	*count = audio_ ? 1 : static_cast<int>(card_->plan.offers.size());
	*size = audio_ ? sizeof(AUDIO_STREAM_CONFIG_CAPS) : sizeof(VIDEO_STREAM_CONFIG_CAPS);
	return S_OK;
}

STDMETHODIMP Pin::GetStreamCaps(int index, AM_MEDIA_TYPE **type, BYTE *caps)
{
	if(audio_)
	{
		*type = AudioType();
		return S_OK;
	}
	if(index < 0 || index >= static_cast<int>(card_->plan.offers.size()))
		return S_FALSE;
	const Offer &offer = card_->plan.offers[static_cast<size_t>(index)];
	*type = VideoType(offer);
	auto *video = reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS *>(caps);
	*video = {};
	video->guid = FORMAT_VideoInfo;
	video->InputSize = video->MinOutputSize = video->MaxOutputSize = { offer.width, offer.height };
	video->MinFrameInterval = video->MaxFrameInterval = static_cast<REFERENCE_TIME>(1.0e7 / offer.fps);
	if(card_->plan.range)
	{
		video->MaxFrameInterval = 416666;
		video->MinOutputSize = { 640, 360 };
		video->MaxOutputSize = { 3840, 2160 };
		video->OutputGranularityX = video->OutputGranularityY = 2;
	}
	return S_OK;
}

bool Pin::Take(const AM_MEDIA_TYPE *type)
{
	if(!type || type->formattype != FORMAT_VideoInfo || !type->pbFormat)
		return false;
	const auto *header = reinterpret_cast<const VIDEOINFOHEADER *>(type->pbFormat);
	for(const Offer &offer : card_->plan.offers)
	{
		if(offer.width == header->bmiHeader.biWidth && offer.height == std::abs(header->bmiHeader.biHeight) && SubtypeOf(offer.pixels) == type->subtype
				&& (card_->plan.range || std::abs(static_cast<double>(header->AvgTimePerFrame) - 1.0e7 / offer.fps) < 3.0))
		{
			chosen_ = offer;
			if(card_->plan.range && header->AvgTimePerFrame > 0)
				chosen_.fps = 1.0e7 / static_cast<double>(header->AvgTimePerFrame);
			if(card_->plan.slow)
				chosen_.fps = card_->plan.slow;
			return true;
		}
	}
	return false;
}

STDMETHODIMP Pin::Connect(IPin *to, const AM_MEDIA_TYPE *type)
{
	if(to_)
		return VFW_E_ALREADY_CONNECTED;
	if(!audio_ && type && !Take(type))
		return VFW_E_TYPE_NOT_ACCEPTED;
	AM_MEDIA_TYPE *ours = audio_ ? AudioType() : VideoType(chosen_.width ? chosen_ : card_->plan.offers.front());
	if(!audio_ && !chosen_.width)
		chosen_ = card_->plan.offers.front();
	HRESULT hr = to->ReceiveConnection(static_cast<IPin *>(this), ours);
	const long bytes = audio_ ? 192000 / 100 : static_cast<long>(ours->lSampleSize);
	FreeType(ours);
	if(FAILED(hr))
		return hr;
	wil::com_ptr<IMemInputPin> input;
	hr = to->QueryInterface(IID_PPV_ARGS(&input));
	if(SUCCEEDED(hr) && FAILED(input->GetAllocator(&allocator_)))
		allocator_ = wil::CoCreateInstanceNoThrow<IMemAllocator>(CLSID_MemoryAllocator);
	ALLOCATOR_PROPERTIES wanted{ 4, bytes, 1, 0 }, given{};
	if(SUCCEEDED(hr))
		hr = allocator_ ? allocator_->SetProperties(&wanted, &given) : E_OUTOFMEMORY;
	if(SUCCEEDED(hr))
		hr = input->NotifyAllocator(allocator_.get(), FALSE);
	if(FAILED(hr))
	{
		to->Disconnect();
		allocator_.reset();
		return hr;
	}
	to_ = to;
	input_ = std::move(input);
	return S_OK;
}

void Pin::Begin()
{
	if(!input_ || running_.exchange(true))
		return;
	allocator_->Commit();
	thread_ = std::thread([this] { audio_ ? RunSound() : Run(); });
}

void Pin::End()
{
	running_ = false;
	if(allocator_)
		allocator_->Decommit();
	if(thread_.joinable())
		thread_.join();
}

/// A clock of a tenth of a millisecond: a card is at least as regular.
class Beat
{
public:
	Beat() : timer_(CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS))
	{
		QueryPerformanceFrequency(&frequency_);
		QueryPerformanceCounter(&start_);
	}
	~Beat() { CloseHandle(timer_); }
	double Seconds() const
	{
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return static_cast<double>(now.QuadPart - start_.QuadPart) / static_cast<double>(frequency_.QuadPart);
	}
	void Until(double when) const
	{
		for(;;)
		{
			const double left = when - Seconds();
			if(left <= 0)
				return;
			if(left < 0.0004)
			{
				YieldProcessor();
				continue;
			}
			LARGE_INTEGER due;
			due.QuadPart = -static_cast<LONGLONG>((left - 0.0003) * 1.0e7);
			SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE);
			WaitForSingleObject(timer_, 100);
		}
	}

private:
	HANDLE timer_;
	LARGE_INTEGER frequency_{}, start_{};
};

void Pin::Run()
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	Painter painter(chosen_);
	const Plan &plan = card_->plan;
	const Beat beat;
	double late = 0; // (what the silences took)
	// (painted ahead: a card has the next picture coming while it hands this one over)
	for(int64_t number = 0; running_; number++)
	{
		if(plan.hushAt && number == plan.hushAt)
		{
			for(int waited = 0; running_ && waited < plan.hushMs; waited += 20)
				Sleep(20);
			late += plan.hushMs / 1000.0;
		}
		if(plan.lose && number == plan.lose)
		{
			wil::com_ptr<IMediaEventSink> events;
			if(card_->graph && SUCCEEDED(card_->graph->QueryInterface(IID_PPV_ARGS(&events))))
				events->Notify(EC_DEVICE_LOST, reinterpret_cast<LONG_PTR>(static_cast<IBaseFilter *>(card_)), 0);
			return;
		}
		if(plan.once && number > 0)
			return;
		const double when = static_cast<double>(number) / chosen_.fps + late;
		if(plan.skip && number % plan.skip == plan.skip - 1)
			continue;
		wil::com_ptr<IMediaSample> sample;
		if(FAILED(allocator_->GetBuffer(&sample, nullptr, nullptr, 0)))
			return;
		BYTE *data = nullptr;
		sample->GetPointer(&data);
		const size_t written = painter.Paint(data, static_cast<size_t>(sample->GetSize()), number);
		sample->SetActualDataLength(static_cast<long>(written));
		REFERENCE_TIME start = static_cast<REFERENCE_TIME>(when * 1.0e7), end = start + static_cast<REFERENCE_TIME>(1.0e7 / chosen_.fps);
		sample->SetTime(&start, &end);
		sample->SetSyncPoint(TRUE);
		beat.Until(when);
		if(!running_ || FAILED(input_->Receive(sample.get())))
			return;
	}
}

void Pin::RunSound()
{
	const Beat beat;
	const bool heard = card_->plan.sound == 1;
	for(int64_t block = 0; running_; block++)
	{
		wil::com_ptr<IMediaSample> sample;
		if(FAILED(allocator_->GetBuffer(&sample, nullptr, nullptr, 0)))
			return;
		BYTE *data = nullptr;
		sample->GetPointer(&data);
		auto *pcm = reinterpret_cast<int16_t *>(data);
		for(int i = 0; i < 480; i++)
		{
			const double t = static_cast<double>(block * 480 + i) / 48000.0;
			pcm[i * 2] = pcm[i * 2 + 1] = heard ? static_cast<int16_t>(std::sin(t * 2.0 * 3.14159265 * 440.0) * 1500.0) : int16_t{ 0 };
		}
		sample->SetActualDataLength(1920);
		beat.Until(static_cast<double>(block) / 100.0);
		if(!running_ || FAILED(input_->Receive(sample.get())))
			return;
	}
}

class Factory final : public Counted<IClassFactory>
{
public:
	STDMETHODIMP QueryInterface(REFIID id, void **out) override
	{
		*out = id == IID_IUnknown || id == IID_IClassFactory ? static_cast<IClassFactory *>(this) : nullptr;
		if(!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP CreateInstance(IUnknown *outer, REFIID id, void **out) override
	{
		*out = nullptr;
		if(outer)
			return CLASS_E_NOAGGREGATION;
		Card *card = new Card();
		const HRESULT hr = card->plan.offers.empty() ? E_FAIL : card->QueryInterface(id, out);
		card->Release();
		return hr;
	}
	STDMETHODIMP LockServer(BOOL lock) override
	{
		g_objects += lock ? 1 : -1;
		return S_OK;
	}
};

} // namespace

STDAPI DllGetClassObject(REFCLSID id, REFIID interfaceId, void **out)
{
	*out = nullptr;
	if(id != CLSID_FakeCard)
		return CLASS_E_CLASSNOTAVAILABLE;
	Factory *factory = new Factory();
	const HRESULT hr = factory->QueryInterface(interfaceId, out);
	factory->Release();
	return hr;
}

STDAPI DllCanUnloadNow()
{
	return g_objects == 0 ? S_OK : S_FALSE;
}
