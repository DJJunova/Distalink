// A capture card through DirectShow, Windows' older way: the only one for the cards that came
// with a driver of their own (internal ones, first Elgato generations), and for the programs
// that pass for a camera. A graph of two filters: the card's, and one of ours that hands over
// every picture as it comes, without waiting for any clock.
#include "capture/CaptureVideo.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <windows.h>

#include <dshow.h>
#include <dvdmedia.h>
#include <dxva.h>
#include <ks.h>
#include <ksmedia.h>
#include <wil/com.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace psr {

namespace {

constexpr REFERENCE_TIME kSecond = 10000000;

/// A type of DirectShow, with what hangs from it.
class MediaType
{
public:
	MediaType() = default;
	explicit MediaType(const AM_MEDIA_TYPE &from) { Copy(from); }
	MediaType(const MediaType &other) { Copy(other.type_); }
	MediaType &operator=(const MediaType &other)
	{
		if(this != &other)
		{
			Clear();
			Copy(other.type_);
		}
		return *this;
	}
	~MediaType() { Clear(); }

	const AM_MEDIA_TYPE &Get() const { return type_; }
	AM_MEDIA_TYPE &Get() { return type_; }

	static void Free(AM_MEDIA_TYPE *type)
	{
		if(!type)
			return;
		CoTaskMemFree(type->pbFormat);
		if(type->pUnk)
			type->pUnk->Release();
		CoTaskMemFree(type);
	}

	/// For whoever will free it with CoTaskMemFree.
	HRESULT Give(AM_MEDIA_TYPE *to) const
	{
		*to = type_;
		to->pbFormat = nullptr;
		to->cbFormat = 0;
		to->pUnk = nullptr;
		if(type_.cbFormat == 0 || !type_.pbFormat)
			return S_OK;
		to->pbFormat = static_cast<BYTE *>(CoTaskMemAlloc(type_.cbFormat));
		if(!to->pbFormat)
			return E_OUTOFMEMORY;
		std::memcpy(to->pbFormat, type_.pbFormat, type_.cbFormat);
		to->cbFormat = type_.cbFormat;
		return S_OK;
	}

private:
	void Copy(const AM_MEDIA_TYPE &from)
	{
		type_ = from;
		type_.pUnk = nullptr;
		type_.pbFormat = nullptr;
		type_.cbFormat = 0;
		if(from.cbFormat != 0 && from.pbFormat)
		{
			type_.pbFormat = static_cast<BYTE *>(CoTaskMemAlloc(from.cbFormat));
			if(type_.pbFormat)
			{
				std::memcpy(type_.pbFormat, from.pbFormat, from.cbFormat);
				type_.cbFormat = from.cbFormat;
			}
		}
	}
	void Clear()
	{
		CoTaskMemFree(type_.pbFormat);
		type_ = {};
	}

