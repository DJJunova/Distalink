cbuffer MotionParams : register(b0)
{
	float4 size0; // xy: size in texels of the level being read, zw: 1 / size
	float4 size1; // same for the render target
	float4 args;
	float4 args2;
};

Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
Texture2D tex3 : register(t3);
SamplerState sampLinear : register(s0);
SamplerState sampPoint : register(s1);

struct VSOut
{
	float4 pos : SV_Position;
	float2 uv : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID)
{
	VSOut o;
	o.uv = float2((id << 1) & 2, id & 2);
	o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
	return o;
}

// tex0: the picture.
float4 PSLuma(VSOut i) : SV_Target
{
	float3 c = tex0.SampleLevel(sampLinear, i.uv, 0).rgb;
	return float4(dot(c, float3(0.2126, 0.7152, 0.0722)), 0, 0, 1);
}

// tex0: luma of the level above (twice the size). Four bilinear fetches make
// the separable [1 3 3 1] / 8 filter.
float4 PSDown(VSOut i) : SV_Target
{
	float2 o = size0.zw * 0.75;
	float s = tex0.SampleLevel(sampLinear, i.uv + float2(-o.x, -o.y), 0).r
			+ tex0.SampleLevel(sampLinear, i.uv + float2(o.x, -o.y), 0).r
			+ tex0.SampleLevel(sampLinear, i.uv + float2(-o.x, o.y), 0).r
			+ tex0.SampleLevel(sampLinear, i.uv + float2(o.x, o.y), 0).r;
	return float4(s * 0.25, 0, 0, 1);
}

// tex0: luma. [1 2 1] x [1 2 1] / 16 with four bilinear fetches.
float4 PSSoften(VSOut i) : SV_Target
{
	float2 o = size0.zw * 0.5;
	float s = tex0.SampleLevel(sampLinear, i.uv + float2(-o.x, -o.y), 0).r
			+ tex0.SampleLevel(sampLinear, i.uv + float2(o.x, -o.y), 0).r
			+ tex0.SampleLevel(sampLinear, i.uv + float2(-o.x, o.y), 0).r
			+ tex0.SampleLevel(sampLinear, i.uv + float2(o.x, o.y), 0).r;
	return float4(s * 0.25, 0, 0, 1);
}

float Luma(float2 uv, float x, float y)
{
	return tex0.SampleLevel(sampPoint, uv + float2(x, y) * size0.zw, 0).r;
}

// tex0: luma. Scharr derivatives, per texel.
float4 PSGradient(VSOut i) : SV_Target
{
	float a = Luma(i.uv, -1, -1), b = Luma(i.uv, 0, -1), c = Luma(i.uv, 1, -1);
	float d = Luma(i.uv, -1, 0), e = Luma(i.uv, 1, 0);
	float f = Luma(i.uv, -1, 1), g = Luma(i.uv, 0, 1), h = Luma(i.uv, 1, 1);
	float ix = (3.0 * (c - a) + 10.0 * (e - d) + 3.0 * (h - f)) / 32.0;
	float iy = (3.0 * (f - a) + 10.0 * (g - b) + 3.0 * (h - c)) / 32.0;
	return float4(ix, iy, 0, 1);
}

// tex0: gradient. Structure tensor, horizontal half of its 5x5 window.
float4 PSTensor(VSOut i) : SV_Target
{
	static const float w[5] = { 0.0625, 0.25, 0.375, 0.25, 0.0625 };
	float3 sum = 0;
	for(int k = -2; k <= 2; k++)
	{
		float2 g = tex0.SampleLevel(sampPoint, i.uv + float2(k * size0.z, 0), 0).xy;
		sum += w[k + 2] * float3(g.x * g.x, g.x * g.y, g.y * g.y);
	}
	return float4(sum, 1);
}

// [1 4 6 4 1] / 16 along one axis with three bilinear fetches.
float4 Blur5(Texture2D tex, float2 uv, float2 step)
{
	return tex.SampleLevel(sampLinear, uv, 0) * 0.375
			+ (tex.SampleLevel(sampLinear, uv + step * 1.2, 0) + tex.SampleLevel(sampLinear, uv - step * 1.2, 0)) * 0.3125;
}

float4 PSBlurH(VSOut i) : SV_Target
{
	return Blur5(tex0, i.uv, float2(size0.z, 0));
}

float4 PSBlurV(VSOut i) : SV_Target
{
	return Blur5(tex0, i.uv, float2(0, size0.w));
}


