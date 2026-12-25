#pragma once

#include <windows.h>

#include <d3d11.h>
#include <wil/com.h>

#include <map>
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
/// For frame generation (Estimate with bothSides) that is not enough, and the
/// estimate is made otherwise, measured against a test scene whose exact motion
/// is known (a walk among posts, people and walls, a HUD over it):
///  - following the slope of the picture finds a motion only as far as one of
///    its details reaches. On every level motions are therefore proposed (those
///    of the neighbours, the one the place had a picture earlier, the one found
///    from the other side, none, a few tries around) and the one that brings
///    the two pictures together is kept, before the slope refines it;
///  - the motion is found twice, for the points of the current picture and for
///    those of the previous one, each from its own side: at the border of
///    whatever moves, each picture shows things the other does not;
///  - the two fields are then set against each other: a texel takes, among the
///    motions around it, the one the pictures and the other field agree on, and
///    what the other picture does not show takes the motion of what looks like
///    it nearby (the ground behind a character moves with the ground).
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
		/// The same motion for the points of the previous picture: a point at p in
		/// the previous picture is at p - xy in the current one. Found on its own,
		/// from the previous picture's side: where the two pictures do not show the
		/// same things (what one covers, the other does not), the two fields differ,
		/// and that is how whoever builds pictures in between knows it.
		ID3D11ShaderResourceView *flowPrevious = nullptr;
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
	/// The last motion as Estimate gives it, in pixels of the picture it was given. nullptr: none.
	ID3D11ShaderResourceView *LastMotion() const { return havePrevious_ ? motion_.resource.get() : nullptr; }

	bool Init(ID3D11Device *device, ID3D11DeviceContext *context);
	/// Frees everything Init and Estimate created (shaders, surfaces, read-backs):
	/// Ready() is false until Init is called again, and every Result and Field
	/// handed out before points to freed textures.
	void Release();
	bool Ready() const { return ready_; }
	/// Forgets the previous picture: the next result reports a reset.
	void Reset();
	/// A motion field half as fine (a quarter of the picture's size each way for a
	/// 1080p stream instead of half): less than half the work, for a graphics card
	/// that cannot keep the pace, and about the same pictures in between (measured:
	/// 3.05 % of the picture visibly off instead of 2.79 % on the test scene). Takes
	/// effect at the next estimate, which starts afresh.
	void SetLight(bool light);
	bool Light() const { return light_; }

	/// color: the current picture (any RGB format), width x height pixels.
	/// bothSides: the motion is also found for the points of the previous picture
	/// (Field::flowPrevious), and searched as well as followed (see Solve): what
	/// building pictures in between needs, at about four times the cost. Without
	/// it the estimate is the one a temporal upscaler was tuned with.
	bool Estimate(ID3D11ShaderResourceView *color, int width, int height, Result &result, bool bothSides = false);

	/// Development aid: paints the last trust map into a target, in grey.
	void VisualizeTrust(ID3D11RenderTargetView *target, int width, int height);
	/// Development aid: paints the last motion field into a target (hue =
	/// direction, brightness = speed, saturating at maxPixels), after removing
	/// an expected motion: what remains is the error when the truth is known.
	void Visualize(ID3D11RenderTargetView *target, int width, int height, float maxPixels, float expectedX = 0, float expectedY = 0);
	/// Development aid: replaces the last result by the same motion everywhere
	/// (to see what the upscaler does when handed the exact motion of a test clip).
	void Overwrite(float x, float y);
	/// Development aid: draws the result again from the field, after WriteField
	/// replaced it (the exact motion of a test scene handed to the upscaler).
	void Refresh();
	/// Development aid: reads the last motion field back (slow, blocks the GPU).
	bool Summarize(Summary &summary);
	/// Development aids: the last field (see Field::flow) as pairs of floats, row
	/// after row (slow, blocks the GPU), and the same the other way: the field
	/// replaced by motions known from elsewhere (the exact ones of a test scene).
	/// previous: the field of the previous picture's points (Field::flowPrevious).
	bool ReadField(std::vector<float> &motion, int &width, int &height, bool previous = false);
	bool WriteField(const std::vector<float> &motion, int width, int height, bool previous = false);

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
		Surface tint[2];  // what colour they have (see PSTint): what the search compares as well
		Surface gradient;
		Surface tensor;
		Surface scratch;
		Surface products;
		Surface confidence; // motion weighted by how sure it is, with a mip chain
		Surface flow[3];
	};

	struct Constants
	{
		float size0[4];
		float size1[4];
		float args[4];
		float args2[4];
		float args3[4];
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
	/// The motion of one picture (target: its index in Level::luma) towards the
	/// other, from the smallest level to the finest, into `out` (sign: -1 keeps
	/// the opposite motion). prior, priorMode: a motion known from elsewhere, see
	/// PSSearch. measureChange: this is the pass that tells a change of scene.
	void Solve(int target, const Surface *prior, float priorMode, bool measureChange, Surface &out, float sign, bool search);

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	bool ready_ = false;
	std::map<ID3D11PixelShader *, const char *> names_; // (development aid: see PassTimer)

	wil::com_ptr<ID3D11VertexShader> vertexShader_;
	wil::com_ptr<ID3D11PixelShader> psLuma_;
	wil::com_ptr<ID3D11PixelShader> psTint_;
	wil::com_ptr<ID3D11PixelShader> psDown_;
	wil::com_ptr<ID3D11PixelShader> psSoften_;
	wil::com_ptr<ID3D11PixelShader> psGradient_;
	wil::com_ptr<ID3D11PixelShader> psTensor_;
	wil::com_ptr<ID3D11PixelShader> psBlurH_;
	wil::com_ptr<ID3D11PixelShader> psBlurV_;
	wil::com_ptr<ID3D11PixelShader> psProducts_;
	wil::com_ptr<ID3D11PixelShader> psProductsCubic_;
	wil::com_ptr<ID3D11PixelShader> psSolve_;
	wil::com_ptr<ID3D11PixelShader> psSearch_;
	wil::com_ptr<ID3D11PixelShader> psChoose_;
	wil::com_ptr<ID3D11PixelShader> psMark_;
	wil::com_ptr<ID3D11PixelShader> psAgree_;
	wil::com_ptr<ID3D11PixelShader> psBorder_;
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
	bool light_ = false;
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
	// The two fields of the last estimate, at the size of the finest level: [1] the
	// current picture's points, [0] the previous picture's (Field::flowPrevious).
	Surface fields_[2];
	Surface history_;      // the current picture's field of the estimate before: where things were going
	bool haveHistory_ = false;
	Field field_;
	float extra_[4] = { 0, 0, 0, 0 }; // second set of arguments of the next pass (args2 in the shaders)
	float wide_ = 0;                  // and its third (args3.x, args3.y, args3.z)
	float span_ = 0;
	float wideStep_ = 1;
	const Surface *tint_ = nullptr;   // the colours of this picture and of the other one, for the next pass
	const Surface *tintOther_ = nullptr;
	bool tintKnown_[2] = {};          // they were taken from the picture of that turn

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