	AM_MEDIA_TYPE type_{};
};

CapturePixels PixelsOf(const GUID &subtype)
{
	if(subtype == MEDIASUBTYPE_RGB24)
		return CapturePixels::Rgb24;
	if(subtype == MEDIASUBTYPE_RGB32 || subtype == MEDIASUBTYPE_ARGB32)
		return CapturePixels::Bgra;
	// (the others are a code of four letters in a common mould)
	GUID mould = subtype;
	mould.Data1 = MEDIASUBTYPE_YUY2.Data1;
	if(mould != MEDIASUBTYPE_YUY2)
		return CapturePixels::Unknown;
	switch(subtype.Data1)
	{
		case MAKEFOURCC('N', 'V', '1', '2'):
			return CapturePixels::Nv12;
		case MAKEFOURCC('P', '0', '1', '0'):
			return CapturePixels::P010;
		case MAKEFOURCC('I', '4', '2', '0'):
		case MAKEFOURCC('I', 'Y', 'U', 'V'):
			return CapturePixels::I420;
		case MAKEFOURCC('Y', 'V', '1', '2'):
			return CapturePixels::Yv12;
		case MAKEFOURCC('Y', 'U', 'Y', '2'):
		case MAKEFOURCC('Y', 'U', 'Y', 'V'):
			return CapturePixels::Yuy2;
		case MAKEFOURCC('U', 'Y', 'V', 'Y'):
		case MAKEFOURCC('H', 'D', 'Y', 'C'):
			return CapturePixels::Uyvy;
		case MAKEFOURCC('M', 'J', 'P', 'G'):
			return CapturePixels::Mjpeg;
		default:
			return CapturePixels::Unknown;
	}
}

struct VideoParts
{
	BITMAPINFOHEADER *picture = nullptr;
	REFERENCE_TIME *every = nullptr;
	DWORD flags = 0;
};

/// Where the size and the rate are in a type of pictures. false: not one that is known.
bool PartsOf(AM_MEDIA_TYPE &type, VideoParts &parts)
{
	if(!type.pbFormat)
		return false;
	if(type.formattype == FORMAT_VideoInfo && type.cbFormat >= sizeof(VIDEOINFOHEADER))
	{
		auto *header = reinterpret_cast<VIDEOINFOHEADER *>(type.pbFormat);
		parts.picture = &header->bmiHeader;
		parts.every = &header->AvgTimePerFrame;
		return true;
	}
	if(type.formattype == FORMAT_VideoInfo2 && type.cbFormat >= sizeof(VIDEOINFOHEADER2))
	{
		auto *header = reinterpret_cast<VIDEOINFOHEADER2 *>(type.pbFormat);
		parts.picture = &header->bmiHeader;
		parts.every = &header->AvgTimePerFrame;
		parts.flags = header->dwControlFlags;
		return true;
	}
	return false;
}

/// 166666 (hundreds of nanoseconds) is 60 pictures per second, 166833 is 59.94.
void SetRate(CaptureFormat &format, REFERENCE_TIME every)
{
	format.rate = 0;
	format.per = 1;
	if(every <= 0)
		return;
	const double fps = static_cast<double>(kSecond) / static_cast<double>(every);
	const double whole = std::round(fps);
	if(std::abs(fps - whole) < 0.01)
		format.rate = static_cast<int>(whole);
	else
	{
		format.rate = static_cast<int>(std::lround(fps * 1001.0));
		format.per = 1001;
	}
}

CaptureFormat FormatOf(AM_MEDIA_TYPE &type)
{
	CaptureFormat format;
	VideoParts parts;
	if(type.majortype != MEDIATYPE_Video || !PartsOf(type, parts))
		return format;
	format.width = parts.picture->biWidth;
	format.height = std::abs(parts.picture->biHeight);
	SetRate(format, *parts.every);
	format.pixels = PixelsOf(type.subtype);
	return format;
}

CaptureColours ColoursOf(AM_MEDIA_TYPE &type)
{
	CaptureColours colours;
	VideoParts parts;
	if(!PartsOf(type, parts))
		return colours;
	// (HDYC is UYVY that says it is BT.709)
	if(type.subtype.Data1 == MAKEFOURCC('H', 'D', 'Y', 'C'))
		colours.matrix = CaptureColours::Matrix::Bt709;
	if((parts.flags & AMCONTROL_COLORINFO_PRESENT) == 0)
		return colours;
	DXVA_ExtendedFormat said{};
	static_assert(sizeof(said) == sizeof(parts.flags));
	std::memcpy(&said, &parts.flags, sizeof(said));
	if(said.NominalRange == DXVA_NominalRange_0_255)
		colours.range = CaptureColours::Range::Full;
	else if(said.NominalRange == DXVA_NominalRange_16_235)
		colours.range = CaptureColours::Range::Limited;
	if(said.VideoTransferMatrix == DXVA_VideoTransferMatrix_BT601)
		colours.matrix = CaptureColours::Matrix::Bt601;
	else if(said.VideoTransferMatrix == DXVA_VideoTransferMatrix_BT709)
		colours.matrix = CaptureColours::Matrix::Bt709;
	return colours;
}

/// How the lines lie in memory: 0 when they follow each other, below 0 from the bottom up.
ptrdiff_t StrideOf(AM_MEDIA_TYPE &type, const CaptureFormat &format)
{
	VideoParts parts;
	if((format.pixels != CapturePixels::Rgb24 && format.pixels != CapturePixels::Bgra) || !PartsOf(type, parts))
		return 0;
	const ptrdiff_t line = format.pixels == CapturePixels::Rgb24 ? (static_cast<ptrdiff_t>(format.width) * 3 + 3) & ~3 : static_cast<ptrdiff_t>(format.width) * 4;
	return parts.picture->biHeight > 0 ? -line : line;
}

/// 16-bit sound, or nullptr.
const WAVEFORMATEX *SoundOf(const AM_MEDIA_TYPE &type)
{
	if(type.majortype != MEDIATYPE_Audio || type.formattype != FORMAT_WaveFormatEx || !type.pbFormat || type.cbFormat < sizeof(PCMWAVEFORMAT))
		return nullptr;
	const auto *wave = reinterpret_cast<const WAVEFORMATEX *>(type.pbFormat);
	const bool pcm = wave->wFormatTag == WAVE_FORMAT_PCM
			|| (wave->wFormatTag == WAVE_FORMAT_EXTENSIBLE && type.cbFormat >= sizeof(WAVEFORMATEXTENSIBLE)
					&& reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(wave)->SubFormat == KSDATAFORMAT_SUBTYPE_PCM);
	if(!pcm || wave->wBitsPerSample != 16 || wave->nChannels == 0 || wave->nChannels > 8 || wave->nSamplesPerSec < 8000)
		return nullptr;
	return wave;
}

// ------------------------------------------------------------------- our filter

class Receiver;

/// An input of our filter. It lives and dies with it.
class ReceiverPin final : public IPin, public IMemInputPin
{
public:
	ReceiverPin(Receiver *filter, const GUID &major, const wchar_t *name) : filter_(filter), major_(major), name_(name) {}

	// IUnknown (the filter's)
	STDMETHODIMP QueryInterface(REFIID id, void **out) override;
	STDMETHODIMP_(ULONG) AddRef() override;
	STDMETHODIMP_(ULONG) Release() override;

