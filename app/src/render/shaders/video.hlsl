// convert : NV12 / P010 planes -> RGB at the stream's resolution
// upscale : bilinear, Catmull-Rom bicubic, separable Lanczos-3
// final   : picture adjustments, optional contrast-adaptive sharpening,
//           optional split-screen comparison with a plain bilinear upscale

cbuffer Params : register(b0)
{
	float4 srcSize;   // xy: size of the texture sampled as tex0, zw: 1 / size
	float4 dstSize;   // xy: size of the render target, zw: 1 / size
	float4 yuvOffset; // convert: subtracted from (Y, Cb, Cr)
	                  // final: x: deband threshold (0 = off), y: its radius in texels, z: grain
	float4 yuvRow0;   // convert: YCbCr -> R        final: colour matrix (saturation, hue, temperature), row R
	float4 yuvRow1;   // convert: YCbCr -> G        final: row G
	float4 yuvRow2;   // convert: YCbCr -> B        final: row B
	float4 adjust;    // x: brightness offset, y: contrast gain, w: gamma exponent
	                  // final: z: 1 = the picture is HDR10 and this target is SDR (screenshots): convert at the end
	float4 misc;      // x: sharpening 0..1, y: comparison split (-1 = off), z: chroma u offset
	                  // convert: w: 0 = SDR stream, 1 = HDR10 stream converted to SDR, 2 = HDR10 stream kept as it is
	float4 dir;       // xy: axis of a separable pass, z: anti-ringing 0..1, w: chroma size x
	                  // final: x: 1 = tex1 (the comparison side) is SDR while the picture is HDR10,
	                  //        y: nits given to SDR white in an HDR10 picture, w: HDR level shown as SDR white
	float4 extra;     // x: chroma size y, y: SDR white in nits for HDR tone mapping
	                  // final: z: 1 when tex0 is enlarged by this pass (zoom), w: a number that changes every frame
	float4 look;      // final: x: shadows, y: highlights, z: vibrance (-1..1 each), w: clarity 0..1
	                  // clean: x: the largest difference that counts as the encoder's
	float4 look2;     // final: x: share of the colour table 0..1, y: its size, z: film grain 0..1,
	                  //        w: 1 = the comparison of the settings: the stream's own picture is at the
	                  //           left of the split, and the interface draws the line
};

Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D texAround : register(t2);  // final: the picture's luma, blurred and small (clarity); hold: where something moves (PSStir)
Texture3D texTable : register(t3);   // final: a colour table (.cube)
SamplerState sampLinear : register(s0);
SamplerState sampPoint : register(s1);

struct VSOut
{
	float4 pos : SV_Position;
	float2 uv : TEXCOORD0;
};

// One triangle covering the whole target.
VSOut VSMain(uint id : SV_VertexID)
{
	VSOut o;
	o.uv = float2((id << 1) & 2, id & 2);
	o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
	return o;
}

// Catmull-Rom filtering with 9 bilinear fetches.
float4 SampleCatmullRom(Texture2D tex, float2 uv, float2 texSize)
{
	float2 samplePos = uv * texSize;
	float2 texPos1 = floor(samplePos - 0.5) + 0.5;
	float2 f = samplePos - texPos1;

	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	float2 w3 = f * f * (-0.5 + 0.5 * f);

	float2 w12 = w1 + w2;
	float2 offset12 = w2 / w12;

	float2 texPos0 = (texPos1 - 1.0) / texSize;
	float2 texPos3 = (texPos1 + 2.0) / texSize;
	float2 texPos12 = (texPos1 + offset12) / texSize;

	float4 result = 0;
	result += tex.SampleLevel(sampLinear, float2(texPos0.x, texPos0.y), 0) * w0.x * w0.y;
	result += tex.SampleLevel(sampLinear, float2(texPos12.x, texPos0.y), 0) * w12.x * w0.y;
	result += tex.SampleLevel(sampLinear, float2(texPos3.x, texPos0.y), 0) * w3.x * w0.y;
	result += tex.SampleLevel(sampLinear, float2(texPos0.x, texPos12.y), 0) * w0.x * w12.y;
	result += tex.SampleLevel(sampLinear, float2(texPos12.x, texPos12.y), 0) * w12.x * w12.y;
	result += tex.SampleLevel(sampLinear, float2(texPos3.x, texPos12.y), 0) * w3.x * w12.y;
	result += tex.SampleLevel(sampLinear, float2(texPos0.x, texPos3.y), 0) * w0.x * w3.y;
	result += tex.SampleLevel(sampLinear, float2(texPos12.x, texPos3.y), 0) * w12.x * w3.y;
	result += tex.SampleLevel(sampLinear, float2(texPos3.x, texPos3.y), 0) * w3.x * w3.y;
	return result;
}