// tex0: luma of this picture, tex1: its gradient, tex2: luma of the previous
// picture, tex3: the motion found so far (args.xy converts it to this level's pixels).
float4 PSProducts(VSOut i) : SV_Target
{
	float2 f = tex3.SampleLevel(sampLinear, i.uv, 0).xy * args.xy;
	float2 puv = i.uv + f * size0.zw;
	float cur = tex0.SampleLevel(sampPoint, i.uv, 0).r;
	float prev = tex2.SampleLevel(sampLinear, puv, 0).r;
	float2 g = tex1.SampleLevel(sampPoint, i.uv, 0).xy;
	float inside = (puv.x >= 0.0 && puv.x <= 1.0 && puv.y >= 0.0 && puv.y <= 1.0) ? 1.0 : 0.0;
	float it = clamp(prev - cur, -args.z, args.z) * inside;
	return float4(g * it, abs(it), inside);
}

// Catmull-Rom reading of a one-channel texture with nine bilinear fetches.
float SampleCubic(Texture2D tex, float2 uv)
{
	float2 samplePos = uv * size0.xy;
	float2 texPos1 = floor(samplePos - 0.5) + 0.5;
	float2 f = samplePos - texPos1;
	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	float2 w3 = f * f * (-0.5 + 0.5 * f);
	float2 w12 = w1 + w2;
	float2 p0 = (texPos1 - 1.0) * size0.zw;
	float2 p3 = (texPos1 + 2.0) * size0.zw;
	float2 p12 = (texPos1 + w2 / w12) * size0.zw;
	float result = 0.0;
	result += tex.SampleLevel(sampLinear, float2(p0.x, p0.y), 0).r * w0.x * w0.y;
	result += tex.SampleLevel(sampLinear, float2(p12.x, p0.y), 0).r * w12.x * w0.y;
	result += tex.SampleLevel(sampLinear, float2(p3.x, p0.y), 0).r * w3.x * w0.y;
	result += tex.SampleLevel(sampLinear, float2(p0.x, p12.y), 0).r * w0.x * w12.y;
	result += tex.SampleLevel(sampLinear, float2(p12.x, p12.y), 0).r * w12.x * w12.y;
	result += tex.SampleLevel(sampLinear, float2(p3.x, p12.y), 0).r * w3.x * w12.y;
	result += tex.SampleLevel(sampLinear, float2(p0.x, p3.y), 0).r * w0.x * w3.y;
	result += tex.SampleLevel(sampLinear, float2(p12.x, p3.y), 0).r * w12.x * w3.y;
	result += tex.SampleLevel(sampLinear, float2(p3.x, p3.y), 0).r * w3.x * w3.y;
	return result;
}

// Same as PSProducts, reading the previous picture with the cubic filter.
float4 PSProductsCubic(VSOut i) : SV_Target
{
	float2 f = tex3.SampleLevel(sampLinear, i.uv, 0).xy * args.xy;
	float2 puv = i.uv + f * size0.zw;
	float cur = tex0.SampleLevel(sampPoint, i.uv, 0).r;
	float prev = SampleCubic(tex2, puv);
	float2 g = tex1.SampleLevel(sampPoint, i.uv, 0).xy;
	float inside = (puv.x >= 0.0 && puv.x <= 1.0 && puv.y >= 0.0 && puv.y <= 1.0) ? 1.0 : 0.0;
	float it = clamp(prev - cur, -args.z, args.z) * inside;
	return float4(g * it, abs(it), inside);
}

// tex0: products blurred horizontally, tex1: structure tensor, tex3: the
// motion found so far. args.z: regularisation, args.w: largest step.
float4 PSSolve(VSOut i) : SV_Target
{
	float4 b = Blur5(tex0, i.uv, float2(0, size0.w));
	float3 t = tex1.SampleLevel(sampPoint, i.uv, 0).xyz;
	float2 f = tex3.SampleLevel(sampLinear, i.uv, 0).xy * args.xy;
	// The tensor's three terms are each rounded to 16 bits: along a sharp oblique
	// edge the cross term can come out a little larger than the other two allow,
	// and the system is then indefinite (the step points anywhere, or is infinite).
	// It is brought back within what they allow, which changes nothing elsewhere.
	float most = sqrt(max(t.x * t.z, 0.0));
	t.y = clamp(t.y, -most, most);
	float a = t.x + args.z;
	float c = t.z + args.z;
	float det = a * c - t.y * t.y;
	// (no regularisation and no texture: nothing to solve, the motion so far is kept)
	float2 d = float2(0.0, 0.0);
	if(det > 1.0e-20)
		d = -float2(c * b.x - t.y * b.y, a * b.y - t.y * b.x) / det;
	float len = length(d);
	if(len > args.w)
		d *= args.w / len;
	return float4(f + d, b.z, 1);
}

