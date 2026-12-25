#pragma once

#include "render/MotionEstimator.h"

#include <windows.h>

#include <d3d11.h>
#include <wil/com.h>

namespace psr {

/// What goes around the pictures made between two of the game, whether one of NVIDIA's networks or
/// Distalink's own generator makes them (see RendererPictures.cpp).
///
/// Before: whoever makes them sees one flat picture. What a game lays over its scene (texts, bars,
/// icons) stays where it is while everything behind it moves, and a part of the one is carried
/// along with the other. What is fixed on the screen is told from the two pictures, picture after
/// picture, and those in between are made from the two without it.
///
/// After: the picture made is small and a little soft, but it says what is where. The two real
/// pictures have the same things at their full size. Each of its places is looked for in both,
/// among those the motion there leads to (Distalink's own, see FrameGenerator), and compared, patch
/// with patch: it is read from where it is found, and stays as it was made where it is not. Nothing
/// is drawn that was not there: no crumb, no ragged edge. What is fixed on the screen is then laid
/// back where it stands.
///
/// All calls: render thread, with the Direct3D device lock held.
class PictureGuide
{
public:
	/// (test only: a test run can replace any of them, see RendererPictures.cpp)
	struct Tuning
	{
		/// What is fixed on the screen is taken off (0: never).
		float screen = 1.0f;
		/// How alike the patterns of a place must be, picture after picture; how strong a detail; how
		/// long the memory of what stands there is, and how much of the detail of now it must hold.
		float alike = 0.6f;
		float alikeHigh = 0.85f;
		float least = 0.015f;
		float memoryMs = 200.0f;
		float share = 0.4f;
		float shareHigh = 0.65f;
		/// How alike a place and the one it would come from, had it moved with the scene, may be.
		float goes = 0.5f;
		float goesHigh = 0.75f;
		/// How much of what is around it (24 places) has to move for that to prove anything, and how
		/// much of the whole picture: with a camera that stands still, all the scenery is as fixed.
		float about = 9.0f;
		float aboutHigh = 15.0f;
		float moving = 0.35f;
		float movingHigh = 0.6f;
		/// How much a pixel of it may change between the two pictures and still be laid back.
		float back = 0.12f;
		float backHigh = 0.35f;
		/// The pixel around it goes too; what is behind it is looked for in the other picture.
		float spread = 1.0f;
		float behind = 1.0f;
		/// How far a place of a real picture may be from the picture made and still be taken for the
		/// same (0: the same, 1: unrelated); what the encoder leaves counts for nothing.
		float trust = 0.45f;
		float trustHigh = 0.75f;
		float noise = 0.02f;
		float refine = 1.0f;
		/// What a colour may go past those the picture made has right there by: as it is, and as a
		/// share of what they span.
		float margin = 0.03f;
		float marginShare = 0.3f;
		/// How sure of itself Distalink's own making of an instant has to be to be taken for a network's.
		float share1 = 0.15f;
		float share2 = 0.5f;
		/// ... and to be left as it is when it is alone.
		float calm1 = 0.2f;
		float calm2 = 0.7f;
		/// Development aid: 1 what is taken off, 2 the current picture without it, 3 how much of the
		/// two pictures is found again both ways, 4 how much of the picture moves.
		float view = 0.0f;
	};

	bool Init(ID3D11Device *device, ID3D11DeviceContext *context);
	void Release();
	bool Ready() const { return ready_; }
	/// It has all it needs to finish pictures of the size last given to Begin.
	bool Usable() const { return ready_ && trust_.texture; }
	/// What was fixed on the screen is forgotten: the next pair does not follow the last.
	void Reset() { known_ = false; }
	void Tune(const Tuning &tuning) { tuning_ = tuning; }

	/// The two pictures the others go between, at the size those are made at, same format.
	struct Pair
	{
		ID3D11ShaderResourceView *before = nullptr;
		ID3D11ShaderResourceView *current = nullptr;
		int width = 0;
		int height = 0;
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
		bool hdr = false;         // HDR10 values (PQ), in which the same difference is a smaller number
		double gapMs = 0;         // from the one to the other
		double motionTimes = 1.0; // how many times the motion given is the one between them
	};
	/// Once per pair, before anything is made of it, with the last motion known: the one between the
	/// two, or the one before. false: nothing is taken off, they are to be used as they are.
	bool Begin(const Pair &pair, const MotionEstimator::Field &field);
	/// The same two without what is fixed on the screen (after Begin).
	ID3D11Texture2D *Before() const { return without_[0].texture.get(); }
	ID3D11Texture2D *Current() const { return without_[1].texture.get(); }