// Smallest and largest of the four texels around uv: the range a correct
// interpolation should stay in. Used to remove overshoot halos.
void LocalRange(Texture2D tex, float2 uv, float2 texSize, out float3 lo, out float3 hi)
{
	float2 base = (floor(uv * texSize - 0.5) + 0.5) / texSize;
	float2 step = 1.0 / texSize;
	float3 a = tex.SampleLevel(sampPoint, base, 0).rgb;
	float3 b = tex.SampleLevel(sampPoint, base + float2(step.x, 0), 0).rgb;
	float3 c = tex.SampleLevel(sampPoint, base + float2(0, step.y), 0).rgb;
	float3 d = tex.SampleLevel(sampPoint, base + step, 0).rgb;
	lo = min(min(a, b), min(c, d));
	hi = max(max(a, b), max(c, d));
}

float3 PQToLinear(float3 e)
{
	const float m1 = 0.1593017578125;
	const float m2 = 78.84375;
	const float c1 = 0.8359375;
	const float c2 = 18.8515625;
	const float c3 = 18.6875;
	float3 p = pow(max(e, 0.0), 1.0 / m2);
	return pow(max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1); // 1.0 = 10000 nits
}

float3 LinearToPQ(float3 l)
{
	const float m1 = 0.1593017578125;
	const float m2 = 78.84375;
	const float c1 = 0.8359375;
	const float c2 = 18.8515625;
	const float c3 = 18.6875;
	float3 p = pow(max(l, 0.0), m1); // 1.0 = 10000 nits
	return pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}

// An HDR10 colour (PQ, BT.2020 primaries) for an SDR output: linear light,
// BT.709 primaries, highlights rolled off, gamma 2.2. whiteNits: the HDR
// level shown as SDR white.
float3 HdrToSdr(float3 pq, float whiteNits)
{
	float3 lin = PQToLinear(saturate(pq)) * (10000.0 / whiteNits);
	float3 r709 = float3(
		dot(float3(1.6605, -0.5876, -0.0728), lin),
		dot(float3(-0.1246, 1.1329, -0.0083), lin),
		dot(float3(-0.0182, -0.1006, 1.1187), lin));
	r709 = max(r709, 0.0);
	const float white = 5.0; // input level mapped to display white
	float lum = dot(r709, float3(0.2126, 0.7152, 0.0722));
	float mapped = lum * (1.0 + lum / (white * white)) / (1.0 + lum);
	r709 *= lum > 1e-5 ? mapped / lum : 1.0;
	return pow(saturate(r709), 1.0 / 2.2);
}

// The light of an HDR10 colour (PQ, BT.2020 primaries) in BT.709 primaries,
// 1.0 being whiteNits.
float3 HdrToLinear709(float3 pq, float whiteNits)
{
	float3 lin = PQToLinear(saturate(pq)) * (10000.0 / whiteNits);
	return max(float3(
		dot(float3(1.6605, -0.5876, -0.0728), lin),
		dot(float3(-0.1246, 1.1329, -0.0083), lin),
		dot(float3(-0.0182, -0.1006, 1.1187), lin)), 0.0);
}

