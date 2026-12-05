#include "util/WindowCapture.h"

#include "util/Log.h"
#include "util/Strings.h"

#include <wil/com.h>
#include <wincodec.h>

namespace psr {

bool SaveBgraImage(const std::filesystem::path &file, const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t stride,
		int jpegQuality)
{
	if(!pixels || !width || !height)
		return false;

	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);

	const std::wstring extension = file.extension().wstring();
	const bool jpeg = _wcsicmp(extension.c_str(), L".jpg") == 0 || _wcsicmp(extension.c_str(), L".jpeg") == 0;
	const bool bmp = _wcsicmp(extension.c_str(), L".bmp") == 0;

	wil::com_ptr<IWICImagingFactory> factory;
	HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
	if(FAILED(hr))
		return false;

	wil::com_ptr<IWICStream> stream;
	hr = factory->CreateStream(&stream);
	if(SUCCEEDED(hr))
		hr = stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE);
	// (from here on the file exists, created for this picture)
	const bool created = SUCCEEDED(hr);
	wil::com_ptr<IWICBitmapEncoder> encoder;
	if(SUCCEEDED(hr))
		hr = factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : bmp ? GUID_ContainerFormatBmp : GUID_ContainerFormatPng, nullptr, &encoder);
	if(SUCCEEDED(hr))
		hr = encoder->Initialize(stream.get(), WICBitmapEncoderNoCache);

	wil::com_ptr<IWICBitmapFrameEncode> frame;
	wil::com_ptr<IPropertyBag2> properties;
	if(SUCCEEDED(hr))
		hr = encoder->CreateNewFrame(&frame, &properties);
	if(SUCCEEDED(hr) && jpeg && properties)
	{
		PROPBAG2 option{};
		wchar_t name[] = L"ImageQuality";
		option.pstrName = name;
		VARIANT value;
		VariantInit(&value);
		value.vt = VT_R4;
		value.fltVal = static_cast<float>(jpegQuality) / 100.0f;
		properties->Write(1, &option, &value);
	}
	if(SUCCEEDED(hr))
		hr = frame->Initialize(properties.get());
	if(SUCCEEDED(hr))
		hr = frame->SetSize(width, height);

	// The alpha channel of a captured frame is meaningless: write opaque pixels.
	WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
	if(SUCCEEDED(hr))
		hr = frame->SetPixelFormat(&format);
	if(SUCCEEDED(hr))
	{
		wil::com_ptr<IWICBitmap> bitmap;
		hr = factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGR, stride, stride * height,
				const_cast<BYTE *>(pixels), &bitmap);
		wil::com_ptr<IWICFormatConverter> converter;
		if(SUCCEEDED(hr))
			hr = factory->CreateFormatConverter(&converter);
		if(SUCCEEDED(hr))
			hr = converter->Initialize(bitmap.get(), format, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
		if(SUCCEEDED(hr))
			hr = frame->WriteSource(converter.get(), nullptr);
	}
	if(SUCCEEDED(hr))
		hr = frame->Commit();
	if(SUCCEEDED(hr))
		hr = encoder->Commit();

	if(FAILED(hr))
	{
		LogError("capture", "Cannot write {}: {}", Narrow(file.wstring()), HresultText(hr));
		// The stream had already created the file: an empty or cut picture must not
		// stay in the captures (the file is closed first, then removed).
		frame.reset();
		properties.reset();
		encoder.reset();
		stream.reset();
		if(created)
			DeleteFileW(file.c_str());
	}
	return SUCCEEDED(hr);
}

} // namespace psr
