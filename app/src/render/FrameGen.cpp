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
	/// Half the side of the square a texel of a motion field is drawn as, in
	/// texels: a little over a half, so that texels whose motions pull apart (a
	/// ground that comes closer) leave no crack between them.
	float square = 0.7f;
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
	/// Where nothing tells which of the two readings to believe: 0 the middle one
	/// of the two and of the plain mix of the two pictures, 1 that plain mix.
	float plain = 0.0f;
	/// What is fixed on the screen (see PSFixed). 0 for `fixed` turns it off.
	/// The two pictures' details must show the same pattern around a pixel (from
	/// `fixedAlike` to `fixedAlikeHigh` of likeness, 1 being the same), the detail
	/// must be at least `fixedDetail` strong, and a pixel becomes fixed by
	/// `fixedRise` per interval.
	/// Of two things that land on the same pixel and that nothing tells apart: 1
	/// the one that moves most is in front (what is near goes by faster), 0 the
	/// one that moves least.
	float nearFirst = 1.0f;
	float fixed = 1.0f;
	float fixedAlike = 0.55f;
	float fixedAlikeHigh = 0.85f;
	float fixedDetail = 0.02f;
	float fixedRise = 0.25f;
	/// (test only) Each generated picture is drawn this many more times, to stand
	/// for a graphics card that many times slower at it.
	float again = 0.0f;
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
		{ "square", &tuning.square },     { "agreeLow", &tuning.agreeLow }, { "agreeHigh", &tuning.agreeHigh },
		{ "cubic", &tuning.cubic },       { "edgeLow", &tuning.edgeLow },   { "edgeHigh", &tuning.edgeHigh },
		{ "plain", &tuning.plain },       { "fixed", &tuning.fixed },       { "fixedAlike", &tuning.fixedAlike },
		{ "nearFirst", &tuning.nearFirst },
		{ "fixedAlikeHigh", &tuning.fixedAlikeHigh }, { "fixedDetail", &tuning.fixedDetail }, { "fixedRise", &tuning.fixedRise },
		{ "again", &tuning.again },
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

	if(FAILED(device->CreateVertexShader(framegen::VSMain, sizeof(framegen::VSMain), nullptr, &vertexShader_))
			|| FAILED(device->CreateVertexShader(framegen::VSSplat, sizeof(framegen::VSSplat), nullptr, &vsSplat_)))
	{
		Release();
		return false;
	}

	struct PixelShader
	{
		std::span<const BYTE> bytecode;
		wil::com_ptr<ID3D11PixelShader> *shader;
	};
	const PixelShader shaders[] = {
		{ framegen::PSSeen, std::addressof(psSeen_) },
		{ framegen::PSRank, std::addressof(psRank_) },
		{ framegen::PSDetail, std::addressof(psDetail_) },
		{ framegen::PSFixed, std::addressof(psFixed_) },
		{ framegen::PSSplat, std::addressof(psSplat_) },
		{ framegen::PSMerge, std::addressof(psMerge_) },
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

	D3D11_DEPTH_STENCIL_DESC ranked{};
	ranked.DepthEnable = TRUE;
	ranked.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	ranked.DepthFunc = D3D11_COMPARISON_LESS;
	ok = ok && SUCCEEDED(device->CreateDepthStencilState(&ranked, &ranked_));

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
	vsSplat_.reset();
	psSeen_.reset();
	psRank_.reset();
	psDetail_.reset();
	psFixed_.reset();
	psSplat_.reset();
	psMerge_.reset();
	psCompose_.reset();
	samplerLinear_.reset();
	samplerPoint_.reset();
	rasterizer_.reset();
	ranked_.reset();
	constants_.reset();
	for(int i = 0; i < 2; i++)
	{
		seen_[i] = {};
		hides_[i] = {};
		rank_[i] = {};
		land_[i] = {};
	}
	vectors_ = {};
	detail_ = {};
	fixed_[0] = {};
	fixed_[1] = {};
	fixedKnown_ = false;
	depth_.reset();
	depthView_.reset();
	fieldWidth_ = fieldHeight_ = 0;
	open_ = false;
	field_ = {};
	previous_ = current_ = nullptr;
	ready_ = false;
}