// An HDR10 colour of a PS5 stream back to the SDR picture the console would have
// sent. Inside its HDR10 picture a PS5 gives every SDR level V the light
// whiteNits * V^2.2, BT.709 primaries kept (measured; 247 nits for white). With
// knee >= 1 (the picture has nothing above white) this is the exact inverse up to
// white. Otherwise the picture has highlights above white (a game made for HDR):
// from `knee` (in SDR whites, below 1) a shoulder brings the brightest light of the
// picture (`peak`, in SDR whites, measured on the pictures) to white, hues kept, so
// the tones between the knee and white are softened too, to make room.
float3 HdrStreamToSdr(float3 pq, float whiteNits, float knee, float peak)
{
	float3 c = HdrToLinear709(pq, whiteNits);
	float m = max(c.r, max(c.g, c.b));
	if(knee < 1.0 && m > knee)
	{
		// From the knee on, an extended Reinhard curve: slope 1 where it starts,
		// white reached at the peak and never before, always rising.
		float x = (m - knee) / (1.0 - knee);
		float top = max((peak - knee) / (1.0 - knee), 1.0);
		float y = min(x * (1.0 + x / (top * top)) / (1.0 + x), 1.0);
		c *= (knee + (1.0 - knee) * y) / m;
	}
	return pow(saturate(c), 1.0 / 2.2);
}

// An SDR colour (gamma 2.2, BT.709) placed in an HDR10 picture, its white at whiteNits.
float3 SdrToHdr(float3 sdr, float whiteNits)
{
	float3 lin = pow(saturate(sdr), 2.2);
	float3 r2020 = float3(
		dot(float3(0.6274, 0.3293, 0.0433), lin),
		dot(float3(0.0691, 0.9195, 0.0114), lin),
		dot(float3(0.0164, 0.0880, 0.8956), lin));
	return LinearToPQ(r2020 * (whiteNits / 10000.0));
}

// tex0: luma plane, tex1: chroma plane (half resolution, left-sited).
float4 PSConvert(VSOut i) : SV_Target
{
	float y = tex0.SampleLevel(sampPoint, i.uv, 0).r;
	float2 chromaSize = float2(dir.w, extra.x);
	float2 c = SampleCatmullRom(tex1, i.uv + float2(misc.z, 0), chromaSize).rg;
	// Keep the interpolated chroma inside its neighbourhood: no colour fringes.
	float3 lo, hi;
	LocalRange(tex1, i.uv + float2(misc.z, 0), chromaSize, lo, hi);
	c = clamp(c, lo.rg, hi.rg);

	float3 yuv = float3(y, c) - yuvOffset.xyz;
	float3 rgb = float3(dot(yuvRow0.xyz, yuv), dot(yuvRow1.xyz, yuv), dot(yuvRow2.xyz, yuv));

	// misc.w: 0 = an SDR stream; 1 = an HDR10 stream shown as SDR (converted
	// here: extra.y the light of SDR white in nits, extra.z the knee and extra.w
	// the peak of HdrStreamToSdr); 2 = an HDR10 stream on an HDR output: its
	// values go through as they are, PQ and BT.2020, all the way to the display.
	if(misc.w > 0.5 && misc.w < 1.5)
		rgb = HdrStreamToSdr(rgb, extra.y, extra.z, extra.w);
	return float4(saturate(rgb), 1);
}

float4 PSBilinear(VSOut i) : SV_Target
{
	return float4(tex0.SampleLevel(sampLinear, i.uv, 0).rgb, 1);
}

float4 PSNearest(VSOut i) : SV_Target
{
	return float4(tex0.SampleLevel(sampPoint, i.uv, 0).rgb, 1);
}

float4 PSBicubic(VSOut i) : SV_Target
{
	float3 c = SampleCatmullRom(tex0, i.uv, srcSize.xy).rgb;
	float3 lo, hi;
	LocalRange(tex0, i.uv, srcSize.xy, lo, hi);
	c = lerp(c, clamp(c, lo, hi), dir.z);
	return float4(saturate(c), 1);
}

