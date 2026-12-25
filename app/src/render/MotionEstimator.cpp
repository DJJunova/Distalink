#include "render/MotionEstimator.h"

#include "render/PassTimer.h"
#include "shaders/motion.h"
#include "util/Log.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <utility>

namespace psr {

namespace {

constexpr size_t kMaxLevels = 8;
/// The pyramid stops before a level gets narrower than this.
constexpr int kSmallestSide = 16;
/// Pictures at least this wide get the whole treatment (median, spreading,
/// smoothing) down to half size only; the full size is then just refined,
/// which costs a fraction of it.
constexpr int kHalfSizeFromWidth = 1280;
/// Everything that can be tuned, as numbers. The defaults are what the
/// application uses; a test run can replace any of them through the
/// DISTALINK_MOTION environment variable ("name=value;name=value").
struct Tuning
{
	float coarseIterations = 3; // on the three smallest levels
	float fineIterations = 2;
	/// Added to the diagonal of the 2x2 system: where the picture has little
	/// texture the correction vanishes and the motion known so far is kept.
	/// The better that motion is already known, the larger the value.
	float regularisationCoarse = 1.0e-5f; // three smallest levels: starting from nothing
	float regularisationFine = 1.0e-5f;
	float regularisationFinal = 1.0e-4f; // last iteration, after the spreading
	/// Largest correction of one iteration, in pixels of its level.
	float maxStep = 1.25f;
	/// Compare the pictures after a light blur. Sharp edges sampled at
	/// different sub-pixel positions do not match their interpolated
	/// counterpart exactly, which pulls the estimate by a few hundredths of a
	/// pixel; with edges two pixels wide that bias all but vanishes.
	float soften = 1;
	/// Luma differences beyond this are clipped: they come from areas that have
	/// no counterpart in the other picture and must not drag their neighbours.
	float residualClip = 0.12f;
	float median = 1;
	/// Smaller eigenvalue of the structure tensor at which a pixel's motion counts
	/// as half sure (below, one direction at least cannot be seen).
	float sureTensor = 5.0e-5f;
	/// Luma difference left after compensation that halves that confidence.
	float sureResidual = 0.03f;
	/// Weight of a pixel's own motion when nothing is sure, however far one looks.
	float fallbackWeight = 0.002f;
	/// How much less each doubling of the distance counts when a pixel takes
	/// its motion from sure ones (1: only how sure they are matters).
	float spreadDecay = 1.0f;
	float finalIteration = 1;
	/// Passes of the final smoothing (0 to 2) and the luma difference at which a
	/// neighbour counts half: motion is averaged inside an object, not across its border.
	float smoothPasses = 2;
	float smoothLuma = 0.04f;
	/// The last word goes to the picture itself: around each pixel, does the
	/// motion found explain it better than "nothing moved"?
	///  - clearly better (by a mean luma difference of settleLow..settleHigh): kept;
	///  - clearly worse (dropLow..dropHigh): zero. This is what keeps a HUD, fixed
	///    over a moving scene, from being dragged along with it;
	///  - no telling (flat area): kept if longer than stillLow..stillHigh pixels of
	///    the finest level, it then moves with its surroundings; zero otherwise.
	float settle = 1;
	float settleLow = 0.0008f;
	float settleHigh = 0.0025f;
	float dropLow = 0.002f;
	float dropHigh = 0.006f;
	float stillLow = 0.15f;
	float stillHigh = 0.35f;
	/// Mean luma difference left on a small level, once the motion is compensated,
	/// above which the two pictures are considered unrelated.
	float sceneChange = 0.10f;
	/// Trust in the accumulated picture: it fades between these two leftover
	/// differences, and moves by at most this much per frame, up and down.
	float trustResidualLow = 0.010f;
	float trustResidualHigh = 0.030f;
	float trustRise = 0.34f;
	float trustFall = 0.125f;
	/// Level the motion is refined down to and finest level with the whole
	/// treatment: -1 chooses from the picture's size.
	float finest = -1;
	float full = -1;
	/// Iterations of the full-size refinement, and whether it reads the previous
	/// picture with a cubic filter (bilinear reading shifts sharp detail a little
	/// less than asked, which biases the estimate by a few hundredths of a pixel).
	float refineIterations = 1;
	float cubic = 1;
	/// The cubic filter on every level, not only for the full-size refinement.
	float cubicAll = 1;
	/// Motions are proposed and the one that brings the two pictures together is
	/// kept (see PSSearch), on every level, before the slope is followed: 0 turns
	/// it off, otherwise the number of rounds per level.
	float search = 2;
	/// How far the neighbours' motions are taken from, in texels of the level (and
	/// three times that), and how far the tries go.
	float searchNear = 1.5f;
	float searchFar = 6.0f;
	/// Mean luma difference a motion must gain, per texel it differs from the
	/// motion so far, to replace it: without it a plain area follows the noise.
	float searchStay = 0.0015f;
	/// A step along the slope is kept only where the pictures agree better with it
	/// (measured: it changes nothing once the fields are set against each other, see `agree`).
	float verify = 0;
	/// How sure a motion is: 1 counts any slope (an edge too), 0 only what can be
	/// seen in every direction.
	float sureAny = 1;
	/// On the levels from this one up (0 the full size), every motion within
	/// `searchWide` texels of the best so far is tried, rather than a few.
	float searchWideLevel = 2;
	float searchWide = 2;
	/// ... `searchWideStep` texels apart.
	float searchWideStep = 1;
	/// For the current picture's points: how far around the place a texel's motion
	/// points to the previous picture's field is looked at for points that land on
	/// the texel (0 to 3, in steps of three texels of the level; 0: not at all).
	float searchLanding = 3;
	/// Rounds of the last pass, where each texel takes among the motions around it
	/// the one both pictures and the other field agree on (see PSAgree); 0: none.
	float agree = 3;
	/// What the other field's disagreement weighs against the difference between
	/// the pictures, what looking different from the texel a motion is taken from
	/// weighs, and how far around motions are taken from (texels).
	float agreeOther = 0.06f;
	float agreeAlike = 0.15f;
	float agreeReach = 16.0f;
	/// What a difference of colour weighs against one of brightness, in the search and between the
	/// two fields.
	float tint = 1.5f;
	/// What leaves the picture, or enters it, goes with what is further inside (see PSBorder): how
	/// far inside is looked, in texels; 0: not at all.
	float border = 64.0f;
	/// The coarser field from the first picture (see SetLight), for a test run.
	float light = 0;
	/// Test clips with one known motion: Summarize measures the distance to it.
	float expect = 0;
	float expectX = 0;
	float expectY = 0;
};

Tuning LoadTuning()
{
	Tuning tuning;
	char text[2048];
	size_t length = 0;
	if(getenv_s(&length, text, sizeof(text), "DISTALINK_MOTION") != 0 || length == 0)
		return tuning;
	struct Field
	{
		const char *name;
		float *value;
	};
	const Field fields[] = {
		{ "coarseIterations", &tuning.coarseIterations },
		{ "fineIterations", &tuning.fineIterations },
		{ "regularisationCoarse", &tuning.regularisationCoarse },
		{ "regularisationFine", &tuning.regularisationFine },
		{ "regularisationFinal", &tuning.regularisationFinal },
		{ "maxStep", &tuning.maxStep },
		{ "soften", &tuning.soften },
		{ "residualClip", &tuning.residualClip },
		{ "median", &tuning.median },
		{ "sureTensor", &tuning.sureTensor },
		{ "sureResidual", &tuning.sureResidual },
		{ "fallbackWeight", &tuning.fallbackWeight },
		{ "spreadDecay", &tuning.spreadDecay },
		{ "dropLow", &tuning.dropLow },
		{ "dropHigh", &tuning.dropHigh },
		{ "finalIteration", &tuning.finalIteration },
		{ "smoothPasses", &tuning.smoothPasses },
		{ "smoothLuma", &tuning.smoothLuma },
		{ "settle", &tuning.settle },
		{ "settleLow", &tuning.settleLow },
		{ "settleHigh", &tuning.settleHigh },
		{ "stillLow", &tuning.stillLow },
		{ "stillHigh", &tuning.stillHigh },
		{ "sceneChange", &tuning.sceneChange },
		{ "trustResidualLow", &tuning.trustResidualLow },
		{ "trustResidualHigh", &tuning.trustResidualHigh },
		{ "trustRise", &tuning.trustRise },
		{ "trustFall", &tuning.trustFall },
		{ "finest", &tuning.finest },
		{ "full", &tuning.full },
		{ "refineIterations", &tuning.refineIterations },
		{ "cubic", &tuning.cubic },
		{ "cubicAll", &tuning.cubicAll },
		{ "search", &tuning.search },
		{ "searchNear", &tuning.searchNear },
		{ "searchFar", &tuning.searchFar },
		{ "searchStay", &tuning.searchStay },
		{ "verify", &tuning.verify },
		{ "sureAny", &tuning.sureAny },
		{ "searchWideLevel", &tuning.searchWideLevel },
		{ "searchWide", &tuning.searchWide },
		{ "searchWideStep", &tuning.searchWideStep },
		{ "searchLanding", &tuning.searchLanding },
		{ "agree", &tuning.agree },
		{ "agreeOther", &tuning.agreeOther },
		{ "agreeAlike", &tuning.agreeAlike },
		{ "agreeReach", &tuning.agreeReach },
		{ "border", &tuning.border },
		{ "tint", &tuning.tint },
		{ "light", &tuning.light },
		{ "expect", &tuning.expect },
		{ "expectX", &tuning.expectX },
		{ "expectY", &tuning.expectY },
	};
	std::string rest(text);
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
			LogWarn("motion", "Unknown tuning name: {}", name);
		else
			LogInfo("motion", "Tuning: {}", item);
	}
	return tuning;
}

const Tuning &GetTuning()
{
	static const Tuning tuning = LoadTuning();
	return tuning;
}


float HalfToFloat(uint16_t half)
{
	const uint32_t sign = static_cast<uint32_t>(half & 0x8000u) << 16;
	const uint32_t exponent = (half >> 10) & 0x1Fu;
	uint32_t mantissa = half & 0x3FFu;
	uint32_t bits;
	if(exponent == 0)
	{
		if(mantissa == 0)
			bits = sign;
		else
		{
			int shift = -1;
			do
			{
				shift++;
				mantissa <<= 1;
			} while(!(mantissa & 0x400u));
			mantissa &= 0x3FFu;
			bits = sign | (static_cast<uint32_t>(127 - 15 - shift) << 23) | (mantissa << 13);
		}
	}
	else if(exponent == 31)
		bits = sign | 0x7F800000u | (mantissa << 13);
	else
		bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
	float value;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

/// (values of a motion field: a few hundred at most, nothing denormal worth keeping)
uint16_t FloatToHalf(float value)
{
	uint32_t bits;
	std::memcpy(&bits, &value, sizeof(bits));
	const uint32_t sign = (bits >> 16) & 0x8000u;
	const int exponent = static_cast<int>((bits >> 23) & 0xFFu) - 127 + 15;
	const uint32_t mantissa = bits & 0x7FFFFFu;
	if(exponent <= 0)
		return static_cast<uint16_t>(sign);
	if(exponent >= 31)
		return static_cast<uint16_t>(sign | 0x7BFFu);
	return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exponent) << 10) | (mantissa >> 13));
}

} // namespace

