#include "capture/CaptureSound.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <audioclient.h>
#include <avrt.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <algorithm>

namespace psr {

void CaptureSound::Open(const std::string &input, Taker taker, How how)
{
	Close();
	failed_ = false;
	refused_ = false;
	stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if(!stop_)
	{
		failed_ = true;
		return;
	}
	thread_ = std::thread([this, input, taker = std::move(taker), how]() mutable { Run(std::move(input), std::move(taker), how); });
}

void CaptureSound::Close()
{
	if(thread_.joinable())
	{
		SetEvent(stop_);
		thread_.join();
	}
	if(stop_)
		CloseHandle(stop_);
	stop_ = nullptr;
}

void CaptureSound::Run(std::string input, Taker taker, How how)
{
	SetThreadDescription(GetCurrentThread(), L"Distalink card sound");
	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const HRESULT hr = Listen(input, taker, how);
	if(FAILED(hr))
	{
		LogWarn("capture", "The card's sound cannot be taken: {}", HresultText(hr));
		refused_ = hr == E_ACCESSDENIED;
		failed_ = true;
	}
	if(SUCCEEDED(com))
		CoUninitialize();
}

HRESULT CaptureSound::Listen(const std::string &input, const Taker &taker, How how)
{
	const auto enumerator = wil::CoCreateInstanceNoThrow<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator));
	if(!enumerator)
		return E_FAIL;
	wil::com_ptr<IMMDevice> device;
	wil::com_ptr<IAudioClient> client;
	HRESULT hr = enumerator->GetDevice(Widen(input).c_str(), &device);
	if(SUCCEEDED(hr))
		hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.put_void());
	wil::unique_cotaskmem_ptr<WAVEFORMATEX> mix;
	if(SUCCEEDED(hr))
		hr = client->GetMixFormat(wil::out_param(mix));
	if(FAILED(hr))
		return hr;

	// As many channels and the rate Windows runs it at, in the 16 bits the rest works with.
	WAVEFORMATEXTENSIBLE format{};
	format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	format.Format.nChannels = std::clamp<WORD>(mix->nChannels, 1, 8);
	format.Format.nSamplesPerSec = mix->nSamplesPerSec;
	format.Format.wBitsPerSample = 16;
	format.Format.nBlockAlign = static_cast<WORD>(format.Format.nChannels * 2);
	format.Format.nAvgBytesPerSec = format.Format.nSamplesPerSec * format.Format.nBlockAlign;
	format.Format.cbSize = sizeof(format) - sizeof(format.Format);
	format.Samples.wValidBitsPerSample = 16;
	format.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
	if(mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->nChannels == format.Format.nChannels)
		format.dwChannelMask = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(mix.get())->dwChannelMask;
	if(format.dwChannelMask == 0)
		format.dwChannelMask = format.Format.nChannels == 1 ? KSAUDIO_SPEAKER_MONO : format.Format.nChannels == 2 ? KSAUDIO_SPEAKER_STEREO : 0;

	const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
			| (how.played ? static_cast<DWORD>(AUDCLNT_STREAMFLAGS_LOOPBACK) : 0u);
	hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format.Format, nullptr);
	wil::unique_event_nothrow ready;
	wil::com_ptr<IAudioCaptureClient> capture;
	if(SUCCEEDED(hr))
		hr = ready.create();
	if(SUCCEEDED(hr))
		hr = client->SetEventHandle(ready.get());
	if(SUCCEEDED(hr))
		hr = client->GetService(IID_PPV_ARGS(&capture));
	if(SUCCEEDED(hr))
		hr = client->Start();
	if(FAILED(hr))
		return hr;
	const bool pairs = how.pairs && format.Format.nChannels == 1 && format.Format.nSamplesPerSec == 96000;
	LogInfo("capture", "Sound: {} channels at {} Hz{}", format.Format.nChannels, format.Format.nSamplesPerSec, pairs ? " (really stereo at 48000 Hz)" : "");
	if(pairs)
		taker.format(2, 48000);
	else
		taker.format(format.Format.nChannels, format.Format.nSamplesPerSec);

	DWORD task = 0;
	const HANDLE priority = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
	std::vector<int16_t> silence, paired;
	const auto hand = [&](const int16_t *pcm, UINT32 frames) {
		if(!pairs)
		{
			taker.sound(pcm, frames);
			return;
		}
		// (a sample left alone waits for its other side)
		paired.insert(paired.end(), pcm, pcm + frames);
		const size_t whole = paired.size() / 2;
		taker.sound(paired.data(), whole);
		paired.erase(paired.begin(), paired.begin() + static_cast<ptrdiff_t>(whole * 2));
	};
	const HANDLE handles[] = { stop_, ready.get() };
	while(SUCCEEDED(hr) && WaitForMultipleObjects(2, handles, FALSE, 2000) != WAIT_OBJECT_0)
	{
		UINT32 waiting = 0;
		while(SUCCEEDED(hr = capture->GetNextPacketSize(&waiting)) && waiting != 0)
		{
			BYTE *data = nullptr;
			UINT32 frames = 0;
			DWORD said = 0;
			hr = capture->GetBuffer(&data, &frames, &said, nullptr, nullptr);
			if(hr != S_OK)
				break;
			if(said & AUDCLNT_BUFFERFLAGS_SILENT)
			{
				silence.assign(static_cast<size_t>(frames) * format.Format.nChannels, 0);
				hand(silence.data(), frames);
			}
			else
				hand(reinterpret_cast<const int16_t *>(data), frames);
			capture->ReleaseBuffer(frames);
		}
	}
	client->Stop();
	if(priority)
		AvRevertMmThreadCharacteristics(priority);
	return FAILED(hr) ? hr : S_OK;
}

} // namespace psr