// A picture brought to another size along one axis (dir.xy), smaller as a rule, as sharp as that
// size can hold: Lanczos-2, as wide as one pixel of the result asks for.
float4 PSShrink(VSOut i) : SV_Target
{
	float2 axis = dir.xy;
	float ratio = max(dot(srcSize.xy * dstSize.zw, axis), 1.0); // pixels of the picture in one of the result
	float along = dot(i.uv * srcSize.xy, axis) - 0.5;
	float first = ceil(along - 2.0 * ratio);
	float3 sum = 0;
	float weights = 0;
	for(int k = 0; k < 18; k++)
	{
		float x = abs(first + float(k) - along) / ratio;
		if(x >= 2.0)
			continue;
		float px = 3.14159265358979 * max(x, 1.0e-4);
		float w = 2.0 * sin(px) * sin(px * 0.5) / (px * px);
		sum += w * tex0.SampleLevel(sampPoint, i.uv + axis * ((first + float(k) - along) * dot(srcSize.zw, axis)), 0).rgb;
		weights += w;
	}
	return float4(saturate(sum / weights), 1);
}

// Where something moves, or did a moment ago. tex0: the motion estimated, in pixels of the stream,
// tex1: the answer for the picture before. (A console sends each picture of a game at 30 twice: the
// second has no motion, and is no other picture for all that.)
float4 PSStir(VSOut i) : SV_Target
{
	float moves = 0.0;
	[unroll] for(int k = 0; k < 4; k++)
	{
		float2 p = i.uv + (float2(k & 1, k >> 1) - 0.5) * 0.5 * dstSize.zw;
		moves = max(moves, smoothstep(0.1, 0.5, length(tex0.SampleLevel(sampLinear, p, 0).xy)));
	}
	return float4(max(moves, tex1.SampleLevel(sampPoint, i.uv, 0).r - 0.05), 0, 0, 1);
}

// What DLSS, FSR or XeSS made of a picture (tex0), held to that very picture, enlarged (tex1).
//
// They gather their picture from those before, along a motion that is only estimated here: what
// moves can leave a trail behind it, and loses some of its fine detail. The picture of now says
// what is there. So no colour goes further past those it has right there than extra.x, and extra.y
// of what they span; and where something moves (texAround) and the detail is weaker than in the
// picture of now, that one's own is taken instead. What does not move keeps all that they bring: it
// no longer flickers.
float4 PSHold(VSOut i) : SV_Target
{
	static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);
	float3 lo = 1, hi = 0, made = 0, now = 0;
	float madeLo = 1, madeHi = 0, nowLo = 1, nowHi = 0;
	[unroll]
	for(int y = -1; y <= 1; y++)
	{
		[unroll]
		for(int x = -1; x <= 1; x++)
		{
			float2 uv = i.uv + float2(x, y) * srcSize.zw;
			float3 a = tex0.SampleLevel(sampPoint, uv, 0).rgb, b = tex1.SampleLevel(sampPoint, uv, 0).rgb;
			lo = min(lo, b);
			hi = max(hi, b);
			float la = dot(a, kLuma), lb = dot(b, kLuma);
			madeLo = min(madeLo, la);
			madeHi = max(madeHi, la);
			nowLo = min(nowLo, lb);
			nowHi = max(nowHi, lb);
			if(x == 0 && y == 0)
			{
				made = a;
				now = b;
			}
		}
	}
	float3 margin = extra.x + extra.y * (hi - lo);
	float3 held = clamp(made, lo - margin, hi + margin);
	// (what the encoder leaves on a plain place is no detail: it is what they are there to take away)
	float there = nowHi - nowLo, left = madeHi - madeLo;
	float weaker = saturate((there * extra.z - left) / max(there * extra.w, 1e-4)) * smoothstep(0.03, 0.08, there);
	weaker *= texAround.SampleLevel(sampLinear, i.uv, 0).r;
	float3 off = abs(made - held);
	float strayed = smoothstep(0.02, 0.10, max(off.r, max(off.g, off.b)));
	return float4(saturate(lerp(held, now, max(weaker, strayed))), 1);
}