#define SORT2(a, b) { float2 lo = min(a, b); b = max(a, b); a = lo; }

// tex0: motion. Median of the 3x3 neighbourhood, per component: removes
// isolated wrong vectors and keeps the borders of moving objects sharp.
float4 PSMedian(VSOut i) : SV_Target
{
	float4 centre = tex0.SampleLevel(sampPoint, i.uv, 0);
	float2 v[9];
	for(int y = -1; y <= 1; y++)
		for(int x = -1; x <= 1; x++)
			v[(y + 1) * 3 + x + 1] = tex0.SampleLevel(sampPoint, i.uv + float2(x, y) * size0.zw, 0).xy;
	SORT2(v[1], v[2]) SORT2(v[4], v[5]) SORT2(v[7], v[8])
	SORT2(v[0], v[1]) SORT2(v[3], v[4]) SORT2(v[6], v[7])
	SORT2(v[1], v[2]) SORT2(v[4], v[5]) SORT2(v[7], v[8])
	SORT2(v[0], v[3]) SORT2(v[5], v[8]) SORT2(v[4], v[7])
	SORT2(v[3], v[6]) SORT2(v[1], v[4]) SORT2(v[2], v[5])
	SORT2(v[4], v[7]) SORT2(v[4], v[2]) SORT2(v[6], v[4])
	SORT2(v[4], v[2])
	return float4(v[4], centre.z, 1);
}

// How far a pixel's motion can be trusted.
// tex0: luma of this picture, tex1: structure tensor, tex2: luma of the
// previous picture, tex3: motion. args.x: eigenvalue that makes a pixel half
// sure, args.y: leftover difference that halves the confidence.
// Returns (motion * confidence, confidence, leftover difference).
float4 PSConfidence(VSOut i) : SV_Target
{
	float2 f = tex3.SampleLevel(sampPoint, i.uv, 0).xy;
	float3 t = tex1.SampleLevel(sampPoint, i.uv, 0).xyz;
	// The smaller eigenvalue: how well the least constrained direction is seen.
	float mean = 0.5 * (t.x + t.z);
	float diff = 0.5 * (t.x - t.z);
	float least = max(mean - sqrt(diff * diff + t.y * t.y), 0.0);
	float sure = least / (least + args.x);

	static const float2 taps[5] = { float2(0, 0), float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1) };
	float2 shift = f * size0.zw;
	float left = 0.0;
	for(int k = 0; k < 5; k++)
	{
		float2 uv = i.uv + taps[k] * size0.zw;
		left += abs(tex2.SampleLevel(sampLinear, uv + shift, 0).r - tex0.SampleLevel(sampPoint, uv, 0).r);
	}
	left *= 0.2;
	// Squared: a pixel that is only half sure must weigh little against sure ones.
	float c = sure * sure / (1.0 + (left * left) / (args.y * args.y));
	return float4(f * c, c, left);
}

// Gives the pixels whose motion cannot be seen the motion of the sure ones
// around them, however far they are: each mip of PSConfidence is the average
// over a larger block, and adding them all lets the nearest sure pixels win.
// tex1: PSConfidence with its mip chain, tex3: motion. args.x: weight of the
// pixel's own motion (used when nothing at all is sure), args.y: last mip,
// args.z: weight of each mip relative to the one before.
float4 PSSpread(VSOut i) : SV_Target
{
	float4 own = tex1.SampleLevel(sampPoint, i.uv, 0);
	float2 f = tex3.SampleLevel(sampPoint, i.uv, 0).xy;
	float3 around = 0.0;
	float weight = 1.0;
	for(int m = 0; m < 12; m++)
	{
		if(float(m) > args.y)
			break;
		around += weight * tex1.SampleLevel(sampLinear, i.uv, float(m)).xyz;
		weight *= args.z;
	}
	float2 filled = (around.xy + args.x * f) / (around.z + args.x);
	return float4(lerp(filled, f, saturate(own.z * 4.0)), own.w, own.z);
}

// Averages the motion with that of neighbours of similar brightness: less
// noise inside an object, no mixing across its border. tex0: luma, tex1:
// PSConfidence, tex3: motion. args.x: spacing of the 5x5 taps in texels,
// args.y: luma difference at which a neighbour counts half.
float4 PSSmooth(VSOut i) : SV_Target
{
	static const float k[5] = { 0.0625, 0.25, 0.375, 0.25, 0.0625 };
	float centre = tex0.SampleLevel(sampPoint, i.uv, 0).r;
	float4 own = tex3.SampleLevel(sampPoint, i.uv, 0);
	float2 sum = 0.0;
	float total = 0.0;
	for(int y = -2; y <= 2; y++)
	{
		for(int x = -2; x <= 2; x++)
		{
			float2 uv = i.uv + float2(x, y) * args.x * size0.zw;
			float d = (tex0.SampleLevel(sampPoint, uv, 0).r - centre) / args.y;
			float sure = tex1.SampleLevel(sampPoint, uv, 0).z;
			float w = k[x + 2] * k[y + 2] * (sure + 0.05) / (1.0 + d * d);
			sum += w * tex3.SampleLevel(sampPoint, uv, 0).xy;
			total += w;
		}
	}
	return float4(sum / total, own.z, own.w);
}