	// IPin
	STDMETHODIMP Connect(IPin *, const AM_MEDIA_TYPE *) override { return E_UNEXPECTED; } // (the output connects)
	STDMETHODIMP ReceiveConnection(IPin *from, const AM_MEDIA_TYPE *type) override
	{
		if(!from || !type)
			return E_POINTER;
		if(from_)
			return VFW_E_ALREADY_CONNECTED;
		if(QueryAccept(type) != S_OK)
			return VFW_E_TYPE_NOT_ACCEPTED;
		from_ = from;
		type_ = MediaType(*type);
		return S_OK;
	}
	STDMETHODIMP Disconnect() override
	{
		const bool was = static_cast<bool>(from_);
		from_.reset();
		allocator_.reset();
		return was ? S_OK : S_FALSE;
	}
	STDMETHODIMP ConnectedTo(IPin **out) override
	{
		if(!out)
			return E_POINTER;
		*out = nullptr;
		if(!from_)
			return VFW_E_NOT_CONNECTED;
		from_.copy_to(out);
		return S_OK;
	}
	STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE *out) override
	{
		if(!out)
			return E_POINTER;
		if(!from_)
		{
			*out = {};
			return VFW_E_NOT_CONNECTED;
		}
		return type_.Give(out);
	}
	STDMETHODIMP QueryPinInfo(PIN_INFO *out) override;
	STDMETHODIMP QueryDirection(PIN_DIRECTION *out) override
	{
		if(!out)
			return E_POINTER;
		*out = PINDIR_INPUT;
		return S_OK;
	}
	STDMETHODIMP QueryId(LPWSTR *out) override
	{
		if(!out)
			return E_POINTER;
		const size_t bytes = (wcslen(name_) + 1) * sizeof(wchar_t);
		*out = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
		if(!*out)
			return E_OUTOFMEMORY;
		std::memcpy(*out, name_, bytes);
		return S_OK;
	}
	STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE *type) override
	{
		if(!type)
			return E_POINTER;
		if(type->majortype != major_)
			return S_FALSE;
		if(major_ == MEDIATYPE_Audio)
			return SoundOf(*type) ? S_OK : S_FALSE;
		AM_MEDIA_TYPE seen = *type;
		return FormatOf(seen).pixels != CapturePixels::Unknown ? S_OK : S_FALSE;
	}
	STDMETHODIMP EnumMediaTypes(IEnumMediaTypes **out) override;
	STDMETHODIMP QueryInternalConnections(IPin **, ULONG *) override { return E_NOTIMPL; }
	STDMETHODIMP EndOfStream() override;
	STDMETHODIMP BeginFlush() override
	{
		flushing_ = true;
		return S_OK;
	}
	STDMETHODIMP EndFlush() override
	{
		flushing_ = false;
		return S_OK;
	}
	STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

	// IMemInputPin (the card brings its own memory)
	STDMETHODIMP GetAllocator(IMemAllocator **out) override
	{
		if(!out)
			return E_POINTER;
		*out = nullptr;
		return VFW_E_NO_ALLOCATOR;
	}
	STDMETHODIMP NotifyAllocator(IMemAllocator *allocator, BOOL) override
	{
		allocator_ = allocator;
		return S_OK;
	}
	STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES *) override { return E_NOTIMPL; }
	STDMETHODIMP Receive(IMediaSample *sample) override;
	STDMETHODIMP ReceiveMultiple(IMediaSample **samples, long count, long *done) override
	{
		if(!samples || !done)
			return E_POINTER;
		*done = 0;
		for(long i = 0; i < count; i++)
		{
			const HRESULT hr = Receive(samples[i]);
			if(hr != S_OK)
				return hr;
			(*done)++;
		}
		return S_OK;
	}
	STDMETHODIMP ReceiveCanBlock() override { return S_FALSE; }

	const wchar_t *Name() const { return name_; }
	bool Connected() const { return static_cast<bool>(from_); }
	MediaType &Type() { return type_; }

private:
	Receiver *filter_;
	const GUID major_;
	const wchar_t *name_;
	wil::com_ptr<IPin> from_;
	wil::com_ptr<IMemAllocator> allocator_;
	MediaType type_;
	std::atomic<bool> flushing_{ false };
};

