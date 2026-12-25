#include "render/PictureGuide.h"

#include "render/PassTimer.h"

#include "shaders/guide.h"
#include "util/Log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <span>

namespace psr {

namespace {

/// The size of what says how much of the picture moves: powers of two, whose smaller copies are true
/// means whatever the graphics card.
constexpr int kMovingWidth = 64;
constexpr int kMovingHeight = 32;
constexpr int kMovingLevels = 7;

void Sizes(float (&to)[4], int width, int height)
{
	to[0] = static_cast<float>(width);
	to[1] = static_cast<float>(height);
	to[2] = 1.0f / to[0];
	to[3] = 1.0f / to[1];
}

} // namespace

bool PictureGuide::Init(ID3D11Device *device, ID3D11DeviceContext *context)
{
	if(ready_)
		return true;
	device_ = device;
	context_ = context;
	struct PixelShader
	{
		std::span<const BYTE> bytecode;
		wil::com_ptr<ID3D11PixelShader> *shader;
	};
	const PixelShader shaders[] = {
		{ guide::PSDetail, std::addressof(psDetail_) },
		{ guide::PSMemory, std::addressof(psMemory_) },
		{ guide::PSStill, std::addressof(psStill_) },
		{ guide::PSMoving, std::addressof(psMoving_) },
		{ guide::PSMask, std::addressof(psMask_) },
		{ guide::PSHoles, std::addressof(psHoles_) },
		{ guide::PSFill, std::addressof(psFill_) },
		{ guide::PSCalm, std::addressof(psCalm_) },
		{ guide::PSShare, std::addressof(psShare_) },
		{ guide::PSGuide, std::addressof(psGuide_) },
		{ guide::PSFinish, std::addressof(psFinish_) },
	};
	bool ok = SUCCEEDED(device->CreateVertexShader(guide::VSMain, sizeof(guide::VSMain), nullptr, &vertexShader_));
	for(const auto &entry : shaders)
		ok = ok && SUCCEEDED(device->CreatePixelShader(entry.bytecode.data(), entry.bytecode.size(), nullptr, entry.shader->put()));
	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	ok = ok && SUCCEEDED(device->CreateSamplerState(&sampler, &samplerLinear_));
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	ok = ok && SUCCEEDED(device->CreateSamplerState(&sampler, &samplerPoint_));
	D3D11_RASTERIZER_DESC rasterizer{};
	rasterizer.FillMode = D3D11_FILL_SOLID;
	rasterizer.CullMode = D3D11_CULL_NONE;
	rasterizer.DepthClipEnable = TRUE;
	ok = ok && SUCCEEDED(device->CreateRasterizerState(&rasterizer, &rasterizer_));
	D3D11_BUFFER_DESC buffer{};
	buffer.ByteWidth = sizeof(Constants);
	buffer.Usage = D3D11_USAGE_DYNAMIC;
	buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	ok = ok && SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &constants_));
	if(!ok)
	{
		Release();
		return false;
	}
	ready_ = true;
	return true;
}

void PictureGuide::Release()
{
	const Tuning kept = tuning_;
	*this = PictureGuide();
	tuning_ = kept;
}

bool PictureGuide::Create(Surface &surface, DXGI_FORMAT format, bool smaller)
{
	return Create(surface, width_, height_, format, smaller ? 7 : 1);
}

bool PictureGuide::Create(Surface &surface, int width, int height, DXGI_FORMAT format, int levels)
{
	surface = {};
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = static_cast<UINT>(levels);
	desc.ArraySize = 1;
	desc.MiscFlags = levels > 1 ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	const CD3D11_RENDER_TARGET_VIEW_DESC whole(D3D11_RTV_DIMENSION_TEXTURE2D, format, 0);
	return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &surface.texture)) && SUCCEEDED(device_->CreateRenderTargetView(surface.texture.get(), &whole, &surface.view))
			&& SUCCEEDED(device_->CreateShaderResourceView(surface.texture.get(), nullptr, &surface.resource));
}

bool PictureGuide::Ensure(int width, int height, DXGI_FORMAT format)
{
	if(width == width_ && height == height_ && format == format_ && trust_.texture)
		return true;
	width_ = width;
	height_ = height;
	format_ = format;
	known_ = false;
	constexpr DXGI_FORMAT kFour = DXGI_FORMAT_R16G16B16A16_FLOAT;
	const bool ok = Create(detail_, kFour) && Create(memory_[0], kFour) && Create(memory_[1], kFour) && Create(still_, DXGI_FORMAT_R8_UNORM) && Create(mask_, DXGI_FORMAT_R8_UNORM)
			&& Create(holes_[0], kFour, true) && Create(holes_[1], kFour, true) && Create(without_[0], format) && Create(without_[1], format) && Create(calm_, format)
			&& Create(places_, kFour) && Create(moving_, kMovingWidth, kMovingHeight, DXGI_FORMAT_R16G16_FLOAT, kMovingLevels) && Create(trust_, DXGI_FORMAT_R8G8_UNORM);
	if(!ok)
	{
		LogError("render", "Cannot create the surfaces the pictures in between are finished with, for {}x{}", width, height);
		trust_ = {};
		width_ = height_ = 0;
	}
	return ok;
}