float LanczosWeight(float x)
{
	const float a = 3.0;
	x = abs(x);
	if(x < 1e-4)
		return 1.0;
	if(x >= a)
		return 0.0;
	float px = 3.14159265358979 * x;
	return a * sin(px) * sin(px / a) / (px * px);
}

// One axis of a separable Lanczos-3 resize. dir.xy selects the axis.
float4 PSLanczos(VSOut i) : SV_Target
{
	float2 axis = dir.xy;
	float2 pos = i.uv * srcSize.xy;
	float along = dot(pos, axis) - 0.5;
	float base = floor(along);
	float f = along - base;

	float3 sum = 0;
	float wsum = 0;
	float3 lo = 1e9;
	float3 hi = -1e9;
	for(int k = -2; k <= 3; k++)
	{
		float w = LanczosWeight(float(k) - f);
		float2 uv = i.uv + axis * ((base + float(k) - along) * dot(srcSize.zw, axis));
		float3 c = tex0.SampleLevel(sampPoint, uv, 0).rgb;
		sum += c * w;
		wsum += w;
		if(k == 0 || k == 1)
		{
			lo = min(lo, c);
			hi = max(hi, c);
		}
	}
	float3 c = sum / wsum;
	c = lerp(c, clamp(c, lo, hi), dir.z);
	return float4(saturate(c), 1);
}

float Hash(float2 p)
{
	float3 p3 = frac(float3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return frac((p3.x + p3.y) * p3.z);
}

// The upscaled picture around uv. Texel for texel when the final pass draws
// it at its own size; smoothly when the zoom enlarges it.
float3 FetchScaled(float2 uv)
{
	if(extra.z > 0.5)
		return tex0.SampleLevel(sampLinear, uv, 0).rgb;
	return tex0.SampleLevel(sampPoint, uv, 0).rgb;
}

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

// A tone curve that lifts (amount > 0) or lowers the dark end, black and white staying where
// they are, and everywhere rising.
float LiftDark(float l, float amount)
{
	float rest = 1.0 - l;
	return l + amount * (amount > 0.0 ? 1.6 : 0.7) * l * rest * rest * rest;
}

// What the picture is given last: clarity, shadows, highlights, vibrance, a colour table, grain.
float3 Look(float3 c, float2 uv, float2 pixel)
{
	// In an HDR10 picture the white of an ordinary one is a little over half the scale, and what
	// shines is above it: the shadows go up to there and the highlights begin there. In an
	// ordinary picture both have the whole scale.
	bool pq = dir.y > 0.0;
	float white = pq ? LinearToPQ((dir.y / 10000.0).xxx).r : 1.0;
	float above = pq ? white : 0.0;
	float l = dot(c, kLuma);
	if(look.w > 0.0)
	{
		// Clarity: what stands out from its surroundings (some fifty pixels wide) stands out
		// more, in the middle tones: the darkest and the lightest keep theirs.
		float tone = 2.0 * saturate(l / white) - 1.0;
		float middle = 1.0 - tone * tone;
		float away = clamp(l - texAround.SampleLevel(sampLinear, uv, 0).r, -0.2, 0.2);
		c = saturate(c + away * look.w * middle);
		l = dot(c, kLuma);
	}
	if(look.x != 0.0 || look.y != 0.0)
	{
		float to = l < white ? white * LiftDark(l / white, look.x) : l;
		// (the same curve at the other end, upside down: highlights lowered show what is in them)
		if(to > above)
			to = 1.0 - (1.0 - above) * LiftDark((1.0 - to) / (1.0 - above), -look.y);
		c = saturate(c * (to / max(l, 1.0e-4)));
		l = dot(c, kLuma);
	}
	if(look.z != 0.0)
	{
		// Vibrance: the less a colour has, the more it is given; a vivid one stays as it is.
		float has = saturate((max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b))) / white);
		c = saturate(lerp(l.xxx, c, 1.0 + look.z * (look.z > 0.0 ? 1.0 - has : 1.0)));
	}
	if(look2.x > 0.0)
	{
		float3 at = saturate(c) * ((look2.y - 1.0) / look2.y) + 0.5 / look2.y;
		c = lerp(c, saturate(texTable.SampleLevel(sampLinear, at, 0).rgb), look2.x);
	}
	if(look2.z > 0.0)
	{
		// Film grain: a new one every picture, strongest in the middle tones. (The same step of
		// an HDR10 value is nearly three times as much light.)
		float g = Hash(pixel + extra.w * float2(37.0, 17.0)) + Hash(pixel.yx + extra.w * float2(11.0, 53.0)) - 1.0;
		c = saturate(c + g * look2.z * (pq ? 0.045 : 0.12) * (0.35 + 0.65 * (1.0 - abs(2.0 * saturate(dot(c, kLuma) / white) - 1.0))));
	}
	return c;
}