/// Lists nothing: our inputs take what they are given.
class NoTypes final : public IEnumMediaTypes
{
public:
	STDMETHODIMP QueryInterface(REFIID id, void **out) override
	{
		if(!out)
			return E_POINTER;
		*out = id == IID_IUnknown || id == IID_IEnumMediaTypes ? static_cast<IEnumMediaTypes *>(this) : nullptr;
		if(!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP_(ULONG) AddRef() override { return ++count_; }
	STDMETHODIMP_(ULONG) Release() override
	{
		const ULONG left = --count_;
		if(left == 0)
			delete this;
		return left;
	}
	STDMETHODIMP Next(ULONG, AM_MEDIA_TYPE **, ULONG *fetched) override
	{
		if(fetched)
			*fetched = 0;
		return S_FALSE;
	}
	STDMETHODIMP Skip(ULONG) override { return S_FALSE; }
	STDMETHODIMP Reset() override { return S_OK; }
	STDMETHODIMP Clone(IEnumMediaTypes **out) override
	{
		if(!out)
			return E_POINTER;
		*out = new NoTypes();
		return S_OK;
	}

private:
	std::atomic<ULONG> count_{ 1 };
};

/// The filter at the end of the graph: what comes goes straight to the Taker.
class Receiver final : public IBaseFilter
{
public:
	Receiver() : video_(this, MEDIATYPE_Video, L"Video"), sound_(this, MEDIATYPE_Audio, L"Sound") {}

	ReceiverPin &Video() { return video_; }
	ReceiverPin &Sound() { return sound_; }

	/// What the card says it does once the format is set (it may choose the nearest rate it has).
	void SetRate(int rate, int per)
	{
		std::lock_guard lock(videoMutex_);
		rate_ = rate;
		per_ = per;
	}

	/// (empty: nothing is handed over any more)
	void Give(CaptureVideo::Taker taker)
	{
		std::scoped_lock lock(videoMutex_, soundMutex_);
		taker_ = std::move(taker);
		videoFormat_ = {};
		sounding_ = false;
	}

	void OnPicture(IMediaSample *sample, MediaType &type)
	{
		std::lock_guard lock(videoMutex_);
		if(!taker_.picture)
			return;
		AM_MEDIA_TYPE *changed = nullptr;
		if(sample->GetMediaType(&changed) == S_OK && changed)
		{
			// (the console changed its picture, and the card follows)
			type = MediaType(*changed);
			MediaType::Free(changed);
			videoFormat_ = {};
			rate_ = 0;
		}
		if(videoFormat_.pixels == CapturePixels::Unknown)
		{
			videoFormat_ = FormatOf(type.Get());
			if(videoFormat_.pixels == CapturePixels::Unknown)
				return;
			if(rate_ > 0)
			{
				videoFormat_.rate = rate_;
				videoFormat_.per = per_;
			}
			stride_ = StrideOf(type.Get(), videoFormat_);
			taker_.format(videoFormat_, ColoursOf(type.Get()));
		}
		BYTE *data = nullptr;
		const long length = sample->GetActualDataLength();
		if(length <= 0 || FAILED(sample->GetPointer(&data)) || !data)
			return;
		REFERENCE_TIME start = 0, end = 0;
		const HRESULT timed = sample->GetTime(&start, &end);
		taker_.picture(data, static_cast<size_t>(length), stride_, timed == S_OK || timed == VFW_S_NO_STOP_TIME ? start / 10 : -1);
	}

	void OnSound(IMediaSample *sample, MediaType &type)
	{
		std::lock_guard lock(soundMutex_);
		if(!taker_.sound)
			return;
		const WAVEFORMATEX *wave = SoundOf(type.Get());
		if(!wave)
			return;
		if(!sounding_)
		{
			sounding_ = true;
			taker_.soundFormat(wave->nChannels, wave->nSamplesPerSec);
		}
		BYTE *data = nullptr;
		const long length = sample->GetActualDataLength();
		const size_t each = static_cast<size_t>(wave->nChannels) * sizeof(int16_t);
		if(length > 0 && SUCCEEDED(sample->GetPointer(&data)) && data)
			taker_.sound(reinterpret_cast<const int16_t *>(data), static_cast<size_t>(length) / each);
	}

	void OnEnd()
	{
		if(graph_)
		{
			wil::com_ptr<IMediaEventSink> events;
			if(SUCCEEDED(graph_->QueryInterface(IID_PPV_ARGS(&events))))
				events->Notify(EC_COMPLETE, S_OK, reinterpret_cast<LONG_PTR>(static_cast<IBaseFilter *>(this)));
		}
	}

	FILTER_STATE State() const { return state_; }

	// IUnknown
	STDMETHODIMP QueryInterface(REFIID id, void **out) override
	{
		if(!out)
			return E_POINTER;
		*out = id == IID_IUnknown || id == IID_IPersist || id == IID_IMediaFilter || id == IID_IBaseFilter ? static_cast<IBaseFilter *>(this) : nullptr;
		if(!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP_(ULONG) AddRef() override { return ++count_; }
	STDMETHODIMP_(ULONG) Release() override
	{
		const ULONG left = --count_;
		if(left == 0)
			delete this;
		return left;
	}

	// IPersist, IMediaFilter
	STDMETHODIMP GetClassID(CLSID *) override { return E_NOTIMPL; }
	STDMETHODIMP Stop() override
	{
		state_ = State_Stopped;
		return S_OK;
	}
	STDMETHODIMP Pause() override
	{
		state_ = State_Paused;
		return S_OK;
	}
	STDMETHODIMP Run(REFERENCE_TIME) override
	{
		state_ = State_Running;
		return S_OK;
	}
	STDMETHODIMP GetState(DWORD, FILTER_STATE *out) override
	{
		if(!out)
			return E_POINTER;
		*out = state_;
		return S_OK;
	}
	STDMETHODIMP SetSyncSource(IReferenceClock *clock) override
	{
		clock_ = clock;
		return S_OK;
	}
	STDMETHODIMP GetSyncSource(IReferenceClock **out) override
	{
		if(!out)
			return E_POINTER;
		clock_.copy_to(out);
		return S_OK;
	}

	// IBaseFilter
	STDMETHODIMP EnumPins(IEnumPins **out) override;
	STDMETHODIMP FindPin(LPCWSTR id, IPin **out) override
	{
		if(!id || !out)
			return E_POINTER;
		*out = nullptr;
		for(ReceiverPin *pin : { &video_, &sound_ })
		{
			if(wcscmp(id, pin->Name()) == 0)
			{
				*out = pin;
				pin->AddRef();
				return S_OK;
			}
		}
		return VFW_E_NOT_FOUND;
	}
	STDMETHODIMP QueryFilterInfo(FILTER_INFO *out) override
	{
		if(!out)
			return E_POINTER;
		wcscpy_s(out->achName, L"Distalink");
		out->pGraph = graph_;
		if(graph_)
			graph_->AddRef();
		return S_OK;
	}
	STDMETHODIMP JoinFilterGraph(IFilterGraph *graph, LPCWSTR) override
	{
		graph_ = graph; // (not held: the graph holds us)
		return S_OK;
	}
	STDMETHODIMP QueryVendorInfo(LPWSTR *) override { return E_NOTIMPL; }

private:
	std::atomic<ULONG> count_{ 1 };
	ReceiverPin video_;
	ReceiverPin sound_;
	std::atomic<FILTER_STATE> state_{ State_Stopped };
	IFilterGraph *graph_ = nullptr;
	wil::com_ptr<IReferenceClock> clock_;
	// (each input is called on a thread of its own: one may not hold the other up)
	std::mutex videoMutex_;
	std::mutex soundMutex_;
	CaptureVideo::Taker taker_;
	CaptureFormat videoFormat_;
	int rate_ = 0;
	int per_ = 1;
	ptrdiff_t stride_ = 0;
	bool sounding_ = false;
};

class PinList final : public IEnumPins
{
public:
	PinList(Receiver *filter, ULONG at) : filter_(filter), at_(at) {}
	STDMETHODIMP QueryInterface(REFIID id, void **out) override
	{
		if(!out)
			return E_POINTER;
		*out = id == IID_IUnknown || id == IID_IEnumPins ? static_cast<IEnumPins *>(this) : nullptr;
		if(!*out)
			return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP_(ULONG) AddRef() override { return ++count_; }
	STDMETHODIMP_(ULONG) Release() override
	{
		const ULONG left = --count_;
		if(left == 0)
			delete this;
		return left;
	}
	STDMETHODIMP Next(ULONG wanted, IPin **out, ULONG *fetched) override
	{
		if(!out)
			return E_POINTER;
		ULONG given = 0;
		for(; given < wanted && at_ < 2; at_++, given++)
		{
			ReceiverPin &pin = at_ == 0 ? filter_->Video() : filter_->Sound();
			pin.AddRef();
			out[given] = &pin;
		}
		if(fetched)
			*fetched = given;
		return given == wanted ? S_OK : S_FALSE;
	}
	STDMETHODIMP Skip(ULONG count) override
	{
		at_ = std::min<ULONG>(2, at_ + count);
		return at_ < 2 ? S_OK : S_FALSE;
	}
	STDMETHODIMP Reset() override
	{
		at_ = 0;
		return S_OK;
	}
	STDMETHODIMP Clone(IEnumPins **out) override
	{
		if(!out)
			return E_POINTER;
		*out = new PinList(filter_.get(), at_);
		return S_OK;
	}

private:
	std::atomic<ULONG> count_{ 1 };
	wil::com_ptr<Receiver> filter_;
	ULONG at_;
};

STDMETHODIMP Receiver::EnumPins(IEnumPins **out)
{
	if(!out)
		return E_POINTER;
	*out = new PinList(this, 0);
	return S_OK;
}

STDMETHODIMP ReceiverPin::QueryInterface(REFIID id, void **out)
{
	if(!out)
		return E_POINTER;
	*out = nullptr;
	if(id == IID_IUnknown || id == IID_IPin)
		*out = static_cast<IPin *>(this);
	else if(id == IID_IMemInputPin)
		*out = static_cast<IMemInputPin *>(this);
	else
		return E_NOINTERFACE;
	AddRef();
	return S_OK;
}

STDMETHODIMP_(ULONG) ReceiverPin::AddRef()
{
	return filter_->AddRef();
}

STDMETHODIMP_(ULONG) ReceiverPin::Release()
{
	return filter_->Release();
}

STDMETHODIMP ReceiverPin::QueryPinInfo(PIN_INFO *out)
{
	if(!out)
		return E_POINTER;
	out->pFilter = filter_;
	filter_->AddRef();
	out->dir = PINDIR_INPUT;
	wcscpy_s(out->achName, name_);
	return S_OK;
}

STDMETHODIMP ReceiverPin::EnumMediaTypes(IEnumMediaTypes **out)
{
	if(!out)
		return E_POINTER;
	*out = new NoTypes();
	return S_OK;
}

STDMETHODIMP ReceiverPin::EndOfStream()
{
	if(major_ == MEDIATYPE_Video)
		filter_->OnEnd();
	return S_OK;
}

STDMETHODIMP ReceiverPin::Receive(IMediaSample *sample)
{
	if(!sample)
		return E_POINTER;
	if(flushing_)
		return S_FALSE;
	if(filter_->State() == State_Stopped)
		return VFW_E_WRONG_STATE;
	if(major_ == MEDIATYPE_Audio)
		filter_->OnSound(sample, type_);
	else
		filter_->OnPicture(sample, type_);
	return S_OK;
}

// ------------------------------------------------------------------- the capture

CaptureProblem ProblemOf(HRESULT hr)
{
	switch(hr)
	{
		case E_ACCESSDENIED:
			return CaptureProblem::Refused;
		case HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES): // (what a USB camera in use answers)
		case HRESULT_FROM_WIN32(ERROR_BUSY):
		case HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION):
			return CaptureProblem::InUse;
		case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
		case HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED):
		case HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST):
			return CaptureProblem::Gone;
		default:
			return CaptureProblem::Failed;
	}
}

class DirectShowCapture final : public CaptureVideo
{
public:
	~DirectShowCapture() override { Close(); }

