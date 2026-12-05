cbuffer FrameGenParams : register(b0)
{
	float4 fieldSize; // xy: size of the motion field in texels, zw: 1 / size
	float4 outSize;   // same for the picture produced
	float4 args;      // x: t, y: 1 - t, z: reach of the search (field texels), w: leftover that tells a change of scene
	float4 args2;     // x: 1 when the motion of the interval before is known, y: debug view, z: lonely, w: zeroCost
	float4 args3;     // x: agreeLow, y: agreeHigh, z: cubic, w: edgeLow
	float4 args4;     // x: edgeHigh, yzw: unused (same layout as FrameGenerator::Constants)
};

Texture2D texFlow : register(t0);     // motion of the current picture towards the previous one, in field texels
Texture2D texFlowPrev : register(t1); // the same, one interval earlier
Texture2D texLumaCur : register(t2);
Texture2D texLumaPrev : register(t3);
Texture2D texPrev : register(t4);     // the previous picture as shown
Texture2D texCur : register(t5);      // the current one
Texture2D texVectors : register(t6);  // motion of the in-between picture (xy), difference (z), side (w)
Texture2D texChange : register(t7);   // its smallest mip: mean leftover difference of the estimate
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

static const float kBig = 1.0e3;

bool Inside(float2 uv)
{
	return all(uv >= 0.0) && all(uv <= 1.0);
}

float2 FlowAt(float2 uv)
{
	return texFlow.SampleLevel(sampLinear, uv, 0).xy;
}

float2 FlowPrevAt(float2 uv)
{
	return texFlowPrev.SampleLevel(sampLinear, uv, 0).xy;
}

// How far two motions are from each other: 0 the same, 1 unrelated. Half a
// texel is nothing; what counts as far grows with the motions themselves.
float Apart(float2 a, float2 b)
{
	float d = length(a - b);
	return saturate((d - 0.5) / (0.75 + 0.25 * max(length(a), length(b))));
}

// How badly a motion explains the two pictures at this instant: the previous
// one read t of the way back along it and the current one (1 - t) of the way
// forward must show the same thing, here and just around.
float Mismatch(float2 uv, float2 f)
{
	float2 d = f * fieldSize.zw;
	float2 pa = uv + args.x * d;
	float2 pb = uv - args.y * d;
	float2 o = fieldSize.zw * 1.5;
	float e = abs(texLumaPrev.SampleLevel(sampLinear, pa, 0).r - texLumaCur.SampleLevel(sampLinear, pb, 0).r) * 2.0;
	e += abs(texLumaPrev.SampleLevel(sampLinear, pa + float2(o.x, 0), 0).r - texLumaCur.SampleLevel(sampLinear, pb + float2(o.x, 0), 0).r);
	e += abs(texLumaPrev.SampleLevel(sampLinear, pa - float2(o.x, 0), 0).r - texLumaCur.SampleLevel(sampLinear, pb - float2(o.x, 0), 0).r);
	e += abs(texLumaPrev.SampleLevel(sampLinear, pa + float2(0, o.y), 0).r - texLumaCur.SampleLevel(sampLinear, pb + float2(0, o.y), 0).r);
	e += abs(texLumaPrev.SampleLevel(sampLinear, pa - float2(0, o.y), 0).r - texLumaCur.SampleLevel(sampLinear, pb - float2(0, o.y), 0).r);
	return e / 6.0;
}

// A motion tried for a pixel of the in-between picture.
// x: what it costs (the lowest wins), y: difference between the two pictures
// along it, z: -1 when only the previous picture has this place, +1 when only
// the current one has, 0 when both do.
float3 Judge(float2 uv, float2 f)
{
	float2 d = f * fieldSize.zw;
	float2 pa = uv + args.x * d;
	float2 pb = uv - args.y * d;
	bool inA = Inside(pa);
	bool inB = Inside(pb);
	if(!inA && !inB)
		return float3(kBig, 1.0, 0.0);
	// Does the picture, at the place read, move the way this motion says?
	float apartB = inB ? Apart(FlowAt(pb), f) : 1.0;
	float apartA = (inA && args2.x > 0.5) ? Apart(FlowPrevAt(pa), f) : 1.0;
	// What comes into the picture or leaves it exists in one of the two only.
	if(!inA)
		return float3(0.02 + 0.2 * apartB, 0.0, 1.0);
	if(!inB)
		return float3(0.02 + 0.2 * apartA, 0.0, -1.0);
	float m = Mismatch(uv, f);
	return float3(m + args2.z * min(apartA, apartB), m, 0.0);
}