bool MotionEstimator::Init(ID3D11Device *device, ID3D11DeviceContext *context)
{
	if(ready_)
		return true;
	device_ = device;
	context_ = context;

	if(FAILED(device->CreateVertexShader(motion::VSMain, sizeof(motion::VSMain), nullptr, &vertexShader_)))
		return false;

	struct PixelShader
	{
		const char *name;
		std::span<const BYTE> bytecode;
		wil::com_ptr<ID3D11PixelShader> *shader;
	};
	const PixelShader shaders[] = {
		{ "PSTint", motion::PSTint, std::addressof(psTint_) },
		{ "PSLuma", motion::PSLuma, std::addressof(psLuma_) },         { "PSDown", motion::PSDown, std::addressof(psDown_) },
		{ "PSSoften", motion::PSSoften, std::addressof(psSoften_) },
		{ "PSGradient", motion::PSGradient, std::addressof(psGradient_) }, { "PSTensor", motion::PSTensor, std::addressof(psTensor_) },
		{ "PSBlurH", motion::PSBlurH, std::addressof(psBlurH_) },       { "PSBlurV", motion::PSBlurV, std::addressof(psBlurV_) },
		{ "PSProducts", motion::PSProducts, std::addressof(psProducts_) }, { "PSSolve", motion::PSSolve, std::addressof(psSolve_) },
		{ "PSProductsCubic", motion::PSProductsCubic, std::addressof(psProductsCubic_) },
		{ "PSSearch", motion::PSSearch, std::addressof(psSearch_) },     { "PSChoose", motion::PSChoose, std::addressof(psChoose_) },
		{ "PSMark", motion::PSMark, std::addressof(psMark_) },         { "PSAgree", motion::PSAgree, std::addressof(psAgree_) },
		{ "PSBorder", motion::PSBorder, std::addressof(psBorder_) },
		{ "PSMedian", motion::PSMedian, std::addressof(psMedian_) },     { "PSResidual", motion::PSResidual, std::addressof(psResidual_) },
		{ "PSConfidence", motion::PSConfidence, std::addressof(psConfidence_) }, { "PSSpread", motion::PSSpread, std::addressof(psSpread_) },
		{ "PSSmooth", motion::PSSmooth, std::addressof(psSmooth_) },
		{ "PSSettle", motion::PSSettle, std::addressof(psSettle_) },     { "PSMotion", motion::PSMotion, std::addressof(psMotion_) },
		{ "PSTrustRaw", motion::PSTrustRaw, std::addressof(psTrustRaw_) }, { "PSTrust", motion::PSTrust, std::addressof(psTrust_) },
		{ "PSGrey", motion::PSGrey, std::addressof(psGrey_) },
		{ "PSVisualize", motion::PSVisualize, std::addressof(psVisualize_) },
	};
	for(const auto &entry : shaders)
	{
		if(FAILED(device->CreatePixelShader(entry.bytecode.data(), entry.bytecode.size(), nullptr, entry.shader->put())))
		{
			Release();
			return false;
		}
		names_[entry.shader->get()] = entry.name;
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

void MotionEstimator::Release()
{
	ReleaseSurfaces();
	vertexShader_.reset();
	psLuma_.reset();
	psTint_.reset();
	psDown_.reset();
	psSoften_.reset();
	psGradient_.reset();
	psTensor_.reset();
	psBlurH_.reset();
	psBlurV_.reset();
	psProducts_.reset();
	psProductsCubic_.reset();
	psSolve_.reset();
	psSearch_.reset();
	psChoose_.reset();
	psMark_.reset();
	psAgree_.reset();
	psBorder_.reset();
	psMedian_.reset();
	psConfidence_.reset();
	psSpread_.reset();
	psSmooth_.reset();
	psResidual_.reset();
	psSettle_.reset();
	psTrustRaw_.reset();
	psTrust_.reset();
	psGrey_.reset();
	psMotion_.reset();
	psVisualize_.reset();
	samplerLinear_.reset();
	samplerPoint_.reset();
	rasterizer_.reset();
	constants_.reset();
	ready_ = false;
}

void MotionEstimator::Reset()
{
	field_ = {};
	havePrevious_ = false;
	haveHistory_ = false;
	// Results still on their way belong to pictures that no longer matter.
	for(auto &readback : readbacks_)
		readback.pending = false;
}

void MotionEstimator::SetLight(bool light)
{
	if(light == light_)
		return;
	light_ = light;
	// (the levels change: every surface is made again at the next estimate)
	ReleaseSurfaces();
}

void MotionEstimator::ReleaseSurfaces()
{
	levels_.clear();
	zero_ = {};
	motion_ = {};
	trust_[0] = {};
	trust_[1] = {};
	change_ = {};
	fields_[0] = {};
	fields_[1] = {};
	history_ = {};
	haveHistory_ = false;
	for(auto &readback : readbacks_)
		readback = {};
	summaryStaging_.reset();
	settled_ = nullptr;
	// (the last field points into the surfaces just freed: it must never be handed out again)
	field_ = {};
	width_ = height_ = 0;
	havePrevious_ = false;
	tintKnown_[0] = tintKnown_[1] = false;
}

bool MotionEstimator::CreateSurface(Surface &surface, int width, int height, DXGI_FORMAT format, bool mipChain)
{
	surface = {};
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = mipChain ? 0 : 1;
	desc.ArraySize = 1;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	desc.MiscFlags = mipChain ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
	if(FAILED(device_->CreateTexture2D(&desc, nullptr, &surface.texture)))
		return false;
	D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
	viewDesc.Format = format;
	viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
	if(FAILED(device_->CreateRenderTargetView(surface.texture.get(), &viewDesc, &surface.view))
			|| FAILED(device_->CreateShaderResourceView(surface.texture.get(), nullptr, &surface.resource)))
	{
		surface = {};
		return false;
	}
	surface.width = width;
	surface.height = height;
	return true;
}

bool MotionEstimator::EnsureSurfaces(int width, int height)
{
	if(width == width_ && height == height_ && !levels_.empty())
		return true;
	ReleaseSurfaces();

	std::vector<std::pair<int, int>> sizes;
	sizes.emplace_back(width, height);
	while(sizes.size() < kMaxLevels)
	{
		const int nextWidth = (sizes.back().first + 1) / 2;
		const int nextHeight = (sizes.back().second + 1) / 2;
		if(std::min(nextWidth, nextHeight) < kSmallestSide)
			break;
		sizes.emplace_back(nextWidth, nextHeight);
	}
	const int count = static_cast<int>(sizes.size());
	// (refining below the level that gets the whole treatment was measured: it
	// costs as much again and changes the result by a few hundredths of a
	// pixel, so it stays off unless a test asks for it)
	full_ = (width >= kHalfSizeFromWidth && count >= 3) ? 1 : 0;
	if((light_ || GetTuning().light > 0.5f) && count >= full_ + 4)
		full_++;
	finest_ = full_;
	if(GetTuning().finest >= 0)
		finest_ = std::clamp(static_cast<int>(GetTuning().finest), 0, count - 1);
	if(GetTuning().full >= 0)
		full_ = static_cast<int>(GetTuning().full);
	full_ = std::clamp(full_, finest_, count - 1);
	changeLevel_ = std::clamp(count - 3, full_, count - 1);

	bool ok = true;
	levels_.resize(sizes.size());
	for(int l = 0; l < count && ok; l++)
	{
		Level &level = levels_[static_cast<size_t>(l)];
		level.width = sizes[static_cast<size_t>(l)].first;
		level.height = sizes[static_cast<size_t>(l)].second;
		ok = CreateSurface(level.luma[0], level.width, level.height, DXGI_FORMAT_R16_UNORM)
				&& CreateSurface(level.luma[1], level.width, level.height, DXGI_FORMAT_R16_UNORM);
		if(ok && l >= finest_)
		{
			ok = CreateSurface(level.tint[0], level.width, level.height, DXGI_FORMAT_R16G16_UNORM)
					&& CreateSurface(level.tint[1], level.width, level.height, DXGI_FORMAT_R16G16_UNORM)
					&& CreateSurface(level.match[0], level.width, level.height, DXGI_FORMAT_R16_UNORM)
					&& CreateSurface(level.match[1], level.width, level.height, DXGI_FORMAT_R16_UNORM)
					&& CreateSurface(level.gradient, level.width, level.height, DXGI_FORMAT_R16G16_FLOAT)
					&& CreateSurface(level.tensor, level.width, level.height, DXGI_FORMAT_R16G16B16A16_FLOAT)
					&& CreateSurface(level.scratch, level.width, level.height, DXGI_FORMAT_R16G16B16A16_FLOAT)
					&& CreateSurface(level.products, level.width, level.height, DXGI_FORMAT_R16G16B16A16_FLOAT)
					&& CreateSurface(level.flow[0], level.width, level.height, DXGI_FORMAT_R16G16B16A16_FLOAT)
					&& CreateSurface(level.flow[1], level.width, level.height, DXGI_FORMAT_R16G16B16A16_FLOAT)
					&& CreateSurface(level.flow[2], level.width, level.height, DXGI_FORMAT_R16G16B16A16_FLOAT);
			if(ok && l >= full_)
				ok = CreateSurface(level.confidence, level.width, level.height, DXGI_FORMAT_R16G16B16A16_FLOAT, true);
		}
	}
	const Level &changeLevel = levels_[static_cast<size_t>(changeLevel_)];
	const Level &finestLevel = levels_[static_cast<size_t>(finest_)];
	ok = ok && CreateSurface(trust_[0], finestLevel.width, finestLevel.height, DXGI_FORMAT_R8_UNORM)
			&& CreateSurface(trust_[1], finestLevel.width, finestLevel.height, DXGI_FORMAT_R8_UNORM);
	ok = ok && CreateSurface(zero_, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT) && CreateSurface(motion_, width, height, DXGI_FORMAT_R16G16_FLOAT)
			&& CreateSurface(change_, changeLevel.width, changeLevel.height, DXGI_FORMAT_R16_FLOAT, true)
			&& CreateSurface(fields_[0], finestLevel.width, finestLevel.height, DXGI_FORMAT_R16G16B16A16_FLOAT)
			&& CreateSurface(fields_[1], finestLevel.width, finestLevel.height, DXGI_FORMAT_R16G16B16A16_FLOAT)
			&& CreateSurface(history_, finestLevel.width, finestLevel.height, DXGI_FORMAT_R16G16B16A16_FLOAT);
	if(ok)
	{
		D3D11_TEXTURE2D_DESC desc{};
		change_.texture->GetDesc(&desc);
		changeLastMip_ = desc.MipLevels - 1;

		D3D11_TEXTURE2D_DESC staging{};
		staging.Width = staging.Height = 1;
		staging.MipLevels = staging.ArraySize = 1;
		staging.Format = DXGI_FORMAT_R16_FLOAT;
		staging.SampleDesc.Count = 1;
		staging.Usage = D3D11_USAGE_STAGING;
		staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		for(auto &readback : readbacks_)
			ok = ok && SUCCEEDED(device_->CreateTexture2D(&staging, nullptr, &readback.staging));
	}
	if(!ok)
	{
		LogError("motion", "Cannot create the surfaces of the motion estimator for {}x{}", width, height);
		ReleaseSurfaces();
		return false;
	}

	const float nothing[4] = { 0, 0, 0, 0 };
	context_->ClearRenderTargetView(zero_.view.get(), nothing);
	context_->ClearRenderTargetView(motion_.view.get(), nothing);
	width_ = width;
	height_ = height;
	current_ = 0;
	havePrevious_ = false;
	readbackIndex_ = 0;
	LogInfo("motion", "Motion estimator ready: {}x{}, {} levels, whole treatment down to {}x{}, refined down to {}x{}", width, height, count,
			levels_[static_cast<size_t>(full_)].width, levels_[static_cast<size_t>(full_)].height,
			levels_[static_cast<size_t>(finest_)].width, levels_[static_cast<size_t>(finest_)].height);
	return true;
}

void MotionEstimator::Pass(ID3D11PixelShader *shader, ID3D11RenderTargetView *target, int targetWidth, int targetHeight, int sourceWidth,
		int sourceHeight, ID3D11ShaderResourceView *t0, ID3D11ShaderResourceView *t1, ID3D11ShaderResourceView *t2,
		ID3D11ShaderResourceView *t3, float a0, float a1, float a2, float a3)
{
	Constants constants{};
	constants.size0[0] = static_cast<float>(sourceWidth);
	constants.size0[1] = static_cast<float>(sourceHeight);
	constants.size0[2] = 1.0f / static_cast<float>(sourceWidth);
	constants.size0[3] = 1.0f / static_cast<float>(sourceHeight);
	constants.size1[0] = static_cast<float>(targetWidth);
	constants.size1[1] = static_cast<float>(targetHeight);
	constants.size1[2] = 1.0f / static_cast<float>(targetWidth);
	constants.size1[3] = 1.0f / static_cast<float>(targetHeight);
	constants.args[0] = a0;
	constants.args[1] = a1;
	constants.args[2] = a2;
	constants.args[3] = a3;
	std::memcpy(constants.args2, extra_, sizeof(constants.args2));
	constants.args3[0] = wide_;
	constants.args3[1] = span_;
	constants.args3[2] = wideStep_;
	// (the colours of the other picture may not be known: it was one estimated without them)
	constants.args3[3] = tintKnown_[0] && tintKnown_[1] ? GetTuning().tint : 0.0f;
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(SUCCEEDED(context_->Map(constants_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		std::memcpy(mapped.pData, &constants, sizeof(constants));
		context_->Unmap(constants_.get(), 0);
	}

	if(PassTimer *timer = PassTimer::Get(device_, context_))
		timer->Mark(std::string(names_[shader]) + " " + std::to_string(targetWidth));

	// A surface is never read and written at the same time.
	ID3D11ShaderResourceView *none[6] = {};
	context_->PSSetShaderResources(0, 6, none);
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
	ID3D11ShaderResourceView *resources[6] = { t0, t1, t2, t3, tint_ ? tint_->resource.get() : nullptr, tintOther_ ? tintOther_->resource.get() : nullptr };
	context_->PSSetShaderResources(0, 6, resources);
	context_->Draw(3, 0);
	context_->PSSetShaderResources(0, 6, none);
	ID3D11RenderTargetView *noTarget = nullptr;
	context_->OMSetRenderTargets(1, &noTarget, nullptr);
}

void MotionEstimator::Pass(ID3D11PixelShader *shader, const Surface &target, int sourceWidth, int sourceHeight, ID3D11ShaderResourceView *t0,
		ID3D11ShaderResourceView *t1, ID3D11ShaderResourceView *t2, ID3D11ShaderResourceView *t3, float a0, float a1, float a2, float a3)
{
	Pass(shader, target.view.get(), target.width, target.height, sourceWidth, sourceHeight, t0, t1, t2, t3, a0, a1, a2, a3);
}

bool MotionEstimator::PollSceneChange()
{
	bool changed = false;
	for(auto &readback : readbacks_)
	{
		if(!readback.pending)
			continue;
		D3D11_MAPPED_SUBRESOURCE mapped{};
		// Never wait for the GPU: a result that is not ready is read on a later frame.
		const HRESULT hr = context_->Map(readback.staging.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
		if(hr == DXGI_ERROR_WAS_STILL_DRAWING)
			continue;
		readback.pending = false;
		if(FAILED(hr))
			continue;
		uint16_t half;
		std::memcpy(&half, mapped.pData, sizeof(half));
		context_->Unmap(readback.staging.get(), 0);
		if(HalfToFloat(half) > GetTuning().sceneChange)
			changed = true;
	}
	return changed;
}

bool MotionEstimator::Estimate(ID3D11ShaderResourceView *color, int width, int height, Result &result, bool bothSides)
{
	result = {};
	field_ = {};
	if(!ready_ || !color || !EnsureSurfaces(width, height))
		return false;

	const Tuning &tuning = GetTuning();
	const bool sceneChanged = PollSceneChange();
	const int count = static_cast<int>(levels_.size());

	// ---- luma pyramid of this picture
	current_ ^= 1;
	Pass(psLuma_.get(), levels_[0].luma[current_], width, height, color);
	for(int l = 1; l < count; l++)
	{
		const Level &above = levels_[static_cast<size_t>(l) - 1];
		Pass(psDown_.get(), levels_[static_cast<size_t>(l)].luma[current_], above.width, above.height, above.luma[current_].resource.get());
	}
	tintKnown_[current_] = bothSides;
	if(bothSides)
	{
		for(int l = finest_; l < count; l++)
		{
			Level &level = levels_[static_cast<size_t>(l)];
			const Surface *above = l > finest_ ? &levels_[static_cast<size_t>(l) - 1].tint[current_] : nullptr;
			Pass(psTint_.get(), level.tint[current_], above ? above->width : width, above ? above->height : height, above ? above->resource.get() : color, nullptr, nullptr, nullptr, above ? 1.0f : 0.0f);
		}
	}
	const bool soften = tuning.soften > 0.5f;
	if(soften)
	{
		for(int l = finest_; l < count; l++)
		{
			Level &level = levels_[static_cast<size_t>(l)];
			Pass(psSoften_.get(), level.match[current_], level.width, level.height, level.luma[current_].resource.get());
		}
	}

	result.texture = motion_.texture.get();
	result.view = motion_.resource.get();
	result.trust = trust_[current_].resource.get();
	if(!havePrevious_)
	{
		// Nothing to compare with yet, and nothing accumulated worth showing.
		const float nothing[4] = { 0, 0, 0, 0 };
		context_->ClearRenderTargetView(motion_.view.get(), nothing);
		context_->ClearRenderTargetView(trust_[0].view.get(), nothing);
		context_->ClearRenderTargetView(trust_[1].view.get(), nothing);
		havePrevious_ = true;
		settled_ = nullptr;
		result.reset = true;
		return true;
	}

	// ---- the motion, twice: for the points of the previous picture, then for
	// those of the current one. Each side is found on its own (what one picture
	// covers, the other does not show), and each helps the other: the previous
	// picture's points start from where they were going one picture earlier, the
	// current picture's from what the previous picture's points just said.
	Level &fine = levels_[static_cast<size_t>(finest_)];
	if(bothSides)
		Solve(current_ ^ 1, haveHistory_ ? &history_ : nullptr, -1.0f, false, fields_[0], -1.0f, true);
	Solve(current_, bothSides ? &fields_[0] : nullptr, 2.0f, true, fields_[1], 1.0f, bothSides);
	settled_ = &fields_[1];
	// The two fields against each other: each texel takes, among the motions
	// around it, the one both pictures and the other field agree on (see PSAgree).
	for(int round = 0; bothSides && round < static_cast<int>(tuning.agree); round++)
	{
		ID3D11ShaderResourceView *lumaPrevious = fine.luma[current_ ^ 1].resource.get();
		ID3D11ShaderResourceView *lumaCurrent = fine.luma[current_].resource.get();
		const int w = fine.width, h = fine.height;
		const auto sides = [&](bool previous) {
			tint_ = &fine.tint[previous ? current_ ^ 1 : current_];
			tintOther_ = &fine.tint[previous ? current_ : current_ ^ 1];
		};
		// (this field in tex3, the other one in tex1; -1: the previous picture's points)
		sides(true);
		Pass(psMark_.get(), fine.flow[0], w, h, lumaPrevious, fields_[1].resource.get(), lumaCurrent, fields_[0].resource.get(), -1.0f);
		sides(false);
		Pass(psMark_.get(), fine.flow[1], w, h, lumaCurrent, fields_[0].resource.get(), lumaPrevious, fields_[1].resource.get(), 1.0f);
		sides(true);
		Pass(psAgree_.get(), fine.flow[2], w, h, lumaPrevious, fields_[1].resource.get(), lumaCurrent, fine.flow[0].resource.get(), -1.0f,
				tuning.agreeOther, tuning.agreeAlike, tuning.agreeReach);
		sides(false);
		Pass(psAgree_.get(), fine.scratch, w, h, lumaCurrent, fields_[0].resource.get(), lumaPrevious, fine.flow[1].resource.get(), 1.0f,
				tuning.agreeOther, tuning.agreeAlike, tuning.agreeReach);
		context_->CopyResource(fields_[0].texture.get(), fine.flow[2].texture.get());
		context_->CopyResource(fields_[1].texture.get(), fine.scratch.texture.get());
	}
	tint_ = tintOther_ = nullptr;
	if(bothSides && tuning.border > 0.5f && tuning.agree > 0.5f)
	{
		ID3D11ShaderResourceView *lumaPrevious = fine.luma[current_ ^ 1].resource.get(), *lumaCurrent = fine.luma[current_].resource.get();
		Pass(psBorder_.get(), fine.flow[2], fine.width, fine.height, lumaPrevious, fields_[1].resource.get(), lumaCurrent, fields_[0].resource.get(), -1.0f, tuning.border);
		Pass(psBorder_.get(), fine.scratch, fine.width, fine.height, lumaCurrent, fields_[0].resource.get(), lumaPrevious, fields_[1].resource.get(), 1.0f, tuning.border);
		context_->CopyResource(fields_[0].texture.get(), fine.flow[2].texture.get());
		context_->CopyResource(fields_[1].texture.get(), fine.scratch.texture.get());
	}
	// (the current picture is the next estimate's previous one)
	if(bothSides)
		context_->CopyResource(history_.texture.get(), fields_[1].texture.get());
	haveHistory_ = bothSides;

	Pass(psMotion_.get(), motion_, fine.width, fine.height, nullptr, change_.resource.get(), nullptr, settled_->resource.get(),
			static_cast<float>(width) / static_cast<float>(fine.width), static_cast<float>(height) / static_cast<float>(fine.height),
			tuning.sceneChange);

	// ---- where the accumulated picture deserves to be shown
	Pass(psTrustRaw_.get(), fine.products, fine.width, fine.height, nullptr, nullptr, nullptr, settled_->resource.get(),
			tuning.trustResidualLow, tuning.trustResidualHigh);
	Pass(psBlurH_.get(), fine.scratch, fine.width, fine.height, fine.products.resource.get());
	Pass(psTrust_.get(), trust_[current_], fine.width, fine.height, fine.scratch.resource.get(), trust_[current_ ^ 1].resource.get(),
			change_.resource.get(), nullptr, tuning.trustFall, tuning.trustRise, tuning.sceneChange);

	result.reset = sceneChanged;

	field_.flowTexture = settled_->texture.get();
	field_.flow = settled_->resource.get();
	field_.flowPrevious = bothSides ? fields_[0].resource.get() : nullptr;
	field_.lumaCurrent = fine.luma[current_].resource.get();
	field_.lumaPrevious = fine.luma[current_ ^ 1].resource.get();
	field_.change = change_.resource.get();
	field_.sceneChange = tuning.sceneChange;
	field_.width = fine.width;
	field_.height = fine.height;
	field_.valid = true;
	return true;
}

void MotionEstimator::Solve(int target, const Surface *prior, float priorMode, bool measureChange, Surface &out, float sign, bool search)
{
	const Tuning &tuning = GetTuning();
	const int count = static_cast<int>(levels_.size());
	const int top = count - 1;
	const bool soften = tuning.soften > 0.5f;
	const int rounds = search ? static_cast<int>(tuning.search) : 0;

	// ---- from the smallest level to the finest
	const Surface *flow = &zero_;
	float scaleX = 1.0f;
	float scaleY = 1.0f;
	for(int l = top; l >= finest_; l--)
	{
		Level &level = levels_[static_cast<size_t>(l)];
		const int w = level.width;
		const int h = level.height;
		ID3D11ShaderResourceView *cur = (soften ? level.match : level.luma)[target].resource.get();
		ID3D11ShaderResourceView *prev = (soften ? level.match : level.luma)[target ^ 1].resource.get();
		// Which of this level's three surfaces holds the motion so far (-1: none of
		// them, it comes from the level above), and one that is free to write to.
		int at = -1;
		const auto freeSlot = [&](int other = -1) {
			for(int k = 0; k < 3; k++)
			{
				if(k != at && k != other)
					return k;
			}
			return 0;
		};
		const auto took = [&](int slot) {
			flow = &level.flow[slot];
			at = slot;
			scaleX = scaleY = 1.0f;
		};
		// One Lucas-Kanade iteration from the motion known so far.
		const auto iterate = [&](float regularisation, bool cubic) {
			const int to = freeSlot();
			Pass(cubic ? psProductsCubic_.get() : psProducts_.get(), level.products, w, h, cur, level.gradient.resource.get(), prev,
					flow->resource.get(), scaleX, scaleY, tuning.residualClip);
			Pass(psBlurH_.get(), level.scratch, w, h, level.products.resource.get());
			Pass(psSolve_.get(), level.flow[to], w, h, level.scratch.resource.get(), level.tensor.resource.get(), nullptr,
					flow->resource.get(), scaleX, scaleY, regularisation, tuning.maxStep);
			if(tuning.verify > 0.5f && rounds > 0)
			{
				// (a step that follows the slope across the border of a thing lands
				// between two motions: kept only where the pictures agree better with it)
				const int chosen = freeSlot(to);
				Pass(psChoose_.get(), level.flow[chosen], w, h, cur, level.flow[to].resource.get(), prev, flow->resource.get(), scaleX, scaleY);
				took(chosen);
			}
			else
				took(to);
		};

		Pass(psGradient_.get(), level.gradient, w, h, cur);
		Pass(psTensor_.get(), level.scratch, w, h, level.gradient.resource.get());
		Pass(psBlurV_.get(), level.tensor, w, h, level.scratch.resource.get());

		// Motions proposed, the one that fits kept (see PSSearch).
		for(int round = 0; round < rounds; round++)
		{
			const int to = freeSlot();
			extra_[0] = tuning.searchNear;
			extra_[1] = round == 0 ? tuning.searchFar : tuning.searchFar * 0.5f;
			extra_[3] = tuning.searchStay;
			const bool known = prior != nullptr && round == 0;
			wide_ = round == 0 && l >= static_cast<int>(tuning.searchWideLevel) ? tuning.searchWide : 0.0f;
			span_ = known ? tuning.searchLanding : 0.0f;
			wideStep_ = tuning.searchWideStep;
			tint_ = &level.tint[target];
			tintOther_ = &level.tint[target ^ 1];
			Pass(psSearch_.get(), level.flow[to], w, h, cur, known ? prior->resource.get() : nullptr, prev, flow->resource.get(), scaleX, scaleY,
					known ? priorMode : 0.0f, known ? static_cast<float>(w) / static_cast<float>(prior->width) : 0.0f);
			tint_ = tintOther_ = nullptr;
			extra_[0] = extra_[1] = extra_[2] = extra_[3] = 0.0f;
			wide_ = span_ = 0.0f;
			took(to);
		}

		if(l >= full_)
		{
			const bool coarse = l >= top - 2;
			const int iterations = static_cast<int>(coarse ? tuning.coarseIterations : tuning.fineIterations);
			for(int k = 0; k < iterations; k++)
				iterate(coarse ? tuning.regularisationCoarse : tuning.regularisationFine, tuning.cubicAll > 0.5f);
			if(tuning.median > 0.5f)
			{
				const int to = freeSlot();
				Pass(psMedian_.get(), level.flow[to], w, h, flow->resource.get());
				took(to);
			}

			// Where the motion cannot be seen, take it from the sure pixels around.
			Pass(psConfidence_.get(), level.confidence, w, h, cur, level.tensor.resource.get(), prev, flow->resource.get(), tuning.sureTensor,
					tuning.sureResidual, rounds > 0 ? tuning.sureAny : 0.0f);
			context_->GenerateMips(level.confidence.resource.get());
			D3D11_TEXTURE2D_DESC confidenceDesc{};
			level.confidence.texture->GetDesc(&confidenceDesc);
			{
				const int to = freeSlot();
				Pass(psSpread_.get(), level.flow[to], w, h, nullptr, level.confidence.resource.get(), nullptr, flow->resource.get(),
						tuning.fallbackWeight, static_cast<float>(confidenceDesc.MipLevels - 1), tuning.spreadDecay);
				took(to);
			}

			if(l == changeLevel_ && measureChange)
			{
				// How much of the picture the motion fails to explain: its mean tells a
				// change of scene, here for this frame's vectors and (read back without
				// waiting, so one or two frames late) for whoever accumulates pictures.
				Pass(psResidual_.get(), change_, w, h, flow->resource.get());
				context_->GenerateMips(change_.resource.get());
				Readback &readback = readbacks_[readbackIndex_];
				if(!readback.pending)
				{
					context_->CopySubresourceRegion(readback.staging.get(), 0, 0, 0, 0, change_.texture.get(), changeLastMip_, nullptr);
					readback.pending = true;
					readbackIndex_ = (readbackIndex_ + 1) % static_cast<int>(std::size(readbacks_));
				}
			}

			if(l == full_)
			{
				// Once more where the picture does show the motion (the spreading
				// replaced it along edges), then average it inside each object.
				if(tuning.finalIteration > 0.5f)
					iterate(tuning.regularisationFinal, tuning.cubicAll > 0.5f);
				const int smoothPasses = static_cast<int>(tuning.smoothPasses);
				for(int pass = 0; pass < smoothPasses; pass++)
				{
					// Wide first, then close.
					const float spacing = pass == 0 && smoothPasses > 1 ? 2.0f : 1.0f;
					const int to = freeSlot();
					Pass(psSmooth_.get(), level.flow[to], w, h, cur, level.confidence.resource.get(), nullptr, flow->resource.get(), spacing,
							tuning.smoothLuma);
					took(to);
				}
			}
		}
		else
		{
			// Below the level that got the whole treatment the motion is known to a
			// fraction of a pixel: only sharpen it where the picture shows it.
			const int iterations = std::max(1, static_cast<int>(tuning.refineIterations));
			for(int k = 0; k < iterations; k++)
				iterate(tuning.regularisationFinal, tuning.cubic > 0.5f);
		}

		if(l > finest_)
		{
			const Level &below = levels_[static_cast<size_t>(l) - 1];
			scaleX = static_cast<float>(below.width) / static_cast<float>(w);
			scaleY = static_cast<float>(below.height) / static_cast<float>(h);
		}
		else
		{
			// What does not move is set to an exact zero.
			// (with settle off, lengths that keep everything)
			extra_[0] = tuning.settle > 0.5f ? tuning.dropLow : 1.0e6f;
			extra_[1] = tuning.settle > 0.5f ? tuning.dropHigh : 2.0e6f;
			extra_[2] = sign;
			Pass(psSettle_.get(), out, w, h, cur, nullptr, prev, flow->resource.get(), tuning.settleLow, tuning.settleHigh,
					tuning.settle > 0.5f ? tuning.stillLow : -2.0f, tuning.settle > 0.5f ? tuning.stillHigh : -1.0f);
			extra_[0] = extra_[1] = extra_[2] = 0.0f;
		}
	}
}

void MotionEstimator::VisualizeTrust(ID3D11RenderTargetView *target, int width, int height)
{
	if(!ready_ || !trust_[current_].resource || !target)
		return;
	Pass(psGrey_.get(), target, width, height, trust_[current_].width, trust_[current_].height, trust_[current_].resource.get(), nullptr,
			nullptr, nullptr);
}

void MotionEstimator::Visualize(ID3D11RenderTargetView *target, int width, int height, float maxPixels, float expectedX, float expectedY)
{
	if(!ready_ || !motion_.resource || !target)
		return;
	Pass(psVisualize_.get(), target, width, height, width_, height_, nullptr, nullptr, nullptr, motion_.resource.get(), maxPixels, expectedX,
			expectedY);
}

void MotionEstimator::Overwrite(float x, float y)
{
	if(!ready_ || !motion_.view)
		return;
	const float value[4] = { x, y, 0, 0 };
	context_->ClearRenderTargetView(motion_.view.get(), value);
}

void MotionEstimator::Refresh()
{
	if(!ready_ || !settled_ || !field_.valid || !motion_.view)
		return;
	const Level &fine = levels_[static_cast<size_t>(finest_)];
	Pass(psMotion_.get(), motion_, fine.width, fine.height, nullptr, change_.resource.get(), nullptr, settled_->resource.get(),
			static_cast<float>(width_) / static_cast<float>(fine.width), static_cast<float>(height_) / static_cast<float>(fine.height),
			GetTuning().sceneChange);
}

bool MotionEstimator::ReadField(std::vector<float> &motion, int &width, int &height, bool previous)
{
	motion.clear();
	const Surface *source = previous ? &fields_[0] : settled_;
	if(!ready_ || !source || !source->texture || !field_.valid)
		return false;
	D3D11_TEXTURE2D_DESC desc{};
	source->texture->GetDesc(&desc);
	D3D11_TEXTURE2D_DESC existing{};
	if(summaryStaging_)
		summaryStaging_->GetDesc(&existing);
	if(!summaryStaging_ || existing.Width != desc.Width || existing.Height != desc.Height)
	{
		summaryStaging_.reset();
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		if(FAILED(device_->CreateTexture2D(&desc, nullptr, &summaryStaging_)))
			return false;
	}
	context_->CopyResource(summaryStaging_.get(), source->texture.get());
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(context_->Map(summaryStaging_.get(), 0, D3D11_MAP_READ, 0, &mapped)))
		return false;
	width = source->width;
	height = source->height;
	motion.resize(static_cast<size_t>(width) * height * 2);
	for(int y = 0; y < height; y++)
	{
		const auto *row = reinterpret_cast<const uint16_t *>(static_cast<const uint8_t *>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch);
		float *out = motion.data() + static_cast<size_t>(y) * width * 2;
		for(int x = 0; x < width; x++)
		{
			out[x * 2] = HalfToFloat(row[x * 4]);
			out[x * 2 + 1] = HalfToFloat(row[x * 4 + 1]);
		}
	}
	context_->Unmap(summaryStaging_.get(), 0);
	return true;
}

bool MotionEstimator::WriteField(const std::vector<float> &motion, int width, int height, bool previous)
{
	const Surface *target = previous ? &fields_[0] : settled_;
	if(!ready_ || !target || !target->texture || !field_.valid || width != target->width || height != target->height
			|| motion.size() < static_cast<size_t>(width) * height * 2)
		return false;
	// (xy: the motion, z: nothing left unexplained, w: 1 where it moves)
	std::vector<uint16_t> halves(static_cast<size_t>(width) * height * 4);
	for(size_t i = 0; i < static_cast<size_t>(width) * height; i++)
	{
		const float x = motion[i * 2], y = motion[i * 2 + 1];
		halves[i * 4] = FloatToHalf(x);
		halves[i * 4 + 1] = FloatToHalf(y);
		halves[i * 4 + 2] = 0;
		halves[i * 4 + 3] = FloatToHalf(x != 0.0f || y != 0.0f ? 1.0f : 0.0f);
	}
	context_->UpdateSubresource(target->texture.get(), 0, nullptr, halves.data(), static_cast<UINT>(width) * 8, 0);
	return true;
}

bool MotionEstimator::Summarize(Summary &summary)
{
	summary = {};
	if(!ready_ || !settled_ || !settled_->texture)
		return false;
	D3D11_TEXTURE2D_DESC desc{};
	settled_->texture->GetDesc(&desc);
	D3D11_TEXTURE2D_DESC existing{};
	if(summaryStaging_)
		summaryStaging_->GetDesc(&existing);
	if(!summaryStaging_ || existing.Width != desc.Width || existing.Height != desc.Height)
	{
		summaryStaging_.reset();
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		if(FAILED(device_->CreateTexture2D(&desc, nullptr, &summaryStaging_)))
			return false;
	}
	context_->CopyResource(summaryStaging_.get(), settled_->texture.get());
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if(FAILED(context_->Map(summaryStaging_.get(), 0, D3D11_MAP_READ, 0, &mapped)))
		return false;

	const int w = settled_->width;
	const int h = settled_->height;
	const double toFullX = static_cast<double>(width_) / w;
	const double toFullY = static_cast<double>(height_) / h;
	double sumX = 0, sumY = 0, sumXX = 0, sumYY = 0, sumResidual = 0;
	uint64_t still = 0;
	// Sixteenths of a pixel, +/- 256 pixels.
	constexpr int kBins = 8192;
	std::vector<uint32_t> histogramX(kBins, 0), histogramY(kBins, 0);
	const auto bin = [](double value) { return std::clamp(static_cast<int>(std::lround(value * 16.0)) + kBins / 2, 0, kBins - 1); };
	const auto rowAt = [&](int y) {
		return reinterpret_cast<const uint16_t *>(static_cast<const uint8_t *>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch);
	};
	for(int y = 0; y < h; y++)
	{
		const uint16_t *row = rowAt(y);
		for(int x = 0; x < w; x++)
		{
			const double fx = HalfToFloat(row[x * 4]) * toFullX;
			const double fy = HalfToFloat(row[x * 4 + 1]) * toFullY;
			sumX += fx;
			sumY += fy;
			sumXX += fx * fx;
			sumYY += fy * fy;
			sumResidual += HalfToFloat(row[x * 4 + 2]);
			histogramX[static_cast<size_t>(bin(fx))]++;
			histogramY[static_cast<size_t>(bin(fy))]++;
			// (the sign bit alone is "minus zero")
			if((row[x * 4] & 0x7FFFu) == 0 && (row[x * 4 + 1] & 0x7FFFu) == 0)
				still++;
		}
	}
	const double n = static_cast<double>(w) * h;
	const auto median = [&](const std::vector<uint32_t> &histogram) {
		uint64_t seen = 0;
		for(int i = 0; i < kBins; i++)
		{
			seen += histogram[static_cast<size_t>(i)];
			if(static_cast<double>(seen) >= n / 2)
				return static_cast<double>(i - kBins / 2) / 16.0;
		}
		return 0.0;
	};
	summary.medianX = median(histogramX);
	summary.medianY = median(histogramY);
	const Tuning &tuning = GetTuning();
	summary.expected = tuning.expect > 0.5f;
	// The test clips carry their picture number in the top left corner: those
	// flashing squares have no motion to speak of.
	const int firstRow = h * 8 / 100;
	uint64_t agreeing = 0, within10 = 0, within25 = 0, measured = 0, closeCount = 0;
	double errorSum = 0, closeX = 0, closeY = 0;
	for(int y = 0; y < h; y++)
	{
		const uint16_t *row = rowAt(y);
		for(int x = 0; x < w; x++)
		{
			const double fx = HalfToFloat(row[x * 4]) * toFullX;
			const double fy = HalfToFloat(row[x * 4 + 1]) * toFullY;
			if(std::fabs(fx - summary.medianX) <= 0.15 && std::fabs(fy - summary.medianY) <= 0.15)
				agreeing++;
			if(summary.expected && y >= firstRow)
			{
				const double error = std::hypot(fx - tuning.expectX, fy - tuning.expectY);
				errorSum += error;
				measured++;
				if(error <= 0.1)
					within10++;
				if(error <= 0.25)
					within25++;
				if(error <= 0.5)
				{
					closeX += fx - tuning.expectX;
					closeY += fy - tuning.expectY;
					closeCount++;
				}
			}
		}
	}
	if(measured)
	{
		summary.errorMean = errorSum / static_cast<double>(measured);
		summary.within10 = static_cast<double>(within10) / static_cast<double>(measured);
		summary.within25 = static_cast<double>(within25) / static_cast<double>(measured);
		if(closeCount)
		{
			summary.biasX = closeX / static_cast<double>(closeCount);
			summary.biasY = closeY / static_cast<double>(closeCount);
		}
	}
	context_->Unmap(summaryStaging_.get(), 0);

	summary.agree = static_cast<double>(agreeing) / n;
	summary.meanX = sumX / n;
	summary.meanY = sumY / n;
	summary.spread = std::sqrt(std::max(0.0, sumXX / n - summary.meanX * summary.meanX + sumYY / n - summary.meanY * summary.meanY));
	summary.still = static_cast<double>(still) / n;
	summary.residual = sumResidual / n;
	return true;
}

} // namespace psr