	CaptureProblem Open(const CaptureDevice &device) override
	{
		Close();
		if(device.moniker.empty())
			return CaptureProblem::Failed;
		wil::com_ptr<IBindCtx> context;
		wil::com_ptr<IMoniker> moniker;
		ULONG eaten = 0;
		HRESULT hr = CreateBindCtx(0, &context);
		if(SUCCEEDED(hr))
			hr = MkParseDisplayName(context.get(), Widen(device.moniker).c_str(), &eaten, &moniker);
		if(SUCCEEDED(hr))
			hr = moniker->BindToObject(context.get(), nullptr, IID_PPV_ARGS(&card_));
		if(FAILED(hr))
		{
			LogWarn("capture", "DirectShow cannot open the card: {}", HresultText(hr));
			Close();
			return ProblemOf(hr);
		}
		video_ = FindOutput(MEDIATYPE_Video);
		if(!video_)
		{
			LogWarn("capture", "The card has no picture to give through DirectShow");
			Close();
			return CaptureProblem::NoFormat;
		}
		sound_ = FindOutput(MEDIATYPE_Audio);
		ReadFormats();
		if(OfferedCaptureFormats(formats_).empty())
		{
			Close();
			return CaptureProblem::NoFormat;
		}
		return CaptureProblem::None;
	}