void PictureGuide::Pass(ID3D11PixelShader *shader, ID3D11RenderTargetView *first, ID3D11RenderTargetView *second, int width, int height)
{
	if(PassTimer *timer = PassTimer::Get(device_, context_))
		timer->Mark(shader == psDetail_.get() ? "guide: detail" : shader == psStill_.get() || shader == psMoving_.get() ? "guide: still" : shader == psMemory_.get() ? "guide: memory"
				: shader == psMask_.get() ? "guide: mask" : shader == psFill_.get() || shader == psHoles_.get() ? "guide: fill"
				: shader == psCalm_.get() || shader == psShare_.get() ? "guide: calm" : shader == psGuide_.get() ? "guide: places" : "guide: finish");
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(context_->Map(constants_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		std::memcpy(mapped.pData, &now_, sizeof(now_));
		context_->Unmap(constants_.get(), 0);
	}
	ID3D11ShaderResourceView *none[std::size(read_)] = {};
	context_->PSSetShaderResources(0, static_cast<UINT>(std::size(none)), none);
	ID3D11RenderTargetView *targets[2] = { first, second };
	context_->OMSetRenderTargets(second ? 2 : 1, targets, nullptr);
	const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
	context_->RSSetViewports(1, &viewport);
	context_->RSSetState(rasterizer_.get());
	context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
	context_->OMSetDepthStencilState(nullptr, 0);
	context_->IASetInputLayout(nullptr);
	context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context_->VSSetShader(vertexShader_.get(), nullptr, 0);
	context_->PSSetShader(shader, nullptr, 0);
	ID3D11Buffer *buffers[1] = { constants_.get() };
	context_->PSSetConstantBuffers(0, 1, buffers);
	ID3D11SamplerState *samplers[2] = { samplerLinear_.get(), samplerPoint_.get() };
	context_->PSSetSamplers(0, 2, samplers);
	context_->PSSetShaderResources(0, static_cast<UINT>(std::size(read_)), read_);
	context_->Draw(3, 0);
	context_->PSSetShaderResources(0, static_cast<UINT>(std::size(none)), none);
	ID3D11RenderTargetView *noTargets[2] = {};
	context_->OMSetRenderTargets(2, noTargets, nullptr);
}

bool PictureGuide::Begin(const Pair &pair, const MotionEstimator::Field &field)
{
	const int width = pair.width, height = pair.height;
	off_ = false;
	if(!ready_ || !pair.before || !pair.current || !Ensure(width, height, pair.format))
		return false;
	// (Finish goes by these too, whether something is taken off or not)
	Sizes(now_.size, width, height);
	now_.coding[0] = pair.hdr ? 0.45f : 1.0f;
	if(tuning_.screen < 0.5f || !field.valid || !field.flow || !field.flowPrevious)
	{
		known_ = false;
		return false;
	}
	Sizes(now_.fieldSize, field.width, field.height);
	now_.fixing[0] = tuning_.alike;
	now_.fixing[1] = tuning_.alikeHigh;
	now_.fixing[2] = tuning_.least * now_.coding[0];
	now_.fixing[3] = 1.0f - std::exp(-static_cast<float>(pair.gapMs) / std::max(1.0f, tuning_.memoryMs));
	now_.fixing2[0] = tuning_.share;
	now_.fixing2[1] = tuning_.shareHigh;
	now_.fixing2[2] = tuning_.goes;
	now_.fixing2[3] = tuning_.goesHigh;
	now_.more[0] = tuning_.back * now_.coding[0];
	now_.more[1] = tuning_.backHigh * now_.coding[0];
	now_.more[2] = tuning_.spread;
	now_.more[3] = tuning_.behind;
	now_.coding[1] = static_cast<float>(pair.motionTimes);
	now_.moving[0] = tuning_.about;
	now_.moving[1] = tuning_.aboutHigh;
	now_.moving[2] = tuning_.moving;
	now_.moving[3] = tuning_.movingHigh;
	if(!known_)
	{
		const float nothing[4] = {};
		context_->ClearRenderTargetView(memory_[0].view.get(), nothing);
		context_->ClearRenderTargetView(memory_[1].view.get(), nothing);
		known_ = true;
	}
	std::memset(read_, 0, sizeof(read_));
	read_[0] = pair.before;
	read_[1] = pair.current;
	read_[12] = field.flow;
	read_[15] = field.flowPrevious;
	Pass(psDetail_.get(), detail_.view.get(), nullptr, width, height);
	read_[2] = detail_.resource.get();
	read_[3] = memory_[memoryNow_].resource.get();
	Pass(psStill_.get(), still_.view.get(), nullptr, width, height);
	read_[4] = still_.resource.get();
	Pass(psMoving_.get(), moving_.view.get(), nullptr, kMovingWidth, kMovingHeight);
	context_->GenerateMips(moving_.resource.get());
	read_[18] = moving_.resource.get();
	memoryNow_ ^= 1;
	Pass(psMemory_.get(), memory_[memoryNow_].view.get(), nullptr, width, height);
	read_[3] = memory_[memoryNow_].resource.get();
	Pass(psMask_.get(), mask_.view.get(), nullptr, width, height);
	read_[5] = mask_.resource.get();
	Pass(psHoles_.get(), holes_[0].view.get(), holes_[1].view.get(), width, height);
	context_->GenerateMips(holes_[0].resource.get());
	context_->GenerateMips(holes_[1].resource.get());
	read_[13] = holes_[0].resource.get();
	read_[14] = holes_[1].resource.get();
	Pass(psFill_.get(), without_[0].view.get(), without_[1].view.get(), width, height);
	std::memset(read_, 0, sizeof(read_));
	off_ = true;
	return true;
}

ID3D11ShaderResourceView *PictureGuide::Calm(ID3D11ShaderResourceView *made)
{
	if(!ready_ || !calm_.texture || !made)
		return nullptr;
	now_.sharing[2] = tuning_.calm1;
	now_.sharing[3] = tuning_.calm2;
	std::memset(read_, 0, sizeof(read_));
	read_[6] = made;
	Pass(psCalm_.get(), calm_.view.get(), nullptr, width_, height_);
	std::memset(read_, 0, sizeof(read_));
	return calm_.resource.get();
}

ID3D11ShaderResourceView *PictureGuide::Share(ID3D11ShaderResourceView *made, ID3D11ShaderResourceView *own)
{
	if(!ready_ || !calm_.texture || !made || !own)
		return made;
	now_.finish[0] = tuning_.margin * now_.coding[0];
	now_.finish[1] = tuning_.marginShare;
	now_.sharing[0] = tuning_.share1;
	now_.sharing[1] = tuning_.share2;
	std::memset(read_, 0, sizeof(read_));
	read_[6] = made;
	read_[16] = own;
	Pass(psShare_.get(), calm_.view.get(), nullptr, width_, height_);
	std::memset(read_, 0, sizeof(read_));
	return calm_.resource.get();
}

bool PictureGuide::Finish(const Making &making, ID3D11RenderTargetView *target)
{
	if(!ready_ || !trust_.texture || !making.made || !making.before || !making.current || !making.vectors || !making.beforeFull || !making.currentFull || !target)
		return false;
	Sizes(now_.outSize, making.outWidth, making.outHeight);
	Sizes(now_.fieldSize, making.fieldWidth, making.fieldHeight);
	now_.args[0] = making.t;
	now_.args[1] = 1.0f - making.t;
	now_.args[2] = std::clamp(making.t, 0.0f, 1.0f);
	now_.args[3] = 1.0f - now_.args[2];
	now_.trust[0] = tuning_.trust;
	now_.trust[1] = tuning_.trustHigh;
	now_.trust[2] = tuning_.noise * now_.coding[0];
	now_.trust[3] = tuning_.refine;
	now_.finish[0] = tuning_.margin * now_.coding[0];
	now_.finish[1] = tuning_.marginShare;
	now_.finish[2] = making.scene ? 1.0f : 0.0f;
	now_.finish[3] = !off_ ? 0.0f : 1.0f + tuning_.view;
	std::memset(read_, 0, sizeof(read_));
	read_[0] = off_ ? without_[0].resource.get() : making.before;
	read_[1] = off_ ? without_[1].resource.get() : making.current;
	read_[6] = making.made;
	read_[7] = making.vectors;
	Pass(psGuide_.get(), places_.view.get(), trust_.view.get(), width_, height_);
	read_[5] = off_ ? mask_.resource.get() : nullptr;
	read_[8] = places_.resource.get();
	read_[9] = trust_.resource.get();
	read_[17] = making.scene;
	read_[18] = off_ ? moving_.resource.get() : nullptr;
	read_[10] = making.beforeFull;
	read_[11] = making.currentFull;
	Pass(psFinish_.get(), target, nullptr, making.outWidth, making.outHeight);
	std::memset(read_, 0, sizeof(read_));
	return true;
}

} // namespace psr