// "Nothing moves here": what a fixed overlay needs, whatever goes on behind it.
float3 JudgeZero(float2 uv)
{
	float m = Mismatch(uv, float2(0.0, 0.0));
	return float3(m + args2.w, m, 0.0);
}

#define TRY(candidate) { float2 c_ = (candidate); float3 j_ = Judge(i.uv, c_); if(j_.x < best.x) { best = j_; bestF = c_; } }

// First choice of a motion for every texel of the field, at instant t.
float4 PSVectors(VSOut i) : SV_Target
{
	float t = args.x;
	float u = args.y;
	float2 px = fieldSize.zw;
	float3 best = JudgeZero(i.uv);
	float2 bestF = float2(0.0, 0.0);

	// What the current picture shows here, then what it shows where this place
	// will be once the instant has passed (the motion is known on the current
	// picture's grid, not on this one's).
	float2 f0 = FlowAt(i.uv);
	TRY(f0);
	float2 f1 = FlowAt(i.uv - u * f0 * px);
	TRY(f1);
	float2 f2 = FlowAt(i.uv - u * f1 * px);
	TRY(f2);
	if(args2.x > 0.5)
	{
		// The same from the previous picture, whose content keeps moving as it did.
		float2 g0 = FlowPrevAt(i.uv);
		TRY(g0);
		float2 g1 = FlowPrevAt(i.uv + t * g0 * px);
		TRY(g1);
	}
	// The motions found around: next to the border of a moving object, the right
	// one is the motion of the other side.
	float2 r = px * args.z;
	TRY(FlowAt(i.uv + float2(r.x, 0)));
	TRY(FlowAt(i.uv - float2(r.x, 0)));
	TRY(FlowAt(i.uv + float2(0, r.y)));
	TRY(FlowAt(i.uv - float2(0, r.y)));
	TRY(FlowAt(i.uv + float2(r.x, r.y) * 0.7));
	TRY(FlowAt(i.uv + float2(-r.x, r.y) * 0.7));
	TRY(FlowAt(i.uv + float2(r.x, -r.y) * 0.7));
	TRY(FlowAt(i.uv - float2(r.x, r.y) * 0.7));
	TRY(FlowAt(i.uv + float2(r.x, 0) * 3.0));
	TRY(FlowAt(i.uv - float2(r.x, 0) * 3.0));
	TRY(FlowAt(i.uv + float2(0, r.y) * 3.0));
	TRY(FlowAt(i.uv - float2(0, r.y) * 3.0));
	return float4(bestF, best.y, best.z);
}

// tex: the first choice. Each texel tries what its neighbours chose: a good
// motion spreads into the holes left by the first pass, a stray one goes.
float4 PSPropagate(VSOut i) : SV_Target
{
	float2 px = fieldSize.zw;
	float4 own = texVectors.SampleLevel(sampPoint, i.uv, 0);
	float3 best;
	if(own.x == 0.0 && own.y == 0.0)
		best = JudgeZero(i.uv);
	else
		best = Judge(i.uv, own.xy);
	float2 bestF = own.xy;
	for(int y = -1; y <= 1; y++)
	{
		for(int x = -1; x <= 1; x++)
		{
			if(x == 0 && y == 0)
				continue;
			float2 c = texVectors.SampleLevel(sampPoint, i.uv + float2(x, y) * 2.0 * px, 0).xy;
			float3 j;
			if(c.x == 0.0 && c.y == 0.0)
				j = JudgeZero(i.uv);
			else
				j = Judge(i.uv, c);
			// (a neighbour's choice must be clearly better to replace one's own)
			j.x += 0.002;
			if(j.x < best.x)
			{
				best = j;
				bestF = c;
			}
		}
	}
	return float4(bestF, best.y, best.z);
}