	struct Making
	{
		float t = 0.5f;
		ID3D11ShaderResourceView *made = nullptr;    // what was made of that instant
		ID3D11ShaderResourceView *before = nullptr;  // the two pictures it was made from, at the same size
		ID3D11ShaderResourceView *current = nullptr;
		ID3D11ShaderResourceView *vectors = nullptr; // the motion at that instant (FrameGenerator::Motion)
		int fieldWidth = 0;
		int fieldHeight = 0;
		ID3D11ShaderResourceView *scene = nullptr;   // whether the two are of one scene (FrameGenerator::Scene)
		ID3D11ShaderResourceView *beforeFull = nullptr; // the two pictures as they are shown
		ID3D11ShaderResourceView *currentFull = nullptr;
		int outWidth = 0;
		int outHeight = 0;
	};
	/// The picture to show, from the one made and the two real ones.
	bool Finish(const Making &making, ID3D11RenderTargetView *target);
	/// What a network made of an instant, with what Distalink's own generator knows better of the same
	/// (alpha: how sure of itself it is), for Finish.
	ID3D11ShaderResourceView *Share(ID3D11ShaderResourceView *made, ID3D11ShaderResourceView *own);
	/// A picture made by Distalink's own generator at that size (alpha: how sure of itself it is)
	/// without its crumbs, for Finish. nullptr: it could not be done.
	ID3D11ShaderResourceView *Calm(ID3D11ShaderResourceView *made);
	ID3D11ShaderResourceView *BeforeView() const { return without_[0].resource.get(); }
	ID3D11ShaderResourceView *CurrentView() const { return without_[1].resource.get(); }

private:
	struct Surface
	{
		wil::com_ptr<ID3D11Texture2D> texture;
		wil::com_ptr<ID3D11RenderTargetView> view;
		wil::com_ptr<ID3D11ShaderResourceView> resource;
	};

	/// Same layout as the cbuffer GuideParams of guide.hlsl.
	struct Constants
	{
		float size[4];
		float outSize[4];
		float fieldSize[4];
		float args[4];
		float fixing[4];
		float fixing2[4];
		float trust[4];
		float more[4];
		float sharing[4];
		float finish[4];
		float coding[4];
		float moving[4];
	};

	/// smaller: with its smaller copies, down to a sixty-fourth.
	bool Create(Surface &surface, DXGI_FORMAT format, bool smaller = false);
	bool Create(Surface &surface, int width, int height, DXGI_FORMAT format, int levels);
	bool Ensure(int width, int height, DXGI_FORMAT format);
	void Pass(ID3D11PixelShader *shader, ID3D11RenderTargetView *first, ID3D11RenderTargetView *second, int width, int height);

	ID3D11Device *device_ = nullptr;
	ID3D11DeviceContext *context_ = nullptr;
	bool ready_ = false;
	Tuning tuning_;

	wil::com_ptr<ID3D11VertexShader> vertexShader_;
	wil::com_ptr<ID3D11PixelShader> psDetail_;
	wil::com_ptr<ID3D11PixelShader> psMemory_;
	wil::com_ptr<ID3D11PixelShader> psStill_;
	wil::com_ptr<ID3D11PixelShader> psMoving_;
	wil::com_ptr<ID3D11PixelShader> psMask_;
	wil::com_ptr<ID3D11PixelShader> psHoles_;
	wil::com_ptr<ID3D11PixelShader> psFill_;
	wil::com_ptr<ID3D11PixelShader> psCalm_;
	wil::com_ptr<ID3D11PixelShader> psShare_;
	wil::com_ptr<ID3D11PixelShader> psGuide_;
	wil::com_ptr<ID3D11PixelShader> psFinish_;
	wil::com_ptr<ID3D11SamplerState> samplerLinear_;
	wil::com_ptr<ID3D11SamplerState> samplerPoint_;
	wil::com_ptr<ID3D11RasterizerState> rasterizer_;
	wil::com_ptr<ID3D11Buffer> constants_;

	int width_ = 0;
	int height_ = 0;
	DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
	Surface detail_;
	Surface memory_[2]; // up to the previous picture, then with the current one, in turn
	int memoryNow_ = 0;
	bool known_ = false;
	Surface still_;
	Surface moving_; // how much of the picture moves (its last smaller copy: all of it)
	bool off_ = false; // something is taken off the pictures of this pair
	Surface mask_;
	Surface holes_[2];
	Surface without_[2];
	Surface calm_;
	Surface places_;
	Surface trust_;
	ID3D11ShaderResourceView *read_[19] = {};
	Constants now_{};
};

} // namespace psr