	bool HasSound() const override { return static_cast<bool>(sound_); }

	CaptureProblem Start(const CaptureFormat &format, bool sound, Taker taker) override
	{
		if(!card_)
			return CaptureProblem::Failed;
		const auto chosen = std::find_if(offers_.begin(), offers_.end(), [&](const Offer &offer) { return offer.format == format; });
		if(chosen == offers_.end())
			return CaptureProblem::NoFormat;

		graph_ = wil::CoCreateInstanceNoThrow<IGraphBuilder>(CLSID_FilterGraph);
		HRESULT hr = graph_ ? S_OK : E_FAIL;
		receiver_.attach(new Receiver());
		if(SUCCEEDED(hr))
			hr = graph_->AddFilter(card_.get(), L"Card");
		if(SUCCEEDED(hr))
			hr = graph_->AddFilter(receiver_.get(), L"Distalink");
		if(SUCCEEDED(hr))
		{
			if(const auto config = video_.try_query<IAMStreamConfig>())
				hr = config->SetFormat(&chosen->type.Get());
		}
		if(FAILED(hr))
			return Fail("takes the format", hr);
		hr = graph_->ConnectDirect(video_.get(), &receiver_->Video(), &chosen->type.Get());
		// (a card that wrote its own type down differently: whatever it proposes, once told the format)
		if(FAILED(hr))
			hr = graph_->ConnectDirect(video_.get(), &receiver_->Video(), nullptr);
		if(FAILED(hr))
			return Fail("gives its pictures", hr);
		if(sound && sound_ && !ConnectSound())
			LogWarn("capture", "The card's sound cannot be used");

		// (asked for a rate it does not have, a card takes the nearest: what it took is what counts)
		if(const auto config = video_.try_query<IAMStreamConfig>())
		{
			AM_MEDIA_TYPE *taken = nullptr;
			if(SUCCEEDED(config->GetFormat(&taken)) && taken)
			{
				const CaptureFormat now = FormatOf(*taken);
				if(now.width == format.width && now.height == format.height && now.rate > 0 && now.RoundFps() != format.RoundFps())
				{
					LogInfo("capture", "The card gives {} pictures per second instead of {}", now.RoundFps(), format.RoundFps());
					receiver_->SetRate(now.rate, now.per);
				}
				MediaType::Free(taken);
			}
		}

		problem_ = taker.lost;
		receiver_->Give(std::move(taker));
		events_ = graph_.try_query<IMediaEvent>();
		control_ = graph_.try_query<IMediaControl>();
		hr = control_ ? control_->Run() : E_NOINTERFACE;
		if(SUCCEEDED(hr) && hr != S_OK)
		{
			// (on its way: some cards take a moment, and only then say that they cannot)
			OAFilterState state = State_Stopped;
			hr = control_->GetState(4000, &state);
		}
		if(FAILED(hr))
			return Fail("starts", hr);
		return CaptureProblem::None;
	}

