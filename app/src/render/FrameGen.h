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
/// (t = 1) is made of both: every pixel reads the previous picture t of the way
/// back along its motion and the current one (1 - t) of the way forward, and
/// mixes the two. The motion comes from MotionEstimator (current towards
/// previous); three things decide how clean the result is:
///
///  - which motion a pixel of the in-between picture has. Along the border of
///    something that moves, the field holds two motions (the object's and the
///    background's): each pixel tries the motions found around it, and zero,
///    and keeps the one for which the two pictures show the same thing;
///  - what to show where only one of the two pictures has it: behind a moving
///    object the background exists in one picture only. The picture whose own
///    motion, at the place read, agrees with the motion chosen is the one that
///    shows the right thing; the other is left out instead of being mixed in
///    (which is what draws a ghost around moving objects);
///  - what to do when nothing can be trusted (smoke, flashes, a motion too large
///    to be found): the plain mix of the two pictures, which blurs but invents
///    nothing. And between two unrelated pictures (a change of scene), no
///    in-between at all: the nearer of the two.
///
/// What does not move is copied exactly: a fixed HUD stays as sharp as in the
/// pictures of the stream.
///
/// All calls: render thread, with the Direct3D device lock held. Every call
/// leaves the pixel-shader stage in an unspecified state.
class FrameGenerator
{
public:
	bool Init(ID3D11Device *device, ID3D11DeviceContext *context);
	/// Frees everything Init created and every surface made since (motion of the
	/// in-between pictures, motion of the interval before): Ready() is false until
	/// Init is called again.
	void Release();
	bool Ready() const { return ready_; }
	/// Forgets the interval before: the next one has no "motion one interval earlier".
	/// Also drops what Begin was given (nothing more is generated until the next Begin).
	void Reset();

	/// Once per stream picture, after the motion estimate and before Generate.
	/// previous / current: the two pictures as they are shown, width x height,
	/// same format. false: nothing can be generated for this interval.
	bool Begin(const MotionEstimator::Field &field, ID3D11ShaderResourceView *previous, ID3D11ShaderResourceView *current, int width,
			int height);
	/// The picture at instant t (0 < t < 1) into target, of the size given to Begin.
	bool Generate(float t, ID3D11RenderTargetView *target);
	/// Once per stream picture, after the last Generate (or instead of any):
	/// this interval's motion becomes "the motion one interval earlier".
	void End(const MotionEstimator::Field &field);

	/// Development aid: 0 the picture, 1 the motion chosen (hue = direction),
	/// 2 where each pixel comes from (red: previous only, green: both, blue:
	/// current only, white: the plain mix).
	void SetDebugView(int view) { debugView_ = view; }

private:
	struct Surface
	{
		wil::com_ptr<ID3D11Texture2D> texture;
		wil::com_ptr<ID3D11RenderTargetView> view;
		wil::com_ptr<ID3D11ShaderResourceView> resource;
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

	bool CreateSurface(Surface &surface, int width, int height, DXGI_FORMAT format);
	bool EnsureSurfaces(int width, int height);
	void Pass(ID3D11PixelShader *shader, ID3D11RenderTargetView *target, int targetWidth, int targetHeight, float t);

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	bool ready_ = false;

	wil::com_ptr<ID3D11VertexShader> vertexShader_;
	wil::com_ptr<ID3D11PixelShader> psVectors_;
	wil::com_ptr<ID3D11PixelShader> psPropagate_;
	wil::com_ptr<ID3D11PixelShader> psCompose_;
	wil::com_ptr<ID3D11SamplerState> samplerLinear_;
	wil::com_ptr<ID3D11SamplerState> samplerPoint_;
	wil::com_ptr<ID3D11RasterizerState> rasterizer_;
	wil::com_ptr<ID3D11Buffer> constants_;

	int fieldWidth_ = 0;
	int fieldHeight_ = 0;
	Surface vectors_[2];   // the motion of the in-between picture: first choice, then settled among neighbours
	Surface flowPrevious_; // the estimator's field of the interval before
	bool havePrevious_ = false;

	// The interval being generated (between Begin and End).
	MotionEstimator::Field field_;
	ID3D11ShaderResourceView *previous_ = nullptr;
	ID3D11ShaderResourceView *current_ = nullptr;
	ID3D11ShaderResourceView *vectorsView_ = nullptr;
	int outWidth_ = 0;
	int outHeight_ = 0;
	bool open_ = false;
	int debugView_ = 0;
};

} // namespace psr
