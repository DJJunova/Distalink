// A capture card through Media Foundation: the way for what follows the USB video standard
// (nearly every recent card and adapter), and for the drivers written for Windows' own model.
// The pictures are taken as the card sends them, without any of Windows' converters between.
#include "capture/CaptureVideo.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wil/com.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <mutex>

namespace psr {

namespace {

constexpr DWORD kVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

/// The media libraries are not on every Windows (the N editions), and are only loaded for a
/// card: Distalink.exe is linked to them "on demand", which must not be tried in vain.
bool MediaFoundationThere()
{
	static const bool there = [] {
		for(const wchar_t *name : { L"mfplat.dll", L"mf.dll", L"mfreadwrite.dll" })
		{
			if(!LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
				return false;
		}
		return true;
	}();
	return there;
}

CaptureProblem ProblemOf(HRESULT hr)
{
	switch(hr)
	{
		case E_ACCESSDENIED:
			return CaptureProblem::Refused;
		case MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED:
		case MF_E_NO_CAPTURE_DEVICES_AVAILABLE:
		case HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED):
		case HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST):
		case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
		case HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND):
		case HRESULT_FROM_WIN32(ERROR_DEVICE_REMOVED):
			return CaptureProblem::Gone;
		case MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED:
		case MF_E_HW_MFT_FAILED_START_STREAMING:
		case HRESULT_FROM_WIN32(ERROR_BUSY):
		case HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION):
		case HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES):
			return CaptureProblem::InUse;
		default:
			return CaptureProblem::Failed;
	}
}

CapturePixels PixelsOf(const GUID &subtype)
{
	if(subtype == MFVideoFormat_NV12)
		return CapturePixels::Nv12;
	if(subtype == MFVideoFormat_P010)
		return CapturePixels::P010;
	if(subtype == MFVideoFormat_I420 || subtype == MFVideoFormat_IYUV)
		return CapturePixels::I420;
	if(subtype == MFVideoFormat_YV12)
		return CapturePixels::Yv12;
	if(subtype == MFVideoFormat_YUY2)
		return CapturePixels::Yuy2;
	if(subtype == MFVideoFormat_UYVY)
		return CapturePixels::Uyvy;
	if(subtype == MFVideoFormat_RGB24)
		return CapturePixels::Rgb24;
	if(subtype == MFVideoFormat_RGB32 || subtype == MFVideoFormat_ARGB32)
		return CapturePixels::Bgra;
	if(subtype == MFVideoFormat_MJPG)
		return CapturePixels::Mjpeg;
	return CapturePixels::Unknown;
}

CaptureFormat FormatOf(IMFMediaType *type)
{
	CaptureFormat format;
	GUID subtype{};
	UINT32 width = 0, height = 0, rate = 0, per = 0;
	if(FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)))
		return format;
	if(FAILED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &rate, &per)) || rate == 0 || per == 0)
		return format;
	format.width = static_cast<int>(width);
	format.height = static_cast<int>(height);
	format.rate = static_cast<int>(rate);
	format.per = static_cast<int>(per);
	format.pixels = PixelsOf(subtype);
	return format;
}

CaptureColours ColoursOf(IMFMediaType *type)
{
	CaptureColours colours;
	switch(MFGetAttributeUINT32(type, MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_Unknown))
	{
		case MFNominalRange_0_255:
			colours.range = CaptureColours::Range::Full;
			break;
		case MFNominalRange_16_235:
			colours.range = CaptureColours::Range::Limited;
			break;
		default:
			break;
	}
	switch(MFGetAttributeUINT32(type, MF_MT_YUV_MATRIX, MFVideoTransferMatrix_Unknown))
	{
		case MFVideoTransferMatrix_BT601:
			colours.matrix = CaptureColours::Matrix::Bt601;
			break;
		case MFVideoTransferMatrix_BT709:
			colours.matrix = CaptureColours::Matrix::Bt709;
			break;
		case MFVideoTransferMatrix_BT2020_10:
		case MFVideoTransferMatrix_BT2020_12:
			colours.matrix = CaptureColours::Matrix::Bt2020;
			break;
		default:
			break;
	}
	// (only what says HDR is believed: a card describes its 10-bit pictures as it does the
	// others, whatever the console sends)
	if(MFGetAttributeUINT32(type, MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_Unknown) == MFVideoTransFunc_2084)
		colours.light = CaptureColours::Light::Pq;
	return colours;
}

class MediaFoundationCapture final : public CaptureVideo
{
public:
	explicit MediaFoundationCapture(IMFMediaSource *given) : given_(given) {}
	~MediaFoundationCapture() override { Close(); }

