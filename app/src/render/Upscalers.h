#pragma once

#include <d3d11.h>

#include <cstdint>
#include <string>

struct PsrUpscalersApi;
struct PsrUpContext;

namespace psr {

/// One picture handed to an upscaler of the optional module (see psr_upscalers.h).
struct UpscalerFrame
{
	uint32_t technology = 0;           // Upscalers::Fsr, Xess or Copy
	ID3D11Texture2D *color = nullptr;  // SDR RGB picture (8 or 10 bits per colour), inWidth x inHeight
	ID3D11Texture2D *motion = nullptr; // RG16F, pixels of the input, current -> previous
	ID3D11Texture2D *output = nullptr; // outWidth x outHeight, same format as `color`
	int inWidth = 0;
	int inHeight = 0;
	int outWidth = 0;
	int outHeight = 0;
	/// Forget the previous pictures (first one, change of scene).
	bool reset = false;
	/// Time since the previous picture, 0 when unknown.
	float frameMs = 0;
	/// FSR: 0 lets the driver choose (FSR 4 where the card has it), 3 keeps to FSR 3.1.
	int generation = 0;
	float sharpness = 0;
	/// What a vector of `motion` is multiplied by to give pixels of the input.
	float motionScaleX = 1;
	float motionScaleY = 1;
};

/// The upscalers that only exist for Direct3D 12 (AMD FSR, Intel XeSS), through
/// the optional module distalink_upscalers.dll: it opens a Direct3D 12 device of
/// its own on the same graphics card and exchanges pictures with this program's
/// Direct3D 11 device. Without the module nothing here is available, and the
/// program is the same.
///
/// All calls: render thread, with the Direct3D device lock held.
class Upscalers
{
public:
	enum Technology : uint32_t
	{
		Fsr = 1,
		Xess = 2,
		Copy = 128, // (test) the picture as it is, through the same path
	};

	~Upscalers();

	/// The module's library is in the "upscalers" folder next to the program.
	static bool ModuleInstalled();
	/// "missing", "installed", or "incompatible" (made for another version).
	static const char *ModuleState();

	bool Init(ID3D11Device *device, ID3D11DeviceContext *context);
	void Shutdown();
	bool Ready() const { return context_ != nullptr; }

	bool Available(Technology technology) const { return (features_ & technology) != 0; }
	/// "FSR 3.1.6", "XeSS 3.0.2"...: what the technology really is on this card.
	std::string Name(Technology technology) const;
	bool Upscale(const UpscalerFrame &frame);
	/// Frees the upscaler in use; the pictures it shares and its device stay until Shutdown.
	void Release();

private:
	const PsrUpscalersApi *api_ = nullptr;
	PsrUpContext *context_ = nullptr;
	uint32_t features_ = 0;
};

} // namespace psr