// The picture's luma averaged over the cells of a small target (srcSize: the picture, dstSize:
// the target), then blurred along one axis (dir.xy, in cells): what clarity compares with.
float4 PSAround(VSOut i) : SV_Target
{
	float sum = 0.0;
	[unroll] for(int y = 0; y < 4; y++)
	{
		[unroll] for(int x = 0; x < 4; x++)
			sum += dot(tex0.SampleLevel(sampLinear, i.uv + (float2(x, y) - 1.5) * 0.25 * dstSize.zw, 0).rgb, kLuma);
	}
	return float4(sum / 16.0, 0, 0, 1);
}

float4 PSAroundBlur(VSOut i) : SV_Target
{
	static const float w[5] = { 0.227027, 0.194595, 0.121622, 0.054054, 0.016216 };
	float sum = tex0.SampleLevel(sampPoint, i.uv, 0).r * w[0];
	[unroll] for(int k = 1; k < 5; k++)
	{
		float2 o = dir.xy * dstSize.zw * k;
		sum += (tex0.SampleLevel(sampPoint, i.uv + o, 0).r + tex0.SampleLevel(sampPoint, i.uv - o, 0).r) * w[k];
	}
	return float4(sum, 0, 0, 1);
}

// What the encoder leaves around edges and in plain areas (a shimmer, faint blocks) taken off
// the stream's own picture, before it is enlarged: every pixel is averaged with those around it
// that differ from it by no more than the encoder's own errors do (look.x). A real detail
// differs by more, and stays.
float4 PSClean(VSOut i) : SV_Target
{
	float3 c = tex0.SampleLevel(sampPoint, i.uv, 0).rgb;
	float3 sum = c;
	float total = 1.0;
	[unroll] for(int y = -2; y <= 2; y++)
	{
		[unroll] for(int x = -2; x <= 2; x++)
		{
			if((x == 0 && y == 0) || abs(x) + abs(y) == 4)
				continue;
			float3 n = tex0.SampleLevel(sampPoint, i.uv + float2(x, y) * srcSize.zw, 0).rgb;
			float3 d = abs(n - c);
			// (judged on the luma mostly: the colour is coarser than the picture already)
			float apart = dot(d, kLuma) + 0.25 * max(d.r, max(d.g, d.b));
			float w = saturate(1.0 - apart / look.x);
			w *= w * (abs(x) + abs(y) > 2 ? 0.5 : 1.0);
			sum += n * w;
			total += w;
		}
	}
	return float4(sum / total, 1);
}