	void Poll() override
	{
		if(!events_)
			return;
		long code = 0;
		LONG_PTR one = 0, two = 0;
		while(events_ && events_->GetEvent(&code, &one, &two, 0) == S_OK)
		{
			const LONG_PTR first = one, second = two;
			events_->FreeEventParams(code, one, two);
			CaptureProblem why = CaptureProblem::None;
			if(code == EC_DEVICE_LOST && second == 0)
				why = CaptureProblem::Gone;
			else if(code == EC_ERRORABORT || code == EC_STREAM_ERROR_STOPPED)
				why = ProblemOf(static_cast<HRESULT>(first));
			else if(code == EC_COMPLETE)
				why = CaptureProblem::Gone;
			if(why == CaptureProblem::None)
				continue;
			LogWarn("capture", "The card stopped (event {:#x}{})", code, why == CaptureProblem::Gone ? std::string() : ", " + HresultText(static_cast<HRESULT>(first)));
			events_.reset();
			if(problem_)
				problem_(why);
		}
	}

	void Close() override
	{
		if(receiver_)
			receiver_->Give({});
		if(control_)
			control_->Stop();
		if(graph_)
		{
			// (taken apart before it goes: what the card gave us must not outlive it)
			for(IPin *pin : { static_cast<IPin *>(video_.get()), static_cast<IPin *>(sound_.get()) })
			{
				wil::com_ptr<IPin> other;
				if(pin && SUCCEEDED(pin->ConnectedTo(&other)) && other)
				{
					graph_->Disconnect(pin);
					graph_->Disconnect(other.get());
				}
			}
			if(receiver_)
				graph_->RemoveFilter(receiver_.get());
			if(card_)
				graph_->RemoveFilter(card_.get());
		}
		events_.reset();
		control_.reset();
		graph_.reset();
		receiver_.reset();
		offers_.clear();
		formats_.clear();
		video_.reset();
		sound_.reset();
		card_.reset();
		problem_ = nullptr;
	}

	const char *Way() const override { return "DirectShow"; }

private:
	struct Offer
	{
		CaptureFormat format;
		MediaType type;
	};

	CaptureProblem Fail(const char *what, HRESULT hr)
	{
		LogWarn("capture", "The card is there, and none of it {}: {}", what, HresultText(hr));
		const CaptureProblem problem = ProblemOf(hr);
		Close();
		return problem;
	}

	/// The output of the card that gives this, the one made for capture first.
	wil::com_ptr<IPin> FindOutput(const GUID &major)
	{
		wil::com_ptr<IPin> best;
		int bestRank = 0;
		wil::com_ptr<IEnumPins> pins;
		if(FAILED(card_->EnumPins(&pins)))
			return best;
		wil::com_ptr<IPin> pin;
		while(pins->Next(1, pin.put(), nullptr) == S_OK)
		{
			PIN_DIRECTION direction = PINDIR_INPUT;
			if(FAILED(pin->QueryDirection(&direction)) || direction != PINDIR_OUTPUT || !Gives(pin.get(), major))
				continue;
			int rank = 1;
			if(const auto properties = pin.try_query<IKsPropertySet>())
			{
				GUID category{};
				DWORD size = 0;
				if(SUCCEEDED(properties->Get(AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY, nullptr, 0, &category, sizeof(category), &size)))
					rank = category == PIN_CATEGORY_CAPTURE ? 3 : category == PIN_CATEGORY_PREVIEW ? 2 : 0;
			}
			if(rank > bestRank)
			{
				best = pin;
				bestRank = rank;
			}
		}
		return best;
	}

	static bool Gives(IPin *pin, const GUID &major)
	{
		wil::com_ptr<IEnumMediaTypes> types;
		if(FAILED(pin->EnumMediaTypes(&types)) || !types)
			return false;
		AM_MEDIA_TYPE *type = nullptr;
		while(types->Next(1, &type, nullptr) == S_OK && type)
		{
			const bool yes = type->majortype == major;
			MediaType::Free(type);
			type = nullptr;
			if(yes)
				return true;
		}
		return false;
	}

	void Add(const AM_MEDIA_TYPE &type, REFERENCE_TIME every)
	{
		Offer offer{ {}, MediaType(type) };
		VideoParts parts;
		if(!PartsOf(offer.type.Get(), parts))
			return;
		if(every > 0)
			*parts.every = every;
		offer.format = FormatOf(offer.type.Get());
		if(offer.format.pixels == CapturePixels::Unknown || offer.format.rate <= 0
				|| std::any_of(offers_.begin(), offers_.end(), [&](const Offer &other) { return other.format == offer.format; }))
			return;
		formats_.push_back(offer.format);
		offers_.push_back(std::move(offer));
	}