	CaptureProblem Open(const CaptureDevice &device) override
	{
		Close();
		if(device.path.empty())
			return CaptureProblem::NoFormat;
		if(!MediaFoundationThere())
			return CaptureProblem::NoSystem;
		HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
		if(FAILED(hr))
		{
			LogWarn("capture", "Media Foundation did not start: {}", HresultText(hr));
			return CaptureProblem::NoSystem;
		}
		started_ = true;

		if(given_)
		{
			source_ = given_;
			return ReadFormats();
		}
		wil::com_ptr<IMFAttributes> where;
		hr = MFCreateAttributes(&where, 2);
		if(SUCCEEDED(hr))
			hr = where->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
		if(SUCCEEDED(hr))
			hr = where->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, Widen(device.path).c_str());
		if(SUCCEEDED(hr))
			hr = MFCreateDeviceSource(where.get(), &source_);
		if(FAILED(hr))
		{
			LogWarn("capture", "Media Foundation cannot open the card: {}", HresultText(hr));
			const CaptureProblem problem = ProblemOf(hr);
			Close();
			return problem;
		}
		return ReadFormats();
	}

	CaptureProblem Start(const CaptureFormat &format, bool, Taker taker) override
	{
		if(!reader_)
			return CaptureProblem::Failed;
		const auto chosen = std::find_if(types_.begin(), types_.end(), [&](const Type &type) { return type.format == format; });
		if(chosen == types_.end())
			return CaptureProblem::NoFormat;
		HRESULT hr = reader_->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
		if(SUCCEEDED(hr))
			hr = reader_->SetStreamSelection(kVideo, TRUE);
		if(SUCCEEDED(hr))
			hr = reader_->SetCurrentMediaType(kVideo, nullptr, chosen->type.get());
		if(FAILED(hr))
		{
			LogWarn("capture", "The card refuses the format {}: {}", format.Id(), HresultText(hr));
			return ProblemOf(hr);
		}
		taker.format(format, ColoursOf(chosen->type.get()));
		listener_->Listen(this, std::move(taker), chosen->format, StrideOf(chosen->type.get(), chosen->format));
		hr = reader_->ReadSample(kVideo, 0, nullptr, nullptr, nullptr, nullptr);
		if(FAILED(hr))
		{
			listener_->Listen(nullptr, {}, {}, 0);
			LogWarn("capture", "The card does not start: {}", HresultText(hr));
			return ProblemOf(hr);
		}
		return CaptureProblem::None;
	}

	void Close() override
	{
		// (after this, no picture is being handed over and none will be)
		if(listener_)
			listener_->Listen(nullptr, {}, {}, 0);
		types_.clear();
		formats_.clear();
		reader_.reset();
		listener_.Reset();
		if(source_)
			source_->Shutdown();
		source_.reset();
		if(started_)
			MFShutdown();
		started_ = false;
	}

	const char *Way() const override { return "Media Foundation"; }

