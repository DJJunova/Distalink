#pragma once

#include <windows.h>

#include <d3d11.h>
#include <wil/com.h>

#include <string>
#include <vector>

namespace psr {

/// Finds, for every pixel of the current picture, where it was in the previous
/// one. A video stream carries no such information, yet a temporal upscaler
/// (DLSS) cannot work without it.
///
/// This is a dense pyramidal Lucas-Kanade optical flow run entirely in pixel
/// shaders: both pictures are reduced to a pyramid of luma images, the motion
/// is found on the smallest one and refined level by level.
///
/// Two things matter as much as the precision itself:
///  - where the picture has no texture (a sky) or only edges in one direction,
///    the motion cannot be seen locally. Such pixels take the motion of the
///    textured areas around them, and failing that of the picture as a whole:
///    otherwise the border of every object would drag the flat area next to it;
///  - static areas are snapped to an exact zero, because a temporal upscaler
///    that keeps re-sampling its history by a few hundredths of a pixel blurs it.
///
/// All calls: render thread, with the Direct3D device lock held. Every call
/// leaves the pixel-shader stage in an unspecified state.
class MotionEstimator
{
public:
	struct Result
	{
		/// RG16F, same size as the picture: add the vector (in pixels) to a
		/// pixel's position to get its position in the previous picture.
		ID3D11Texture2D *texture = nullptr;
		ID3D11ShaderResourceView *view = nullptr;
		/// One channel, 0 to 1, smaller than the picture: how far a picture
		/// accumulated along this motion deserves to be shown. Low where nothing
		/// moves (there is nothing to accumulate, a plain upscale is sharper),
		/// where the motion does not explain the picture, and right after a
		/// change of scene; it rises and falls over a few frames.
		ID3D11ShaderResourceView *trust = nullptr;
		/// The picture has nothing in common with what came before (first one,
		/// change of scene): whoever accumulates pictures should start afresh.
		bool reset = false;
	};

	struct Summary
	{
		double meanX = 0, meanY = 0;     // pixels of the full picture
		double medianX = 0, medianY = 0; // the most common motion, more or less
		double agree = 0;                // share of vectors within 0.15 pixel of the median
		double spread = 0;               // RMS distance to the mean vector
		double still = 0;                // share of vectors that are exactly zero
		/// When the true motion is known and the same everywhere (test clips):
		/// mean distance to it, share of vectors within 0.1 and 0.25 pixel.
		bool expected = false;
		double errorMean = 0, within10 = 0, within25 = 0;
		/// Mean of the vectors within half a pixel of the truth, minus the truth:
		/// the systematic part of the error, without the outliers.
		double biasX = 0, biasY = 0;
		double residual = 0;         // mean luma difference left once the motion is compensated
	};

	/// What the last estimate leaves for whoever builds pictures between the two
	/// it compared (the frame generator). Valid until the next call to Estimate.
	struct Field
	{
		/// RGBA16F, width x height: xy = motion of the current picture towards the
		/// previous one, in pixels of this field; z = luma difference left once it
		/// is compensated; w = 1 where it moves, 0 where it was set to zero.
		ID3D11Texture2D *flowTexture = nullptr;
		ID3D11ShaderResourceView *flow = nullptr;
		/// Luma of the two pictures at the size of the field (R16_UNORM).
		ID3D11ShaderResourceView *lumaCurrent = nullptr;
		ID3D11ShaderResourceView *lumaPrevious = nullptr;
		/// Leftover difference with a mip chain: its smallest mip is the mean over
		/// the picture, above `sceneChange` when the two pictures are unrelated.
		ID3D11ShaderResourceView *change = nullptr;
		float sceneChange = 0;
		int width = 0;
		int height = 0;
		/// false: there was no previous picture to compare with.
		bool valid = false;
	};
	Field LastField() const { return field_; }

	bool Init(ID3D11Device *device, ID3D11DeviceContext *context);
	/// Frees everything Init and Estimate created (shaders, surfaces, read-backs):
	/// Ready() is false until Init is called again, and every Result and Field
	/// handed out before points to freed textures.
	void Release();
	bool Ready() const { return ready_; }
	/// Forgets the previous picture: the next result reports a reset.
	void Reset();

	/// color: the current picture (any RGB format), width x height pixels.
	bool Estimate(ID3D11ShaderResourceView *color, int width, int height, Result &result);

	/// Development aid: paints the last trust map into a target, in grey.
	void VisualizeTrust(ID3D11RenderTargetView *target, int width, int height);
	/// Development aid: paints the last motion field into a target (hue =
	/// direction, brightness = speed, saturating at maxPixels), after removing
	/// an expected motion: what remains is the error when the truth is known.
	void Visualize(ID3D11RenderTargetView *target, int width, int height, float maxPixels, float expectedX = 0, float expectedY = 0);
	/// Development aid: replaces the last result by the same motion everywhere
	/// (to see what the upscaler does when handed the exact motion of a test clip).
	void Overwrite(float x, float y);
	/// Development aid: reads the last motion field back (slow, blocks the GPU).
	bool Summarize(Summary &summary);

private:
	struct Surface
	{
		wil::com_ptr<ID3D11Texture2D> texture;
		wil::com_ptr<ID3D11RenderTargetView> view;
		wil::com_ptr<ID3D11ShaderResourceView> resource;
		int width = 0;
		int height = 0;
	};