	void ReadFormats()
	{
		const auto config = video_.try_query<IAMStreamConfig>();
		int count = 0, size = 0;
		if(config && SUCCEEDED(config->GetNumberOfCapabilities(&count, &size)) && count > 0 && size >= static_cast<int>(sizeof(VIDEO_STREAM_CONFIG_CAPS)))
		{
			std::vector<BYTE> room(static_cast<size_t>(size));
			for(int i = 0; i < count; i++)
			{
				AM_MEDIA_TYPE *type = nullptr;
				if(config->GetStreamCaps(i, &type, room.data()) != S_OK || !type)
					continue;
				AddRange(*type, *reinterpret_cast<const VIDEO_STREAM_CONFIG_CAPS *>(room.data()));
				MediaType::Free(type);
			}
		}
		if(!offers_.empty())
			return;
		wil::com_ptr<IEnumMediaTypes> types;
		if(FAILED(video_->EnumMediaTypes(&types)) || !types)
			return;
		AM_MEDIA_TYPE *type = nullptr;
		while(types->Next(1, &type, nullptr) == S_OK && type)
		{
			Add(*type, 0);
			MediaType::Free(type);
			type = nullptr;
		}
	}

	/// A line of what the card can do: one size, at the rate it is written with and those between
	/// the slowest and the fastest it says it can be set to. (Not the sizes between its smallest
	/// and its largest: drivers fill these in without having them.)
	void AddRange(const AM_MEDIA_TYPE &type, const VIDEO_STREAM_CONFIG_CAPS &caps)
	{
		if(type.majortype != MEDIATYPE_Video)
			return;
		static constexpr std::array<REFERENCE_TIME, 11> kRates = { 41666, 69444, 83333, 166666, 166833, 200000, 333333, 333667, 400000, 416666, 417083 };
		Add(type, 0);
		if(caps.MinFrameInterval <= 0 || caps.MaxFrameInterval <= caps.MinFrameInterval)
			return;
		for(const REFERENCE_TIME every : kRates)
		{
			// (a rate the card writes 166667 is the one written 166666 here)
			if(every >= caps.MinFrameInterval - 1 && every <= caps.MaxFrameInterval + 1)
				Add(type, std::clamp(every, caps.MinFrameInterval, caps.MaxFrameInterval));
		}
	}

	bool ConnectSound()
	{
		wil::com_ptr<IEnumMediaTypes> types;
		if(FAILED(sound_->EnumMediaTypes(&types)) || !types)
			return false;
		// The first in 16 bits, at 48 kHz (HDMI's own rate) if there is one.
		MediaType chosen;
		bool found = false;
		AM_MEDIA_TYPE *type = nullptr;
		while(types->Next(1, &type, nullptr) == S_OK && type)
		{
			const WAVEFORMATEX *wave = SoundOf(*type);
			const bool better = wave && (!found || (wave->nSamplesPerSec == 48000 && SoundOf(chosen.Get())->nSamplesPerSec != 48000));
			if(better)
			{
				chosen = MediaType(*type);
				found = true;
			}
			MediaType::Free(type);
			type = nullptr;
		}
		if(!found)
			return false;
		const WAVEFORMATEX *wave = SoundOf(chosen.Get());
		if(const auto config = sound_.try_query<IAMStreamConfig>())
			config->SetFormat(&chosen.Get());
		// (half a second at a time is the custom: far too long to play with)
		if(const auto room = sound_.try_query<IAMBufferNegotiation>())
		{
			ALLOCATOR_PROPERTIES wanted{ -1, static_cast<long>(wave->nAvgBytesPerSec / 100 / wave->nBlockAlign * wave->nBlockAlign), -1, -1 };
			room->SuggestAllocatorProperties(&wanted);
		}
		return SUCCEEDED(graph_->ConnectDirect(sound_.get(), &receiver_->Sound(), &chosen.Get()));
	}

	wil::com_ptr<IBaseFilter> card_;
	wil::com_ptr<IPin> video_;
	wil::com_ptr<IPin> sound_;
	wil::com_ptr<IGraphBuilder> graph_;
	wil::com_ptr<Receiver> receiver_;
	wil::com_ptr<IMediaControl> control_;
	wil::com_ptr<IMediaEvent> events_;
	std::function<void(CaptureProblem)> problem_;
	std::vector<Offer> offers_;
};

} // namespace

std::unique_ptr<CaptureVideo> MakeDirectShowCapture()
{
	return std::make_unique<DirectShowCapture>();
}

std::unique_ptr<CaptureVideo> OpenCaptureCard(const CaptureDevice &device, bool older, CaptureProblem &problem)
{
	problem = CaptureProblem::Failed;
	CaptureProblem first = CaptureProblem::None;
	if(!device.path.empty() && !older)
	{
		auto capture = MakeMediaFoundationCapture();
		first = capture->Open(device);
		problem = first;
		if(first == CaptureProblem::None)
			return capture;
		// (refused or taken: DirectShow would be told the same; "not there" may only mean that
		// Media Foundation does not know this kind of source)
		if(first == CaptureProblem::Refused || first == CaptureProblem::InUse)
			return nullptr;
	}
	auto capture = MakeDirectShowCapture();
	const CaptureProblem second = capture->Open(device);
	if(second == CaptureProblem::None)
	{
		problem = second;
		return capture;
	}
	// (what DirectShow says is what happened to a card Media Foundation knows nothing of)
	problem = first == CaptureProblem::None || (second != CaptureProblem::Gone && first != CaptureProblem::NoSystem) ? second : first;
	return nullptr;
}

} // namespace psr