// tex0: motion with the leftover difference in z.
float4 PSResidual(VSOut i) : SV_Target
{
	return float4(tex0.SampleLevel(sampPoint, i.uv, 0).z, 0, 0, 1);
}

// tex0: luma of this picture, tex2: luma of the previous one, tex3: motion.
// args.xy: by how much the motion must beat "nothing moved" to be kept,
// args.zw: lengths between which a vector is kept when the comparison cannot
// tell, args2.xy: by how much "nothing moved" must win for the vector to be dropped.
float4 PSSettle(VSOut i) : SV_Target
{
	float4 flow = tex3.SampleLevel(sampPoint, i.uv, 0);
	float2 f = flow.xy;
	float2 shift = f * size0.zw;
	float moved = 0.0;
	float still = 0.0;
	for(int y = -1; y <= 1; y++)
	{
		for(int x = -1; x <= 1; x++)
		{
			float2 uv = i.uv + float2(x, y) * size0.zw;
			float cur = tex0.SampleLevel(sampPoint, uv, 0).r;
			still += abs(tex2.SampleLevel(sampPoint, uv, 0).r - cur);
			moved += abs(tex2.SampleLevel(sampLinear, uv + shift, 0).r - cur);
		}
	}
	float gain = (still - moved) / 9.0;
	float keep = max(smoothstep(args.x, args.y, gain), smoothstep(args.z, args.w, length(f)));
	keep *= 1.0 - smoothstep(args2.x, args2.y, -gain);
	return float4(f * keep, moved / 9.0, keep);
}

// How far the accumulated picture can be shown here, before any smoothing.
// tex3: settled motion (z: leftover difference, w: 1 where it moves).
// args.xy: leftover differences between which the trust fades.
float4 PSTrustRaw(VSOut i) : SV_Target
{
	float4 flow = tex3.SampleLevel(sampPoint, i.uv, 0);
	float trust = flow.w * (1.0 - smoothstep(args.x, args.y, flow.z));
	return float4(trust, 0, 0, 1);
}

// tex0: PSTrustRaw blurred horizontally, tex1: the previous frame's trust,
// tex2: leftover difference (its smallest mip is the mean over the picture).
// args.x: largest fall per frame, args.y: largest rise, args.z: the difference
// that means "another scene".
float4 PSTrust(VSOut i) : SV_Target
{
	if(tex2.SampleLevel(sampPoint, float2(0.5, 0.5), 16.0).r > args.z)
		return float4(0, 0, 0, 1); // nothing accumulated so far belongs to this scene
	float now = Blur5(tex0, i.uv, float2(0, size0.w)).r;
	float before = tex1.SampleLevel(sampPoint, i.uv, 0).r;
	return float4(clamp(now, before - args.x, before + args.y), 0, 0, 1);
}

float4 PSGrey(VSOut i) : SV_Target
{
	float v = tex0.SampleLevel(sampLinear, i.uv, 0).r;
	return float4(v, v, v, 1);
}

// tex1: leftover difference (its smallest mip is the mean over the picture),
// tex3: settled motion. args.xy: to pixels of the full picture, args.z: the
// difference that means "another scene".
float4 PSMotion(VSOut i) : SV_Target
{
	float2 f = tex3.SampleLevel(sampLinear, i.uv, 0).xy * args.xy;
	float left = tex1.SampleLevel(sampPoint, float2(0.5, 0.5), 16.0).r;
	if(left > args.z)
		f = 0.0;
	return float4(f, 0, 1);
}

// tex3: motion of the full picture. args.x: speed shown at full brightness,
// args.yz: motion to subtract first.
float4 PSVisualize(VSOut i) : SV_Target
{
	float2 f = tex3.SampleLevel(sampLinear, i.uv, 0).xy - args.yz;
	float speed = length(f);
	float angle = atan2(f.y, f.x) / 6.28318530718 + 0.5;
	float3 hue = saturate(abs(frac(angle + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
	float level = saturate(speed / max(args.x, 0.001));
	return float4(hue * sqrt(level), 1);
}