// tex0: the upscaled picture, tex1: the stream's own RGB picture.
float4 PSFinal(VSOut i) : SV_Target
{
	float3 c;
	bool compare = misc.y >= 0.0;
	bool settings = look2.w > 0.5;
	// (what was received, as it is: none of what is set below is on it)
	if(compare && settings && i.uv.x < misc.y)
		return float4(tex1.SampleLevel(sampLinear, i.uv, 0).rgb, 1);
	if(compare && !settings && i.uv.x > misc.y)
	{
		c = tex1.SampleLevel(sampLinear, i.uv, 0).rgb;
		// The stream's own picture is SDR while the output is HDR10 (RTX Video
		// HDR): place it in the HDR picture at the level of SDR white.
		if(dir.x > 0.5)
			c = SdrToHdr(c, dir.y);
	}
	else
	{
		if(extra.z > 0.5)
		{
			// Zoomed in: enlarge with a sharp filter kept free of halos.
			c = SampleCatmullRom(tex0, i.uv, srcSize.xy).rgb;
			float3 lo, hi;
			LocalRange(tex0, i.uv, srcSize.xy, lo, hi);
			c = clamp(c, lo, hi);
		}
		else
			c = tex0.SampleLevel(sampPoint, i.uv, 0).rgb;
		float2 t = srcSize.zw;
		if(misc.x > 0.0)
		{
			// Contrast-adaptive sharpening on a plus-shaped neighbourhood: strong on
			// soft detail, backing off near values that would clip.
			float3 n = FetchScaled(i.uv + float2(0, -t.y));
			float3 s = FetchScaled(i.uv + float2(0, t.y));
			float3 w = FetchScaled(i.uv + float2(-t.x, 0));
			float3 e = FetchScaled(i.uv + float2(t.x, 0));
			float3 mn = min(min(n, s), min(w, e));
			float3 mx = max(max(n, s), max(w, e));
			float3 hitMin = min(mn, c) / (4.0 * mx + 1e-5);
			float3 hitMax = (1.0 - max(mx, c)) / (4.0 * mn - 4.0 - 1e-5);
			float3 lobeRgb = max(-hitMin, hitMax);
			float lobe = max(-0.1875, min(max(lobeRgb.r, max(lobeRgb.g, lobeRgb.b)), 0.0)) * misc.x;
			c = (lobe * (n + s + w + e) + c) / (4.0 * lobe + 1.0);
		}
		if(yuvOffset.x > 0.0)
		{
			// Gradient smoothing: where the picture around is within a hair of this
			// pixel (the steps compression leaves in skies and shadows), take the
			// average of four points at a random distance. Two rounds, the second
			// wider and stricter. A real edge or texture is beyond the threshold
			// and stays as it is.
			for(int k = 1; k <= 2; k++)
			{
				float angle = Hash(i.pos.xy + float2(17.0 * k, extra.w)) * 6.2831853;
				float reach = (0.25 + 0.75 * Hash(i.pos.yx + float2(extra.w, 31.0 * k))) * yuvOffset.y * k;
				float2 o = float2(cos(angle), sin(angle)) * reach * t;
				float2 p = float2(-o.y, o.x);
				float3 around = (tex0.SampleLevel(sampLinear, i.uv + o, 0).rgb + tex0.SampleLevel(sampLinear, i.uv - o, 0).rgb
					+ tex0.SampleLevel(sampLinear, i.uv + p, 0).rgb + tex0.SampleLevel(sampLinear, i.uv - p, 0).rgb) * 0.25;
				float3 d = abs(around - c);
				if(max(d.r, max(d.g, d.b)) < yuvOffset.x / k)
					c = around;
			}
			// A grain finer than one step of the display, so the smoothed gradient
			// does not fall back into bands when it is rounded to 8 bits.
			c += (Hash(i.pos.xy + extra.w * 7.0) - 0.5) * yuvOffset.z;
		}
	}
	// The dividing line: white, which in an HDR10 picture means the level of
	// SDR white and not the brightest value there is.
	if(compare && !settings && abs(i.uv.x - misc.y) < dstSize.z * 1.5)
		c = dir.y > 0.0 ? LinearToPQ((dir.y / 10000.0).xxx) : float3(1, 1, 1);

	c = (c - 0.5) * adjust.y + 0.5 + adjust.x;
	// Saturation, hue and colour temperature as one matrix (greys stay grey
	// through the first two).
	c = float3(dot(yuvRow0.xyz, c), dot(yuvRow1.xyz, c), dot(yuvRow2.xyz, c));
	c = pow(saturate(c), adjust.w);
	c = Look(c, i.uv, i.pos.xy);
	// An HDR10 picture saved as an ordinary image file.
	if(adjust.z > 0.5)
		c = HdrToSdr(c, dir.w);
	return float4(c, 1);
}

