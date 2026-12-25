#pragma once

#include "render/MotionEstimator.h"

#include <windows.h>

#include <d3d11.h>
#include <wil/com.h>

namespace psr {

/// Builds the pictures shown between two pictures of the stream ("frame
/// generation"): x2 shows one in-between picture, x6 shows five.
///
/// A picture at instant t between the previous one (t = 0) and the current one
/// (t = 1) is made by putting every point of both pictures where its motion
/// says it is at that instant. The motion comes from MotionEstimator, for the
/// points of the current picture and for those of the previous one.
///
/// Nothing is asked of a pixel of the in-between picture ("which motion
/// explains you?"): two places that look alike prove nothing, and that question
/// wipes out a thin thing passing over a plain ground, or drags a fixed text
/// along with what moves behind it. Each texel of the two motion fields is
/// placed, as a small square, where it lands at the instant asked for; where
/// several land on the same pixel, the one in front is kept:
///
///  - what only one of the two pictures shows is behind: the other picture does
///    not show it because something covers it there;
///  - what covers, in one picture, something the other one showed is in front
///    of anything else both pictures show;
///  - failing that, what moves most: when the camera turns or slides, what is
///    near goes by faster.
///
/// What is fixed on the screen (the texts, bars and frames of a HUD) is told
/// from the pictures themselves, not from the motion: a detail that shows the
/// same pattern at the same place in both pictures, interval after interval,
/// is shown as it is and never read from elsewhere.
///
/// A pixel is then read from both pictures along the motion that landed on it,
/// from one only when only that one shows it. Where nothing lands (what neither
/// picture shows), what stands next to it goes on. And between two unrelated
/// pictures (a change of scene), no in-between at all: the nearer of the two.
///
/// What does not move is copied exactly: a fixed HUD stays as sharp as in the
/// pictures of the stream.
///
/// All calls: render thread, with the Direct3D device lock held. Every call
/// leaves the vertex and pixel shader stages in an unspecified state.
class FrameGenerator
{
public:
	bool Init(ID3D11Device *device, ID3D11DeviceContext *context);
	/// Frees everything Init created and every surface made since: Ready() is
	/// false until Init is called again.
	void Release();
	bool Ready() const { return ready_; }
	/// Drops what Begin was given: nothing more is generated until the next Begin.
	void Reset();

	/// Once per stream picture, after the motion estimate and before Generate.
	/// previous / current: the two pictures as they are shown, width x height,
	/// same format. false: nothing can be generated for this interval.
	bool Begin(const MotionEstimator::Field &field, ID3D11ShaderResourceView *previous, ID3D11ShaderResourceView *current, int width,
			int height);
	/// The picture at instant t into target, of the size given to Begin. Between the
	/// two (0 < t < 1), or beyond the current one (1 < t <= kFurthest): every point is
	/// then carried on along its motion, as if it went on moving as it did.
	bool Generate(float t, ID3D11RenderTargetView *target);
	static constexpr float kFurthest = 3.0f;
	/// The motion of each place of that picture alone, for whoever has another way of making it
	/// (see PictureGuide): from the current picture towards the previous one, in texels of the
	/// field. nullptr: none. Good until the next call.
	ID3D11ShaderResourceView *Motion(float t);
	/// The one the last picture was made with.
	ID3D11ShaderResourceView *LastMotion() const { return vectors_.resource.get(); }
	/// One texel, x: 1 when the two pictures are of one scene, 0 when they are not (see PSJudge).
	ID3D11ShaderResourceView *Scene() const { return scene_[sceneNow_].resource.get(); }
	int FieldWidth() const { return fieldWidth_; }
	int FieldHeight() const { return fieldHeight_; }
	/// Development aid (DISTALINK_FG="beyond=1"): pictures beyond the current one wanted in a series.
	static bool TestBeyond();
	/// Once per stream picture, after the last Generate (or instead of any).
	void End();