// Catmull-Rom reading of a picture: nine bilinear fetches. A place that falls
// exactly on a texel returns that texel untouched.
float3 Cubic(Texture2D tex, float2 uv)
{
	float2 pos = uv * outSize.xy;
	float2 c = floor(pos - 0.5) + 0.5;
	float2 f = pos - c;
	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	float2 w3 = f * f * (-0.5 + 0.5 * f);
	float2 w12 = w1 + w2;
	float2 t0 = (c - 1.0) * outSize.zw;
	float2 t3 = (c + 2.0) * outSize.zw;
	float2 t12 = (c + w2 / w12) * outSize.zw;
	float3 r = tex.SampleLevel(sampLinear, float2(t0.x, t0.y), 0).rgb * (w0.x * w0.y);
	r += tex.SampleLevel(sampLinear, float2(t12.x, t0.y), 0).rgb * (w12.x * w0.y);
	r += tex.SampleLevel(sampLinear, float2(t3.x, t0.y), 0).rgb * (w3.x * w0.y);
	r += tex.SampleLevel(sampLinear, float2(t0.x, t12.y), 0).rgb * (w0.x * w12.y);
	r += tex.SampleLevel(sampLinear, float2(t12.x, t12.y), 0).rgb * (w12.x * w12.y);
	r += tex.SampleLevel(sampLinear, float2(t3.x, t12.y), 0).rgb * (w3.x * w12.y);
	r += tex.SampleLevel(sampLinear, float2(t0.x, t3.y), 0).rgb * (w0.x * w3.y);
	r += tex.SampleLevel(sampLinear, float2(t12.x, t3.y), 0).rgb * (w12.x * w3.y);
	r += tex.SampleLevel(sampLinear, float2(t3.x, t3.y), 0).rgb * (w3.x * w3.y);
	// (a cubic filter overshoots next to a hard edge: never beyond what is there)
	float3 near = tex.SampleLevel(sampLinear, uv, 0).rgb;
	float3 lo = min(near, min(tex.SampleLevel(sampPoint, (c) * outSize.zw, 0).rgb, tex.SampleLevel(sampPoint, (c + 1.0) * outSize.zw, 0).rgb));
	float3 hi = max(near, max(tex.SampleLevel(sampPoint, (c) * outSize.zw, 0).rgb, tex.SampleLevel(sampPoint, (c + 1.0) * outSize.zw, 0).rgb));
	lo = min(lo, min(tex.SampleLevel(sampPoint, (c + float2(1.0, 0.0)) * outSize.zw, 0).rgb, tex.SampleLevel(sampPoint, (c + float2(0.0, 1.0)) * outSize.zw, 0).rgb));
	hi = max(hi, max(tex.SampleLevel(sampPoint, (c + float2(1.0, 0.0)) * outSize.zw, 0).rgb, tex.SampleLevel(sampPoint, (c + float2(0.0, 1.0)) * outSize.zw, 0).rgb));
	return clamp(r, lo, hi);
}

float3 Read(Texture2D tex, float2 uv)
{
	if(args3.z > 0.5)
		return Cubic(tex, uv);
	return tex.SampleLevel(sampLinear, uv, 0).rgb;
}