void FrameGenerator::Reset()
{
	open_ = false;
	// (what was fixed on the screen is not known across a pause or another kind of picture)
	fixedKnown_ = false;
	// (what Begin was given may be freed meanwhile, the estimator's surfaces included)
	field_ = {};
	previous_ = current_ = nullptr;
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
	if(width == fieldWidth_ && height == fieldHeight_ && vectors_.texture)
		return true;
	fieldWidth_ = fieldHeight_ = 0;
	fixedKnown_ = false;
	bool ok = CreateSurface(vectors_, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT)
			&& CreateSurface(detail_, width * 2, height * 2, DXGI_FORMAT_R16G16_FLOAT)
			&& CreateSurface(fixed_[0], width * 2, height * 2, DXGI_FORMAT_R8_UNORM)
			&& CreateSurface(fixed_[1], width * 2, height * 2, DXGI_FORMAT_R8_UNORM);
	for(int i = 0; i < 2 && ok; i++)
	{
		ok = CreateSurface(seen_[i], width, height, DXGI_FORMAT_R8G8B8A8_UNORM) && CreateSurface(hides_[i], width, height, DXGI_FORMAT_R8_UNORM)
				&& CreateSurface(rank_[i], width, height, DXGI_FORMAT_R16_FLOAT)
				&& CreateSurface(land_[i], width, height, DXGI_FORMAT_R16G16B16A16_FLOAT);
	}
	if(ok)
	{
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = static_cast<UINT>(width);
		desc.Height = static_cast<UINT>(height);
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_D32_FLOAT;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		depth_.reset();
		depthView_.reset();
		ok = SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &depth_)) && SUCCEEDED(device_->CreateDepthStencilView(depth_.get(), nullptr, &depthView_));
	}
	if(!ok)
	{
		LogError("framegen", "Cannot create the surfaces of the frame generator for a {}x{} field", width, height);
		for(int i = 0; i < 2; i++)
		{
			seen_[i] = {};
			hides_[i] = {};
			rank_[i] = {};
			land_[i] = {};
		}
		vectors_ = {};
		detail_ = {};
		fixed_[0] = {};
		fixed_[1] = {};
		depth_.reset();
		depthView_.reset();
		return false;
	}
	fieldWidth_ = width;
	fieldHeight_ = height;
	LogInfo("framegen", "Frame generator ready: motion field of {}x{}", width, height);
	return true;
}

void FrameGenerator::SetConstants(float t, bool current, float share, bool hiddenOnly)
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
	constants.args[2] = share;
	constants.args[3] = field_.sceneChange;
	constants.args2[0] = current ? 1.0f : 0.0f;
	constants.args2[1] = static_cast<float>(debugView_);
	constants.args2[2] = tuning.square;
	constants.args2[3] = hiddenOnly ? 1.0f : 0.0f;
	constants.args3[0] = tuning.agreeLow;
	constants.args3[1] = tuning.agreeHigh;
	constants.args3[2] = tuning.cubic;
	constants.args3[3] = tuning.edgeLow;
	if(fixedPass_)
	{
		// (PSFixed reads its own four figures there)
		constants.args3[0] = tuning.fixedAlike;
		constants.args3[1] = tuning.fixedAlikeHigh;
		constants.args3[2] = tuning.fixedDetail;
		constants.args3[3] = tuning.fixedRise;
	}
	constants.args4[0] = tuning.edgeHigh;
	constants.args4[1] = tuning.plain;
	constants.args4[2] = tuning.nearFirst;
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(context_->Map(constants_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		std::memcpy(mapped.pData, &constants, sizeof(constants));
		context_->Unmap(constants_.get(), 0);
	}
}

void FrameGenerator::BindResources(const Surface *writing, bool vertexStage)
{
	const auto readable = [writing](const Surface &surface) -> ID3D11ShaderResourceView * {
		return &surface == writing ? nullptr : surface.resource.get();
	};
	ID3D11ShaderResourceView *resources[19] = {
		field_.flow,
		field_.flowPrevious,
		field_.lumaCurrent,
		field_.lumaPrevious,
		previous_,
		current_,
		readable(vectors_),
		field_.change,
		readable(seen_[0]),
		readable(seen_[1]),
		readable(hides_[0]),
		readable(hides_[1]),
		readable(land_[0]),
		readable(land_[1]),
		readable(fixed_[fixedNow_]),
		readable(detail_),
		readable(fixed_[fixedNow_ ^ 1]),
		readable(rank_[0]),
		readable(rank_[1]),
	};
	if(vertexStage)
		context_->VSSetShaderResources(0, 19, resources);
	else
		context_->PSSetShaderResources(0, 19, resources);
}

void FrameGenerator::Pass(ID3D11PixelShader *shader, const Surface *writing, ID3D11RenderTargetView *target, int targetWidth, int targetHeight,
		float t, bool current)
{
	SetConstants(t, current, 0.0f, false);
	// A surface is never read and written at the same time.
	ID3D11ShaderResourceView *none[19] = {};
	context_->PSSetShaderResources(0, 19, none);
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
	BindResources(writing, false);
	context_->Draw(3, 0);
	context_->PSSetShaderResources(0, 19, none);
	ID3D11RenderTargetView *noTarget = nullptr;
	context_->OMSetRenderTargets(1, &noTarget, nullptr);
}