	/// Development aid: 0 the picture, 1 the motion chosen (hue = direction),
	/// 2 where each pixel comes from (red: previous only, green: both, blue:
	/// current only, white: nothing to believe), 3 what is taken for fixed on
	/// the screen (white, over the picture dimmed).
	void SetDebugView(int view) { debugView_ = view; }

private:
	struct Surface
	{
		wil::com_ptr<ID3D11Texture2D> texture;
		wil::com_ptr<ID3D11RenderTargetView> view;
		wil::com_ptr<ID3D11ShaderResourceView> resource;
		wil::com_ptr<ID3D11UnorderedAccessView> writable; // (what a compute shader writes)
		int width = 0;
		int height = 0;
	};

	/// Same layout as the cbuffer FrameGenParams of framegen.hlsl.
	struct Constants
	{
		float fieldSize[4];
		float outSize[4];
		float args[4];
		float args2[4];
		float args3[4];
		float args4[4];
	};

	/// mips: with its smaller copies, down to one texel (not with compute).
	bool CreateSurface(Surface &surface, int width, int height, DXGI_FORMAT format, bool compute = false, bool mips = false);
	bool EnsureSurfaces(int width, int height);
	void ReleaseSurfaces();
	void SetConstants(float t, bool current, float share);
	/// What the shaders read; `writing` is left out (a surface is never read and written at once).
	void BindResources(const Surface *writing, bool computeStage);
	/// A pass over the whole target.
	void Pass(ID3D11PixelShader *shader, const Surface *writing, ID3D11RenderTargetView *target, int targetWidth, int targetHeight, float t,
			bool current = false);
	/// The texels of one picture's field where they are `share` of the way along their
	/// motion (see CSPlace); hiding: only marked, those the other picture does not show.
	void Place(bool current, float share, bool hiding, const Surface &target);

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	bool ready_ = false;

	wil::com_ptr<ID3D11VertexShader> vertexShader_;
	wil::com_ptr<ID3D11PixelShader> psSeen_;
	wil::com_ptr<ID3D11PixelShader> psMatched_;
	wil::com_ptr<ID3D11PixelShader> psJudge_;
	wil::com_ptr<ID3D11PixelShader> psRank_;
	wil::com_ptr<ID3D11PixelShader> psDetail_;
	wil::com_ptr<ID3D11PixelShader> psFixed_;
	wil::com_ptr<ID3D11PixelShader> psMerge_;
	wil::com_ptr<ID3D11PixelShader> psCompose_;
	wil::com_ptr<ID3D11ComputeShader> csPlace_;
	wil::com_ptr<ID3D11ComputeShader> csHide_;
	wil::com_ptr<ID3D11SamplerState> samplerLinear_;
	wil::com_ptr<ID3D11SamplerState> samplerPoint_;
	wil::com_ptr<ID3D11RasterizerState> rasterizer_;
	wil::com_ptr<ID3D11Buffer> constants_;

	int fieldWidth_ = 0;
	int fieldHeight_ = 0;
	// Per texel of the previous picture [0] and of the current one [1]:
	Surface seen_[2];      // does the other picture show this point too?
	Surface hides_[2];     // is something the other picture shows behind it?
	Surface rank_[2];      // how far in front it is drawn, from the two
	Surface land_[2];      // what lands on each texel of the in-between picture, from that picture (see CSPlace)
	Surface matched_;      // how much of the two is found again both ways: its smallest mip, for the whole picture
	Surface scene_[2];     // are they of one scene: this interval's answer and the one before, in turn
	int sceneNow_ = 0;
	bool sceneKnown_ = false;
	Surface vectors_;      // the in-between picture's motion, from the two
	// What is fixed on the screen (see PSFixed), at twice the field's size:
	Surface detail_;       // what each pixel stands out by in the two pictures
	Surface fixed_[2];     // this interval's answer and the one before, in turn
	int fixedNow_ = 0;
	bool fixedKnown_ = false;

	// The interval being generated (between Begin and End).
	MotionEstimator::Field field_;
	ID3D11ShaderResourceView *previous_ = nullptr;
	ID3D11ShaderResourceView *current_ = nullptr;
	int outWidth_ = 0;
	int outHeight_ = 0;
	bool open_ = false;
	bool fixedPass_ = false; // (the pass being set up is PSFixed: its figures go where the others' are)
	int debugView_ = 0;
};

} // namespace psr
