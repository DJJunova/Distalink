#include "util/Picture.h"

#include "util/Log.h"
#include "util/Strings.h"
#include "util/WindowCapture.h"

#include <objbase.h>
#include <shlwapi.h>
#include <wil/com.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>

namespace psr {

namespace {

/// COM for the time of a call, whatever the thread did about it.
struct ComHere
{
	const bool started = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
	~ComHere()
	{
		if(started)
			CoUninitialize();
	}
};

std::shared_ptr<StillPicture> Decode(IWICImagingFactory *factory, IWICBitmapDecoder *decoder, int maxWidth, int maxHeight)
{
	wil::com_ptr<IWICBitmapFrameDecode> frame;
	UINT width = 0, height = 0;
	if(FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0 || width > 32768 || height > 32768)
		return nullptr;
	wil::com_ptr<IWICBitmapSource> source = frame;

	// (a photograph says which way up it is)
	WICBitmapTransformOptions turn = WICBitmapTransformRotate0;
	wil::com_ptr<IWICMetadataQueryReader> metadata;
	if(SUCCEEDED(frame->GetMetadataQueryReader(&metadata)) && metadata)
	{
		PROPVARIANT value;
		PropVariantInit(&value);
		if(SUCCEEDED(metadata->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value)) && value.vt == VT_UI2)
			turn = value.uiVal == 3 ? WICBitmapTransformRotate180 : value.uiVal == 6 ? WICBitmapTransformRotate90 : value.uiVal == 8 ? WICBitmapTransformRotate270
																																	: WICBitmapTransformRotate0;
		PropVariantClear(&value);
	}
	const bool lying = turn == WICBitmapTransformRotate90 || turn == WICBitmapTransformRotate270;
	const double scale = std::min({ 1.0, static_cast<double>(lying ? maxHeight : maxWidth) / width, static_cast<double>(lying ? maxWidth : maxHeight) / height });
	if(scale < 1.0)
	{
		wil::com_ptr<IWICBitmapScaler> scaler;
		const UINT toWidth = std::max(1u, static_cast<UINT>(std::lround(width * scale))), toHeight = std::max(1u, static_cast<UINT>(std::lround(height * scale)));
		if(FAILED(factory->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(source.get(), toWidth, toHeight, WICBitmapInterpolationModeFant)))
			return nullptr;
		source = scaler;
	}
	wil::com_ptr<IWICFormatConverter> converter;
	if(FAILED(factory->CreateFormatConverter(&converter))
			|| FAILED(converter->Initialize(source.get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
		return nullptr;
	source = converter;
	if(turn != WICBitmapTransformRotate0)
	{
		// (turned from a copy in memory: a decoder gives its rows one after the other)
		wil::com_ptr<IWICBitmap> copy;
		wil::com_ptr<IWICBitmapFlipRotator> rotator;
		if(FAILED(factory->CreateBitmapFromSource(source.get(), WICBitmapCacheOnLoad, &copy)) || FAILED(factory->CreateBitmapFlipRotator(&rotator))
				|| FAILED(rotator->Initialize(copy.get(), turn)))
			return nullptr;
		source = rotator;
	}
	if(FAILED(source->GetSize(&width, &height)))
		return nullptr;
	auto picture = std::make_shared<StillPicture>();
	picture->width = static_cast<int>(width);
	picture->height = static_cast<int>(height);
	picture->pixels.resize(static_cast<size_t>(width) * height * 4);
	if(FAILED(source->CopyPixels(nullptr, width * 4, static_cast<UINT>(picture->pixels.size()), picture->pixels.data())))
		return nullptr;
	return picture;
}

} // namespace

std::shared_ptr<StillPicture> LoadPicture(const std::filesystem::path &file, int maxWidth, int maxHeight)
{
	const ComHere com;
	wil::com_ptr<IWICImagingFactory> factory;
	wil::com_ptr<IWICBitmapDecoder> decoder;
	if(FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
			|| FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)))
		return nullptr;
	return Decode(factory.get(), decoder.get(), maxWidth, maxHeight);
}

std::shared_ptr<StillPicture> LoadPicture(const std::vector<uint8_t> &bytes, int maxWidth, int maxHeight)
{
	const ComHere com;
	wil::com_ptr<IWICImagingFactory> factory;
	wil::com_ptr<IWICStream> stream;
	wil::com_ptr<IWICBitmapDecoder> decoder;
	if(bytes.empty() || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || FAILED(factory->CreateStream(&stream))
			|| FAILED(stream->InitializeFromMemory(const_cast<BYTE *>(bytes.data()), static_cast<DWORD>(bytes.size())))
			|| FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)))
		return nullptr;
	return Decode(factory.get(), decoder.get(), maxWidth, maxHeight);
}

StillPicture Reduced(const StillPicture &picture, int width, int height)
{
	StillPicture out;
	if(!picture.Usable() || width <= 0 || height <= 0)
		return out;
	width = std::min(width, picture.width);
	height = std::min(height, picture.height);
	out.width = width;
	out.height = height;
	out.pixels.resize(static_cast<size_t>(width) * height * 4);
	for(int y = 0; y < height; y++)
	{
		const int y0 = static_cast<int>(static_cast<int64_t>(y) * picture.height / height);
		const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * picture.height / height));
		for(int x = 0; x < width; x++)
		{
			const int x0 = static_cast<int>(static_cast<int64_t>(x) * picture.width / width);
			const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<int64_t>(x + 1) * picture.width / width));
			uint32_t sum[3] = {};
			for(int v = y0; v < y1; v++)
			{
				const uint8_t *p = picture.pixels.data() + (static_cast<size_t>(v) * picture.width + x0) * 4;
				for(int u = x0; u < x1; u++, p += 4)
				{
					sum[0] += p[0];
					sum[1] += p[1];
					sum[2] += p[2];
				}
			}
			const uint32_t count = static_cast<uint32_t>((y1 - y0) * (x1 - x0));
			uint8_t *q = out.pixels.data() + (static_cast<size_t>(y) * width + x) * 4;
			for(int c = 0; c < 3; c++)
				q[c] = static_cast<uint8_t>((sum[c] + count / 2) / count);
			q[3] = 255;
		}
	}
	return out;
}

bool SavePicture(const std::filesystem::path &file, const StillPicture &picture, int quality)
{
	if(!picture.Usable())
		return false;
	const ComHere com;
	std::filesystem::path beside = file;
	beside.replace_extension(L".new.jpg");
	if(!SaveBgraImage(beside, picture.pixels.data(), static_cast<uint32_t>(picture.width), static_cast<uint32_t>(picture.height), static_cast<uint32_t>(picture.width) * 4,
			   quality))
		return false;
	if(MoveFileExW(beside.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING))
		return true;
	LogWarn("app", "Cannot put {} in place (error {})", Narrow(file.filename().wstring()), GetLastError());
	DeleteFileW(beside.c_str());
	return false;
}

} // namespace psr
