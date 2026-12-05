#include "render/FrameGen.h"

#include "shaders/framegen.h"
#include "util/Log.h"

#include <cstdlib>
#include <cstring>
#include <span>
#include <string>

namespace psr {

namespace {

/// Everything that can be tuned, as numbers. The defaults are what the
/// application uses; a test run can replace any of them through the
/// DISTALINK_FG environment variable ("name=value;name=value").
struct Tuning
{
	/// How far around a pixel other motions are looked for, in texels of the field.
	float reach = 6.0f;
	/// Settle each vector among those chosen around it (0: off).
	float propagate = 1.0f;
	/// Weight, against the difference between the two pictures, of a motion that
	/// neither picture agrees with at the places read.
	float lonely = 0.05f;
	/// What "no motion" costs before it is preferred to a motion that explains
	/// the pictures equally well.
	float zeroCost = 0.004f;
	/// Colour difference between the two readings: below `agreeLow` they are
	/// mixed by the time alone, above `agreeHigh` only the believable one is kept.
	float agreeLow = 0.03f;
	float agreeHigh = 0.10f;
	/// Read the pictures with a cubic filter (sharper) rather than a bilinear one.
	float cubic = 1.0f;
	/// Difference between the four vectors around a pixel, in texels of the
	/// field, between which the smooth mean gives way to the best of the four.
	float edgeLow = 0.75f;
	float edgeHigh = 2.0f;
};

Tuning LoadTuning()
{
	Tuning tuning;
	char text[1024];
	size_t length = 0;
	if(getenv_s(&length, text, sizeof(text), "DISTALINK_FG") != 0 || length == 0)
		return tuning;
	struct Field
	{
		const char *name;
		float *value;
	};
	const Field fields[] = {
		{ "reach", &tuning.reach },         { "propagate", &tuning.propagate }, { "lonely", &tuning.lonely },
		{ "zeroCost", &tuning.zeroCost },   { "agreeLow", &tuning.agreeLow },   { "agreeHigh", &tuning.agreeHigh },
		{ "cubic", &tuning.cubic },         { "edgeLow", &tuning.edgeLow },     { "edgeHigh", &tuning.edgeHigh },
	};
	std::string rest = text;
	while(!rest.empty())
	{
		const size_t separator = rest.find(';');
		const std::string item = rest.substr(0, separator);
		rest = separator == std::string::npos ? std::string() : rest.substr(separator + 1);
		const size_t equals = item.find('=');
		if(equals == std::string::npos)
			continue;
		const std::string name = item.substr(0, equals);
		bool known = false;
		for(const Field &field : fields)
		{
			if(name == field.name)
			{
				*field.value = static_cast<float>(std::atof(item.c_str() + equals + 1));
				known = true;
			}
		}
		if(!known)
			LogWarn("framegen", "Unknown tuning name: {}", name);
		else
			LogInfo("framegen", "Tuning: {}", item);
	}
	return tuning;
}

const Tuning &GetTuning()
{
	static const Tuning tuning = LoadTuning();
	return tuning;
}


} // namespace

bool FrameGenerator::Init(ID3D11Device *device, ID3D11DeviceContext *context)
{
	if(ready_)
		return true;
	device_ = device;
	context_ = context;

	if(FAILED(device->CreateVertexShader(framegen::VSMain, sizeof(framegen::VSMain), nullptr, &vertexShader_)))
		return false;

	struct PixelShader
	{
		std::span<const BYTE> bytecode;
		wil::com_ptr<ID3D11PixelShader> *shader;
	};
	const PixelShader shaders[] = {
		{ framegen::PSVectors, std::addressof(psVectors_) },
		{ framegen::PSPropagate, std::addressof(psPropagate_) },
		{ framegen::PSCompose, std::addressof(psCompose_) },
	};
	for(const auto &entry : shaders)
	{
		if(FAILED(device->CreatePixelShader(entry.bytecode.data(), entry.bytecode.size(), nullptr, entry.shader->put())))
		{
			Release();
			return false;
		}
	}

	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	bool ok = SUCCEEDED(device->CreateSamplerState(&sampler, &samplerLinear_));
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

void FrameGenerator::Release()
{
	vertexShader_.reset();
	psVectors_.reset();
	psPropagate_.reset();
	psCompose_.reset();
	samplerLinear_.reset();
	samplerPoint_.reset();
	rasterizer_.reset();
	constants_.reset();
	vectors_[0] = {};
	vectors_[1] = {};
	flowPrevious_ = {};
	fieldWidth_ = fieldHeight_ = 0;
	havePrevious_ = false;
	open_ = false;
	field_ = {};
	previous_ = current_ = vectorsView_ = nullptr;
	ready_ = false;
}

void FrameGenerator::Reset()
{
	havePrevious_ = false;
	open_ = false;
	// (what Begin was given may be freed meanwhile, the estimator's surfaces included)
	field_ = {};
	previous_ = current_ = vectorsView_ = nullptr;
}

bool FrameGenerator::CreateSurface(Surface &surface, int width, int height, DXGI_FORMAT format)
{
	surface = {};
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	if(FAILED(device_->CreateTexture2D(&desc, nullptr, &surface.texture))
			|| FAILED(device_->CreateRenderTargetView(surface.texture.get(), nullptr, &surface.view))
			|| FAILED(device_->CreateShaderResourceView(surface.texture.get(), nullptr, &surface.resource)))
	{
		surface = {};
		return false;
	}
	surface.width = width;
	surface.height = height;
	return true;
}

bool FrameGenerator::EnsureSurfaces(int width, int height)
{
	if(width == fieldWidth_ && height == fieldHeight_ && vectors_[0].texture)
		return true;
	havePrevious_ = false;
	fieldWidth_ = fieldHeight_ = 0;
	if(!CreateSurface(vectors_[0], width, height, DXGI_FORMAT_R16G16B16A16_FLOAT)
			|| !CreateSurface(vectors_[1], width, height, DXGI_FORMAT_R16G16B16A16_FLOAT)
			|| !CreateSurface(flowPrevious_, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT))
	{
		LogError("framegen", "Cannot create the surfaces of the frame generator for a {}x{} field", width, height);
		vectors_[0] = {};
		vectors_[1] = {};
		flowPrevious_ = {};
		return false;
	}
	fieldWidth_ = width;
	fieldHeight_ = height;
	LogInfo("framegen", "Frame generator ready: motion field of {}x{}", width, height);
	return true;
}

void FrameGenerator::Pass(ID3D11PixelShader *shader, ID3D11RenderTargetView *target, int targetWidth, int targetHeight, float t)
{
	const Tuning &tuning = GetTuning();
	Constants constants{};
	constants.fieldSize[0] = static_cast<float>(fieldWidth_);
	constants.fieldSize[1] = static_cast<float>(fieldHeight_);
	constants.fieldSize[2] = 1.0f / static_cast<float>(fieldWidth_);
	constants.fieldSize[3] = 1.0f / static_cast<float>(fieldHeight_);
	constants.outSize[0] = static_cast<float>(outWidth_);
	constants.outSize[1] = static_cast<float>(outHeight_);
	constants.outSize[2] = 1.0f / static_cast<float>(outWidth_);
	constants.outSize[3] = 1.0f / static_cast<float>(outHeight_);
	constants.args[0] = t;
	constants.args[1] = 1.0f - t;
	constants.args[2] = tuning.reach;
	constants.args[3] = field_.sceneChange;
	constants.args2[0] = havePrevious_ ? 1.0f : 0.0f;
	constants.args2[1] = static_cast<float>(debugView_);
	constants.args2[2] = tuning.lonely;
	constants.args2[3] = tuning.zeroCost;
	constants.args3[0] = tuning.agreeLow;
	constants.args3[1] = tuning.agreeHigh;
	constants.args3[2] = tuning.cubic;
	constants.args3[3] = tuning.edgeLow;
	constants.args4[0] = tuning.edgeHigh;
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(context_->Map(constants_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		std::memcpy(mapped.pData, &constants, sizeof(constants));
		context_->Unmap(constants_.get(), 0);
	}

	// A surface is never read and written at the same time.
	ID3D11ShaderResourceView *none[8] = {};
	context_->PSSetShaderResources(0, 8, none);
	context_->OMSetRenderTargets(1, &target, nullptr);
	const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(targetWidth), static_cast<float>(targetHeight), 0.0f, 1.0f };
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
	ID3D11ShaderResourceView *resources[8] = { field_.flow, havePrevious_ ? flowPrevious_.resource.get() : field_.flow, field_.lumaCurrent,
		field_.lumaPrevious, previous_, current_, vectorsView_, field_.change };
	context_->PSSetShaderResources(0, 8, resources);
	context_->Draw(3, 0);
	context_->PSSetShaderResources(0, 8, none);
	ID3D11RenderTargetView *noTarget = nullptr;
	context_->OMSetRenderTargets(1, &noTarget, nullptr);
}

bool FrameGenerator::Begin(const MotionEstimator::Field &field, ID3D11ShaderResourceView *previous, ID3D11ShaderResourceView *current, int width,
		int height)
{
	open_ = false;
	if(!ready_ || !field.valid || !field.flow || !previous || !current || width <= 0 || height <= 0)
		return false;
	if(!EnsureSurfaces(field.width, field.height))
		return false;
	field_ = field;
	previous_ = previous;
	current_ = current;
	outWidth_ = width;
	outHeight_ = height;
	open_ = true;
	return true;
}

bool FrameGenerator::Generate(float t, ID3D11RenderTargetView *target)
{
	if(!open_ || !target || t <= 0.0f || t >= 1.0f)
		return false;
	// The motion of this in-between picture: first choice, then settled among
	// the neighbours' choices.
	vectorsView_ = nullptr;
	Pass(psVectors_.get(), vectors_[0].view.get(), fieldWidth_, fieldHeight_, t);
	const Surface *vectors = &vectors_[0];
	if(GetTuning().propagate > 0.5f)
	{
		vectorsView_ = vectors_[0].resource.get();
		Pass(psPropagate_.get(), vectors_[1].view.get(), fieldWidth_, fieldHeight_, t);
		vectors = &vectors_[1];
	}
	vectorsView_ = vectors->resource.get();
	Pass(psCompose_.get(), target, outWidth_, outHeight_, t);
	vectorsView_ = nullptr;
	return true;
}

void FrameGenerator::End(const MotionEstimator::Field &field)
{
	open_ = false;
	previous_ = current_ = nullptr;
	field_ = {};
	if(!ready_ || !field.valid || !field.flowTexture || !EnsureSurfaces(field.width, field.height))
	{
		havePrevious_ = false;
		return;
	}
	context_->CopyResource(flowPrevious_.texture.get(), field.flowTexture);
	havePrevious_ = true;
}

} // namespace psr