void FrameGenerator::Splat(bool current, float share, bool hiddenOnly, const Surface &target, bool ranked)
{
	SetConstants(0.0f, current, share, hiddenOnly);
	ID3D11ShaderResourceView *none[19] = {};
	context_->PSSetShaderResources(0, 19, none);
	context_->VSSetShaderResources(0, 19, none);
	const float nothing[4] = { 0, 0, 0, 0 };
	context_->ClearRenderTargetView(target.view.get(), nothing);
	if(ranked)
		context_->ClearDepthStencilView(depthView_.get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
	ID3D11RenderTargetView *view = target.view.get();
	context_->OMSetRenderTargets(1, &view, ranked ? depthView_.get() : nullptr);
	const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(fieldWidth_), static_cast<float>(fieldHeight_), 0.0f, 1.0f };
	context_->RSSetViewports(1, &viewport);
	context_->RSSetState(rasterizer_.get());
	context_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
	context_->OMSetDepthStencilState(ranked ? ranked_.get() : nullptr, 0);
	context_->IASetInputLayout(nullptr);
	// One square per texel of the field, its corners placed by the vertex shader.
	context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
	context_->VSSetShader(vsSplat_.get(), nullptr, 0);
	context_->PSSetShader(psSplat_.get(), nullptr, 0);
	ID3D11Buffer *buffers[1] = { constants_.get() };
	context_->VSSetConstantBuffers(0, 1, buffers);
	context_->PSSetConstantBuffers(0, 1, buffers);
	BindResources(&target, true);
	context_->DrawInstanced(4, static_cast<UINT>(fieldWidth_) * static_cast<UINT>(fieldHeight_), 0, 0);
	context_->VSSetShaderResources(0, 19, none);
	ID3D11RenderTargetView *noTarget = nullptr;
	context_->OMSetRenderTargets(1, &noTarget, nullptr);
	context_->OMSetDepthStencilState(nullptr, 0);
}

bool FrameGenerator::Begin(const MotionEstimator::Field &field, ID3D11ShaderResourceView *previous, ID3D11ShaderResourceView *current, int width,
		int height)
{
	open_ = false;
	if(!ready_ || !field.valid || !field.flow || !field.flowPrevious || !previous || !current || width <= 0 || height <= 0)
		return false;
	if(!EnsureSurfaces(field.width, field.height))
		return false;
	field_ = field;
	previous_ = previous;
	current_ = current;
	outWidth_ = width;
	outHeight_ = height;

	// What is fixed on the screen, from the two pictures themselves and from what
	// was fixed one interval earlier.
	{
		const float nothing[4] = { 0, 0, 0, 0 };
		if(!fixedKnown_)
		{
			context_->ClearRenderTargetView(fixed_[0].view.get(), nothing);
			context_->ClearRenderTargetView(fixed_[1].view.get(), nothing);
			fixedKnown_ = true;
		}
		Pass(psDetail_.get(), &detail_, detail_.view.get(), detail_.width, detail_.height, 0.0f);
		fixedNow_ ^= 1;
		fixedPass_ = true;
		Pass(psFixed_.get(), &fixed_[fixedNow_], fixed_[fixedNow_].view.get(), detail_.width, detail_.height, 0.0f);
		fixedPass_ = false;
		if(GetTuning().fixed < 0.5f)
			context_->ClearRenderTargetView(fixed_[fixedNow_].view.get(), nothing);
	}
	// What the two pictures tell about each other, once for the whole interval:
	// which points both show, and which ones cover something the other showed.
	Pass(psSeen_.get(), &seen_[0], seen_[0].view.get(), fieldWidth_, fieldHeight_, 0.0f, false);
	Pass(psSeen_.get(), &seen_[1], seen_[1].view.get(), fieldWidth_, fieldHeight_, 0.0f, true);
	// (a point of the previous picture is at p - f in the current one; one of the current picture was at p + f)
	Splat(false, -1.0f, true, hides_[1], false);
	Splat(true, 1.0f, true, hides_[0], false);
	Pass(psRank_.get(), &rank_[0], rank_[0].view.get(), fieldWidth_, fieldHeight_, 0.0f, false);
	Pass(psRank_.get(), &rank_[1], rank_[1].view.get(), fieldWidth_, fieldHeight_, 0.0f, true);
	open_ = true;
	return true;
}

bool FrameGenerator::Generate(float t, ID3D11RenderTargetView *target)
{
	if(!open_ || !target || t <= 0.0f || t >= 1.0f)
		return false;
	// Every point of both pictures where it is at this instant, then what each
	// texel of the in-between picture shows, then the picture.
	Splat(false, -t, false, land_[0], true);
	Splat(true, 1.0f - t, false, land_[1], true);
	Pass(psMerge_.get(), &vectors_, vectors_.view.get(), fieldWidth_, fieldHeight_, t);
	Pass(psCompose_.get(), nullptr, target, outWidth_, outHeight_, t);
	for(int again = static_cast<int>(GetTuning().again); again > 0; again--)
		Pass(psCompose_.get(), nullptr, target, outWidth_, outHeight_, t);
	return true;
}

void FrameGenerator::End()
{
	// (what Begin was given is only good until the next estimate)
	open_ = false;
	previous_ = current_ = nullptr;
	field_ = {};
}

} // namespace psr