	struct Level
	{
		int width = 0;
		int height = 0;
		Surface luma[2];  // this picture and the previous one, swapped every frame
		Surface match[2]; // the same, smoothed: what the two pictures are compared on
		Surface gradient;
		Surface tensor;
		Surface scratch;
		Surface products;
		Surface confidence; // motion weighted by how sure it is, with a mip chain
		Surface flow[2];
	};

	struct Constants
	{
		float size0[4];
		float size1[4];
		float args[4];
		float args2[4];
	};

	bool CreateSurface(Surface &surface, int width, int height, DXGI_FORMAT format, bool mipChain = false);
	bool EnsureSurfaces(int width, int height);
	void ReleaseSurfaces();
	void Pass(ID3D11PixelShader *shader, ID3D11RenderTargetView *target, int targetWidth, int targetHeight, int sourceWidth,
			int sourceHeight, ID3D11ShaderResourceView *t0, ID3D11ShaderResourceView *t1, ID3D11ShaderResourceView *t2,
			ID3D11ShaderResourceView *t3, float a0 = 0, float a1 = 0, float a2 = 0, float a3 = 0);
	void Pass(ID3D11PixelShader *shader, const Surface &target, int sourceWidth, int sourceHeight, ID3D11ShaderResourceView *t0,
			ID3D11ShaderResourceView *t1 = nullptr, ID3D11ShaderResourceView *t2 = nullptr, ID3D11ShaderResourceView *t3 = nullptr,
			float a0 = 0, float a1 = 0, float a2 = 0, float a3 = 0);
	bool PollSceneChange();

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	bool ready_ = false;

	wil::com_ptr<ID3D11VertexShader> vertexShader_;
	wil::com_ptr<ID3D11PixelShader> psLuma_;
	wil::com_ptr<ID3D11PixelShader> psDown_;
	wil::com_ptr<ID3D11PixelShader> psSoften_;
	wil::com_ptr<ID3D11PixelShader> psGradient_;
	wil::com_ptr<ID3D11PixelShader> psTensor_;
	wil::com_ptr<ID3D11PixelShader> psBlurH_;
	wil::com_ptr<ID3D11PixelShader> psBlurV_;
	wil::com_ptr<ID3D11PixelShader> psProducts_;
	wil::com_ptr<ID3D11PixelShader> psProductsCubic_;
	wil::com_ptr<ID3D11PixelShader> psSolve_;
	wil::com_ptr<ID3D11PixelShader> psMedian_;
	wil::com_ptr<ID3D11PixelShader> psConfidence_;
	wil::com_ptr<ID3D11PixelShader> psSpread_;
	wil::com_ptr<ID3D11PixelShader> psSmooth_;
	wil::com_ptr<ID3D11PixelShader> psResidual_;
	wil::com_ptr<ID3D11PixelShader> psSettle_;
	wil::com_ptr<ID3D11PixelShader> psTrustRaw_;
	wil::com_ptr<ID3D11PixelShader> psTrust_;
	wil::com_ptr<ID3D11PixelShader> psGrey_;
	wil::com_ptr<ID3D11PixelShader> psMotion_;
	wil::com_ptr<ID3D11PixelShader> psVisualize_;
	wil::com_ptr<ID3D11SamplerState> samplerLinear_;
	wil::com_ptr<ID3D11SamplerState> samplerPoint_;
	wil::com_ptr<ID3D11RasterizerState> rasterizer_;
	wil::com_ptr<ID3D11Buffer> constants_;

	int width_ = 0;
	int height_ = 0;
	std::vector<Level> levels_;
	int finest_ = 0;       // level the motion is refined down to
	int full_ = 0;         // finest level that gets the whole treatment (the ones below are only refined)
	int changeLevel_ = 0;  // level whose leftover difference tells a change of scene
	int current_ = 0;      // index of this picture's luma in Level::luma
	bool havePrevious_ = false;
	Surface zero_;         // 1x1, "no motion yet"
	Surface motion_;       // the result, full size
	Surface trust_[2];     // this frame's and the previous one's, size of the finest level
	Surface change_;       // leftover difference with a mip chain down to 1x1
	UINT changeLastMip_ = 0;
	Surface *settled_ = nullptr;
	Field field_;
	float settleDrop_[2] = { 0, 0 }; // second pair of arguments of the settling pass

	struct Readback
	{
		wil::com_ptr<ID3D11Texture2D> staging;
		bool pending = false;
	};
	Readback readbacks_[3];
	int readbackIndex_ = 0;
	wil::com_ptr<ID3D11Texture2D> summaryStaging_;
};

} // namespace psr