float3 Hue(float2 v, float full)
{
	float speed = saturate(length(v) / full);
	float angle = atan2(v.y, v.x) / 6.2831853 + 0.5;
	float3 rgb = saturate(abs(frac(angle + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
	return rgb * speed;
}

// The in-between picture itself.
float4 PSCompose(VSOut i) : SV_Target
{
	float t = args.x;
	float u = args.y;

	// Two pictures that have nothing in common: no in-between, the nearer one.
	float left = texChange.SampleLevel(sampPoint, float2(0.5, 0.5), 16.0).r;
	if(left > args.w)
	{
		if(t < 0.5)
			return float4(texPrev.SampleLevel(sampPoint, i.uv, 0).rgb, 1.0);
		return float4(texCur.SampleLevel(sampPoint, i.uv, 0).rgb, 1.0);
	}

	// The motion of this pixel, from the four vectors of the field around it:
	// their smooth mean where they agree, the one that explains this very pixel
	// best where they do not (the border of something that moves).
	float2 pos = i.uv * fieldSize.xy - 0.5;
	float2 base = floor(pos);
	float2 fr = pos - base;
	float4 pick = float4(0.0, 0.0, 0.0, 0.0);
	float pickCost = kBig;
	float2 mean = float2(0.0, 0.0);
	float meanSide = 0.0;
	float2 lo = float2(kBig, kBig);
	float2 hi = float2(-kBig, -kBig);
	for(int c = 0; c < 4; c++)
	{
		float2 corner = float2(c & 1, c >> 1);
		float4 v = texVectors.Load(int3(clamp(base + corner, float2(0.0, 0.0), fieldSize.xy - 1.0), 0));
		float w = (corner.x > 0.5 ? fr.x : 1.0 - fr.x) * (corner.y > 0.5 ? fr.y : 1.0 - fr.y);
		mean += v.xy * w;
		meanSide += v.w * w;
		lo = min(lo, v.xy);
		hi = max(hi, v.xy);
		float2 d = v.xy * fieldSize.zw;
		float cost = (1.0 - w) * 0.03;
		if(v.w == 0.0)
		{
			float3 a = texPrev.SampleLevel(sampLinear, i.uv + t * d, 0).rgb;
			float3 b = texCur.SampleLevel(sampLinear, i.uv - u * d, 0).rgb;
			cost += dot(abs(a - b), float3(1.0, 1.0, 1.0)) / 3.0;
		}
		else
			cost += 0.05;
		if(cost < pickCost)
		{
			pickCost = cost;
			pick = v;
		}
	}
	float edge = smoothstep(args3.w, args4.x, max(hi.x - lo.x, hi.y - lo.y));
	float2 f = lerp(mean, pick.xy, edge);

	float2 d = f * fieldSize.zw;
	float2 ua = i.uv + t * d;
	float2 ub = i.uv - u * d;
	bool inA = Inside(ua);
	bool inB = Inside(ub);
	float3 a = Read(texPrev, ua);
	float3 b = Read(texCur, ub);
	float e = dot(abs(a - b), float3(1.0, 1.0, 1.0)) / 3.0;
	// 1: both readings show the same thing, the time alone mixes them.
	float agree = 1.0 - smoothstep(args3.x, args3.y, e);
	// Where they differ: the picture whose own motion, at the place read, is the
	// motion followed is the one that shows what belongs here.
	float okB = inB ? 1.0 - Apart(FlowAt(ub), f) : 0.0;
	float okA = inA ? (args2.x > 0.5 ? 1.0 - Apart(FlowPrevAt(ua), f) : 0.5) : 0.0;
	float wa = inA ? u * lerp(okA + 0.02, 1.0, agree) : 0.0;
	float wb = inB ? t * lerp(okB + 0.02, 1.0, agree) : 0.0;
	float3 color;
	if(wa + wb < 1.0e-5)
		color = t < 0.5 ? a : b;
	else
		color = (a * wa + b * wb) / (wa + wb);

	// Neither can be believed and they differ: the plain mix of the two pictures,
	// which blurs but invents nothing.
	float lost = (1.0 - agree) * (1.0 - max(okA, okB));
	float3 plain = lerp(texPrev.SampleLevel(sampLinear, i.uv, 0).rgb, texCur.SampleLevel(sampLinear, i.uv, 0).rgb, t);
	color = lerp(color, plain, lost);

	if(args2.y > 1.5)
	{
		// where each pixel comes from
		float total = max(wa + wb, 1.0e-5);
		float3 from = float3(wa / total * (1.0 - agree), agree, wb / total * (1.0 - agree));
		return float4(lerp(from, float3(1.0, 1.0, 1.0), lost), 1.0);
	}
	if(args2.y > 0.5)
		return float4(Hue(f, 16.0), 1.0);
	return float4(saturate(color), 1.0);
}