private:
	struct Type
	{
		CaptureFormat format;
		wil::com_ptr<IMFMediaType> type;
	};

	/// What the reader calls, on threads of its own. It outlives the capture if it must.
	class Listener final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMFSourceReaderCallback>
	{
	public:
		void Listen(MediaFoundationCapture *owner, Taker taker, const CaptureFormat &format, ptrdiff_t stride)
		{
			std::lock_guard lock(mutex_);
			owner_ = owner;
			taker_ = std::move(taker);
			format_ = format;
			stride_ = stride;
		}

		IFACEMETHODIMP OnReadSample(HRESULT status, DWORD, DWORD flags, LONGLONG time, IMFSample *sample) override
		{
			std::lock_guard lock(mutex_);
			if(!owner_)
				return S_OK;
			if(FAILED(status) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)))
			{
				LogWarn("capture", "The card stopped: {}", HresultText(status));
				Lost(FAILED(status) ? ProblemOf(status) : CaptureProblem::Gone);
				return S_OK;
			}
			if(flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
				Changed();
			if(sample)
				Hand(sample, time);
			const HRESULT hr = owner_->reader_->ReadSample(kVideo, 0, nullptr, nullptr, nullptr, nullptr);
			if(FAILED(hr))
			{
				LogWarn("capture", "The card gives no more pictures: {}", HresultText(hr));
				Lost(ProblemOf(hr));
			}
			return S_OK;
		}

		IFACEMETHODIMP OnFlush(DWORD) override { return S_OK; }
		IFACEMETHODIMP OnEvent(DWORD, IMFMediaEvent *) override { return S_OK; }

	private:
		void Lost(CaptureProblem why)
		{
			owner_ = nullptr;
			if(taker_.lost)
				taker_.lost(why);
		}

		void Changed()
		{
			wil::com_ptr<IMFMediaType> type;
			if(FAILED(owner_->reader_->GetCurrentMediaType(kVideo, &type)))
				return;
			const CaptureFormat now = FormatOf(type.get());
			if(now.pixels == CapturePixels::Unknown)
				return;
			format_ = now;
			stride_ = StrideOf(type.get(), now);
			taker_.format(now, ColoursOf(type.get()));
		}

		void Hand(IMFSample *sample, LONGLONG time)
		{
			// (one buffer as a rule; several are put together by Windows)
			DWORD count = 0;
			wil::com_ptr<IMFMediaBuffer> buffer;
			if(FAILED(sample->GetBufferCount(&count)) || count == 0
					|| FAILED(count == 1 ? sample->GetBufferByIndex(0, &buffer) : sample->ConvertToContiguousBuffer(&buffer)))
				return;
			const int64_t timeUs = time / 10;
			// The lines may not follow each other: a buffer in two dimensions says how they lie.
			if(!format_.Compressed())
			{
				if(const auto flat = buffer.try_query<IMF2DBuffer2>())
				{
					BYTE *top = nullptr, *start = nullptr;
					LONG pitch = 0;
					DWORD length = 0;
					if(SUCCEEDED(flat->Lock2DSize(MF2DBuffer_LockFlags_Read, &top, &pitch, &start, &length)))
					{
						taker_.picture(start, length, pitch, timeUs);
						flat->Unlock2D();
						return;
					}
				}
			}
			BYTE *data = nullptr;
			DWORD length = 0;
			if(SUCCEEDED(buffer->Lock(&data, nullptr, &length)))
			{
				taker_.picture(data, length, format_.Compressed() ? 0 : stride_, timeUs);
				buffer->Unlock();
			}
		}

		std::mutex mutex_;
		MediaFoundationCapture *owner_ = nullptr;
		Taker taker_;
		CaptureFormat format_;
		ptrdiff_t stride_ = 0;
	};

	/// 0: the lines follow each other. (Only what says otherwise is worth saying.)
	static ptrdiff_t StrideOf(IMFMediaType *type, const CaptureFormat &format)
	{
		if(format.Compressed())
			return 0;
		UINT32 stride = 0;
		if(SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) && stride != 0)
			return static_cast<ptrdiff_t>(static_cast<INT32>(stride));
		// (what Windows writes RGB as when it says nothing)
		if(format.pixels == CapturePixels::Rgb24)
			return -static_cast<ptrdiff_t>((format.width * 3 + 3) & ~3);
		if(format.pixels == CapturePixels::Bgra)
			return -static_cast<ptrdiff_t>(format.width) * 4;
		return 0;
	}

	CaptureProblem ReadFormats()
	{
		listener_ = Microsoft::WRL::Make<Listener>();
		wil::com_ptr<IMFAttributes> how;
		HRESULT hr = MFCreateAttributes(&how, 3);
		if(SUCCEEDED(hr))
			hr = how->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, listener_.Get());
		if(SUCCEEDED(hr))
			hr = how->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, TRUE);
		if(SUCCEEDED(hr))
			hr = how->SetUINT32(MF_LOW_LATENCY, TRUE);
		if(SUCCEEDED(hr))
			hr = MFCreateSourceReaderFromMediaSource(source_.get(), how.get(), &reader_);
		if(FAILED(hr))
		{
			LogWarn("capture", "Media Foundation cannot read from the card: {}", HresultText(hr));
			const CaptureProblem problem = ProblemOf(hr);
			Close();
			return problem;
		}
		for(DWORD i = 0; i < 2000; i++)
		{
			wil::com_ptr<IMFMediaType> type;
			if(FAILED(reader_->GetNativeMediaType(kVideo, i, &type)))
				break;
			const CaptureFormat format = FormatOf(type.get());
			if(format.pixels == CapturePixels::Unknown)
				continue;
			formats_.push_back(format);
			types_.push_back({ format, std::move(type) });
		}
		if(OfferedCaptureFormats(formats_).empty())
		{
			Close();
			return CaptureProblem::NoFormat;
		}
		return CaptureProblem::None;
	}

	const wil::com_ptr<IMFMediaSource> given_;
	bool started_ = false;
	wil::com_ptr<IMFMediaSource> source_;
	wil::com_ptr<IMFSourceReader> reader_;
	Microsoft::WRL::ComPtr<Listener> listener_;
	std::vector<Type> types_;
};

} // namespace

std::unique_ptr<CaptureVideo> MakeMediaFoundationCapture(IMFMediaSource *given)
{
	return std::make_unique<MediaFoundationCapture>(given);
}

} // namespace psr