// ---- how much a picture differs from the one before (frame generation that
// follows the game's own cadence: see Renderer::IssueMeasure)

// The luma plane averaged over 8 x 8 pixels. tex0: luma, srcSize: its size,
// dstSize: the size of this target (an eighth of it).
float4 PSLumaReduce(VSOut i) : SV_Target
{
	// Sixteen fetches, each in the middle of 2 x 2 pixels: the plain average of
	// the 64 pixels of the cell.
	float2 origin = floor(i.uv * dstSize.xy) * 8.0;
	float sum = 0;
	for(int y = 0; y < 4; y++)
	{
		for(int x = 0; x < 4; x++)
			sum += tex0.SampleLevel(sampLinear, (origin + float2(x, y) * 2.0 + 1.0) * srcSize.zw, 0).r;
	}
	return float4(sum / 16.0, 0, 0, 1);
}

// tex0, tex1: the planes of an HDR10 picture (srcSize: its size; yuvOffset and
// yuvRow*: its conversion to PQ R'G'B'); dstSize: a coarse grid laid over it.
// For each cell, the brightest of 8 x 8 points spread over it: the largest of
// R, G and B in BT.709, in SDR whites (extra.y: the light of SDR white, in nits).
// Each point is one chroma sample with the 2 x 2 pixels it was made from (their
// average: one bilinear fetch where the four meet). One pixel alone would not
// do: where a sharp edge of text meets the softer colour, R, G or B overshoot,
// which an SDR picture clips but which PQ turns into hundreds of nits.
float4 PSPeak(VSOut i) : SV_Target
{
	float2 cell = floor(i.uv * dstSize.xy);
	float2 chromaSize = srcSize.xy * 0.5;
	float peak = 0;
	[unroll] for(int y = 0; y < 8; y++)
	{
		[unroll] for(int x = 0; x < 8; x++)
		{
			float2 uv = (cell + (float2(x, y) + 0.5) / 8.0) * dstSize.zw;
			float2 chromaUv = (floor(uv * chromaSize) + 0.5) / chromaSize;
			float3 yuv = float3(tex0.SampleLevel(sampLinear, chromaUv, 0).r, tex1.SampleLevel(sampPoint, chromaUv, 0).rg) - yuvOffset.xyz;
			float3 pq = float3(dot(yuvRow0.xyz, yuv), dot(yuvRow1.xyz, yuv), dot(yuvRow2.xyz, yuv));
			float3 c = HdrToLinear709(pq, extra.y);
			peak = max(peak, max(c.r, max(c.g, c.b)));
		}
	}
	return float4(peak, 0, 0, 1);
}

// tex0, tex1: two reduced lumas of the same size (srcSize); dstSize: the size of
// this target, a coarse grid laid over them. For each cell of that grid, over
// the reduced pixels it covers: x the mean of the squared differences, y the
// largest difference (both in steps of an 8-bit picture), z how many pixels.
float4 PSLumaChange(VSOut i) : SV_Target
{
	float2 cell = floor(i.uv * dstSize.xy);
	float2 first = floor(cell * srcSize.xy * dstSize.zw);
	float2 last = floor((cell + 1.0) * srcSize.xy * dstSize.zw);
	float sum = 0, largest = 0, count = 0;
	[loop] for(int y = 0; y < 40; y++)
	{
		if(first.y + y >= last.y)
			break;
		[loop] for(int x = 0; x < 40; x++)
		{
			if(first.x + x >= last.x)
				break;
			float2 uv = (first + float2(x, y) + 0.5) * srcSize.zw;
			float d = abs(tex0.SampleLevel(sampPoint, uv, 0).r - tex1.SampleLevel(sampPoint, uv, 0).r) * 255.0;
			sum += d * d;
			largest = max(largest, d);
			count += 1.0;
		}
	}
	return float4(count > 0.0 ? sum / count : 0.0, largest, count, 1);
}
