cbuffer MotionParams : register(b0)
{
	float4 size0; // xy: size in texels of the level being read, zw: 1 / size
	float4 size1; // same for the render target
	float4 args;
	float4 args2;
	float4 args3;
};

Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
Texture2D tex3 : register(t3);
// (the search only) What colour this picture and the other one have, apart from how bright they are,
// a little blurred. Two things as bright as each other are told apart by it: a grey leg from grass.
Texture2D texTint : register(t4);
Texture2D texTintOther : register(t5);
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

// tex0: the picture, or the level above. Blue and red as they stand out from the luma.
float4 PSTint(VSOut i) : SV_Target
{
	float2 o = size0.zw * 0.75;
	float3 c = 0.25 * (tex0.SampleLevel(sampLinear, i.uv + float2(-o.x, -o.y), 0).rgb + tex0.SampleLevel(sampLinear, i.uv + float2(o.x, -o.y), 0).rgb
			+ tex0.SampleLevel(sampLinear, i.uv + float2(-o.x, o.y), 0).rgb + tex0.SampleLevel(sampLinear, i.uv + float2(o.x, o.y), 0).rgb);
	if(args.x > 0.5)
		return float4(c.xy, 0, 1);
	float y = dot(c, float3(0.2126, 0.7152, 0.0722));
	return float4(0.5 + 0.5 * float2(c.b - y, c.r - y), 0, 1);
}

// How far the other picture's colour at a place is from this one's here. args3.w: what it weighs.
float TintApart(float2 here, float2 uv)
{
	float2 d = abs(here - texTintOther.SampleLevel(sampLinear, uv, 0).xy);
	return args3.w * (d.x + d.y);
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

// ------------------------------------------------------------------------
// Searching the motion by comparing pieces of the two pictures.
//
// Following the slope of the picture (the passes above) finds a motion only as
// far as one detail of the picture reaches: a thin line on a plain ground, an
// arm, a post that move by several times their own width between two pictures
// are out of its reach on every level of the pyramid. For those, motions are
// *proposed* and the one that brings the two pictures together around the texel
// is kept: the motion of the neighbours (what one texel found spreads to the
// whole of the thing it belongs to), the motion the same place had one picture
// earlier (things mostly go on moving as they did), the motion found the other
// way round, no motion at all, and a few tries further away.

// This picture around a texel, three rows of three (tex0): the motions tried for a texel are
// all compared with the same nine places.
struct Nine
{
	float3 a, b, c;
	float2 tint;
};

Nine Around(float2 uv)
{
	Nine n;
	float2 o = size0.zw;
	n.a = float3(tex0.SampleLevel(sampPoint, uv + float2(-o.x, -o.y), 0).r, tex0.SampleLevel(sampPoint, uv + float2(0, -o.y), 0).r, tex0.SampleLevel(sampPoint, uv + float2(o.x, -o.y), 0).r);
	n.b = float3(tex0.SampleLevel(sampPoint, uv + float2(-o.x, 0), 0).r, tex0.SampleLevel(sampPoint, uv, 0).r, tex0.SampleLevel(sampPoint, uv + float2(o.x, 0), 0).r);
	n.c = float3(tex0.SampleLevel(sampPoint, uv + float2(-o.x, o.y), 0).r, tex0.SampleLevel(sampPoint, uv + float2(0, o.y), 0).r, tex0.SampleLevel(sampPoint, uv + float2(o.x, o.y), 0).r);
	n.tint = texTint.SampleLevel(sampPoint, uv, 0).xy;
	return n;
}

// How badly a motion brings the other picture (tex2) onto this one around a texel: mean
// difference over the nine places. What the other picture has at each of them is a bilinear
// reading; the nine, a texel apart, share the sixteen texels read here in four fetches.
float Cost(Nine here, float2 uv, float2 v)
{
	float2 pos = uv * size0.xy + v; // in texels
	// (outside the other picture there is nothing to compare with: neither a
	// match nor a mismatch, a fixed middling price)
	if(any(pos < 0.0) || any(pos > size0.xy))
		return 0.03;
	float2 base = floor(pos - 0.5);
	float2 f = pos - 0.5 - base;
	float4 tl = tex2.GatherRed(sampPoint, base * size0.zw);
	float4 tr = tex2.GatherRed(sampPoint, (base + float2(2.0, 0.0)) * size0.zw);
	float4 bl = tex2.GatherRed(sampPoint, (base + float2(0.0, 2.0)) * size0.zw);
	float4 br = tex2.GatherRed(sampPoint, (base + 2.0) * size0.zw);
	// (a fetch gives, in this order: bottom left, bottom right, top right, top left)
	float3 r0 = lerp(float3(tl.w, tl.z, tr.w), float3(tl.z, tr.w, tr.z), f.x);
	float3 r1 = lerp(float3(tl.x, tl.y, tr.x), float3(tl.y, tr.x, tr.y), f.x);
	float3 r2 = lerp(float3(bl.w, bl.z, br.w), float3(bl.z, br.w, br.z), f.x);
	float3 r3 = lerp(float3(bl.x, bl.y, br.x), float3(bl.y, br.x, br.y), f.x);
	float3 sum = abs(here.a - lerp(r0, r1, f.y)) + abs(here.b - lerp(r1, r2, f.y)) + abs(here.c - lerp(r2, r3, f.y));
	return dot(sum, float3(1.0, 1.0, 1.0)) / 9.0 + TintApart(here.tint, pos * size0.zw);
}

float Hash(float2 p, float seed)
{
	return frac(sin(dot(p + seed, float2(12.9898, 78.233))) * 43758.5453);
}

// tex0: this picture (size0), tex2: the other one, tex3: the motion so far
// (args.xy: to this level's texels), tex1: a motion known from elsewhere.
// args.z: what tex1 is (0: nothing; 1 / -1: the motion of this very place, as it
// is or reversed; 2 / -2: the motion of the place this texel's point has in the
// other picture, found by following it), args.w: tex1 to this level's texels.
// args2.x: how far the neighbours are looked at (texels), args2.y: how far the
// tries go, args2.w: what a motion must gain, per texel it differs from the
// motion so far, to replace it.
float4 PSSearch(VSOut i) : SV_Target
{
	Nine here = Around(i.uv);
	float2 own = tex3.SampleLevel(sampLinear, i.uv, 0).xy * args.xy;
	float2 bestV = own;
	float best = Cost(here, i.uv, own);
	float2 texel = size0.zw;
#define TRY(candidate) { float2 c_ = (candidate); float cost_ = Cost(here, i.uv, c_) + args2.w * min(length(c_ - own), 8.0); if(cost_ < best) { best = cost_; bestV = c_; } }
	// what the neighbours have: near ones, then further
	static const float2 ring[8] = { float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1), float2(0.7, 0.7), float2(-0.7, 0.7), float2(0.7, -0.7),
		float2(-0.7, -0.7) };
	for(int k = 0; k < 8; k++)
	{
		float reach = k < 4 ? args2.x : args2.x * 3.0;
		TRY(tex3.SampleLevel(sampPoint, i.uv + ring[k] * reach * texel, 0).xy * args.xy);
	}
	// what is known from elsewhere
	float mode = abs(args.z);
	if(mode > 0.5)
	{
		float way = args.z > 0.0 ? 1.0 : -1.0;
		float2 c0 = way * tex1.SampleLevel(sampLinear, i.uv, 0).xy * args.w;
		if(mode > 1.5)
		{
			float2 c1 = way * tex1.SampleLevel(sampLinear, i.uv + c0 * texel, 0).xy * args.w;
			float2 c2 = way * tex1.SampleLevel(sampLinear, i.uv + c1 * texel, 0).xy * args.w;
			TRY(c1);
			TRY(c2);
			// Which points of the other picture land on this texel? Around the place
			// the best motion so far points to, the other picture's own field is
			// looked at, a texel in three: a point there whose motion brings it here
			// is one this texel may be. That is how a thin thing found from the other
			// side (a post, an arm: its motion is that of no neighbour, and nothing
			// around says where to look for it) is found from this side too.
			float2 aim = bestV;
			int span = (int)args3.y;
			for(int sy = -3; sy <= 3; sy++)
			{
				for(int sx = -3; sx <= 3; sx++)
				{
					if(abs(sx) > span || abs(sy) > span)
						continue;
					float2 guess = aim + float2(sx, sy) * 3.0;
					float2 g = way * tex1.SampleLevel(sampPoint, i.uv + guess * texel, 0).xy * args.w;
					float2 off = g - guess;
					if(dot(off, off) < 4.0 && dot(g - aim, g - aim) > 1.0)
						TRY(g);
				}
			}
		}
		else
			TRY(c0);
	}
	// nothing moves
	TRY(float2(0.0, 0.0));
	// every motion within args3.x texels of the best so far (the small levels: a
	// thin thing that moves on its own is found there or never), or a few tries
	// away from it, closer and closer
	float2 middle = bestV;
	int window = (int)args3.x;
	if(window > 0)
	{
		for(int wy = -3; wy <= 3; wy++)
		{
			for(int wx = -3; wx <= 3; wx++)
			{
				// (args3.z texels apart: a thing a few texels wide is still caught, half
				// on it, and the steps of one texel that follow bring the motion onto it)
				if(abs(wx) <= window && abs(wy) <= window && (wx != 0 || wy != 0))
					TRY(middle + float2(wx, wy) * args3.z);
			}
		}
	}
	else
	{
		float2 pixel = i.uv * size0.xy;
		float reachOut = args2.y;
		for(int n = 0; n < 4; n++)
		{
			float angle = Hash(pixel, args2.y + n * 7.31) * 6.2831853;
			float far = reachOut * (0.35 + 0.65 * Hash(pixel.yx, 3.7 + n));
			TRY(bestV + float2(cos(angle), sin(angle)) * far);
			reachOut *= 0.5;
		}
	}
	// and one texel around it
	float2 centre = bestV;
	for(int m = 0; m < 4; m++)
		TRY(centre + ring[m]);
#undef TRY
	return float4(bestV, best, 1.0);
}

// tex0: this picture, tex2: the other one, tex1 and tex3: two motions for each
// texel (tex3 scaled by args.xy). The one that brings the pictures together best
// (tex3 when there is nothing to choose between them).
float4 PSChoose(VSOut i) : SV_Target
{
	float4 a = tex3.SampleLevel(sampPoint, i.uv, 0);
	float4 b = tex1.SampleLevel(sampPoint, i.uv, 0);
	a.xy *= args.xy;
	Nine here = Around(i.uv);
	return Cost(here, i.uv, b.xy) + 0.0005 < Cost(here, i.uv, a.xy) ? b : a;
}

// ------------------------------------------------------------------------
// The two fields against each other.
//
// Both fields are kept as the motion towards the previous picture: a texel of
// the current picture at p shows what the previous picture has at p + f, a
// texel of the previous picture at p what the current one has at p - f
// (args.x: +1 or -1, which of the two this pass is for).

// How far two motions are from each other: 0 the same, 1 unrelated.
float Apart(float2 a, float2 b)
{
	float d = length(a - b);
	return saturate((d - 0.5) / (0.75 + 0.25 * max(length(a), length(b))));
}

// This picture (tex0) at a texel (e) and at the four next to it: right, left, below, above.
struct Five
{
	float e;
	float4 next;
	float2 tint;
};

Five Next(float2 uv)
{
	Five n;
	float2 o = size0.zw;
	n.e = tex0.SampleLevel(sampPoint, uv, 0).r;
	n.next = float4(tex0.SampleLevel(sampPoint, uv + float2(o.x, 0), 0).r, tex0.SampleLevel(sampPoint, uv - float2(o.x, 0), 0).r,
			tex0.SampleLevel(sampPoint, uv + float2(0, o.y), 0).r, tex0.SampleLevel(sampPoint, uv - float2(0, o.y), 0).r);
	n.tint = texTint.SampleLevel(sampPoint, uv, 0).xy;
	return n;
}

// What a motion is worth for a texel. x: how badly the two pictures agree along
// it, here and just around; y: how far the other field, at the place it lands
// on, is from saying the same (1 as well when it lands outside the picture).
// here: this picture there, tex2: the other one, tex1: the other field.
float2 Worth(Five here, float2 uv, float2 f)
{
	float2 land = uv + args.x * f * size0.zw;
	if(any(land < 0.0) || any(land > 1.0))
		return float2(0.0, 1.0);
	float2 o = size0.zw;
	float4 there = float4(tex2.SampleLevel(sampLinear, land + float2(o.x, 0), 0).r, tex2.SampleLevel(sampLinear, land - float2(o.x, 0), 0).r,
			tex2.SampleLevel(sampLinear, land + float2(0, o.y), 0).r, tex2.SampleLevel(sampLinear, land - float2(0, o.y), 0).r);
	float m = abs(here.e - tex2.SampleLevel(sampLinear, land, 0).r) * 2.0 + dot(abs(here.next - there), float4(1.0, 1.0, 1.0, 1.0));
	// (one of the four texels around the place it lands on moves the same way)
	float4 x = tex1.GatherRed(sampPoint, land), y = tex1.GatherGreen(sampPoint, land);
	float apart = min(min(Apart(float2(x.x, y.x), f), Apart(float2(x.y, y.y), f)), min(Apart(float2(x.z, y.z), f), Apart(float2(x.w, y.w), f)));
	return float2(m / 6.0 + TintApart(here.tint, land), apart);
}

// The other field's disagreement alone.
float Worth(float e, float2 uv, float2 f)
{
	float2 land = uv + args.x * f * size0.zw;
	if(any(land < 0.0) || any(land > 1.0))
		return 1.0;
	float4 x = tex1.GatherRed(sampPoint, land), y = tex1.GatherGreen(sampPoint, land);
	return min(min(Apart(float2(x.x, y.x), f), Apart(float2(x.y, y.y), f)), min(Apart(float2(x.z, y.z), f), Apart(float2(x.w, y.w), f)));
}

// tex3: this field. Marks each texel: z the difference left along its motion,
// w how far the other picture is from showing the same point (0: it does).
float4 PSMark(VSOut i) : SV_Target
{
	float2 f = tex3.SampleLevel(sampPoint, i.uv, 0).xy;
	return float4(f, Worth(Next(i.uv), i.uv, f));
}

// tex3: this field, marked. Each texel takes, among its own motion and those of
// texels around it, the one both pictures and the other field agree on; where
// there is none (the other picture does not show this point: something covers
// it there), the motion of the texel around that looks most like it and whose
// own point both pictures do show. That is how what is about to be covered, or
// has just been uncovered, keeps moving with what it belongs to rather than
// with what covers it.
// args.y: weight of the other field's disagreement, args.z: of looking different
// from the texel a motion is taken from, args.w: how far around (texels).
float4 PSAgree(VSOut i) : SV_Target
{
	float4 own = tex3.SampleLevel(sampPoint, i.uv, 0);
	Five here = Next(i.uv);
	float2 texel = size0.zw;
	float2 bestV = own.xy;
	float2 bestWorth = own.zw;
	// What a motion costs: how badly the pictures agree along it (which says little
	// when the other picture does not show the point: two plain places always
	// agree), the other field's disagreement, how different the texel it is taken
	// from looks, and whether that texel's own point is one both pictures show.
	// (its own motion stays unless another is clearly better)
	float best = own.z * (1.0 - 0.75 * own.w) + 1.25 * args.y * own.w - 0.001;
	// (nothing costs less than nothing: a motion that good is the one)
	if(best <= 0.0)
		return float4(own.xy, own.z, any(own.xy != 0.0) ? 1.0 : 0.0);
	static const float2 ring[8] = { float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1), float2(0.7, 0.7), float2(-0.7, 0.7), float2(0.7, -0.7),
		float2(-0.7, -0.7) };
	for(int r = 0; r < 3; r++)
	{
		float reach = r == 0 ? 1.0 : (r == 1 ? args.w * 0.4 : args.w);
		for(int k = 0; k < 8; k++)
		{
			// (the far ring: four ways only)
			if(r == 2 && k >= 4)
				break;
			float2 q = i.uv + ring[k] * (r == 0 ? float2(1.0, 1.0) / max(abs(ring[k].x), abs(ring[k].y)) : float2(reach, reach)) * texel;
			float4 n = tex3.SampleLevel(sampPoint, q, 0);
			// (the same motion as its own, or as the one taken so far, as most of them have: what
			// that one is worth here is known already. It still counts as a vote for it: skipped,
			// one wrong vector spread along the side a camera's turn brings into the picture.)
			float2 toOwn = n.xy - own.xy, toBest = n.xy - bestV, worth;
			[branch]
			if(dot(toOwn, toOwn) < 0.0025)
				worth = own.zw;
			else if(dot(toBest, toBest) < 0.0025)
				worth = bestWorth;
			else
				worth = Worth(here, i.uv, n.xy);
			float2 tint = abs(texTint.SampleLevel(sampPoint, q, 0).xy - here.tint);
			float alike = abs(tex0.SampleLevel(sampPoint, q, 0).r - here.e) + args3.w * (tint.x + tint.y);
			// (a motion taken from a texel whose own point the other picture does not show is worth less)
			float cost = worth.x * (1.0 - 0.75 * worth.y) + args.y * worth.y + args.z * alike + 0.25 * args.y * n.w;
			if(cost < best)
			{
				best = cost;
				bestV = n.xy;
				bestWorth = worth;
			}
		}
	}
	// (z: the difference left, w: 1 where it moves, as the field has them)
	return float4(bestV, bestWorth.x, any(bestV != 0.0) ? 1.0 : 0.0);
}

// tex3: this field. What is about to leave the picture, or has just come into it, is nowhere in the
// other one: whatever was found for it is a chance likeness. When the nearest place further inside
// whose motion both pictures confirm goes out of the picture from here, this one goes with it,
// and as much faster as it gets faster on the way there (the sides of a view that turns do).
// args.y: how far inside is looked (texels).
float4 PSBorder(VSOut i) : SV_Target
{
	float4 own = tex3.SampleLevel(sampPoint, i.uv, 0);
	float2 at = i.uv * size0.xy, other = size0.xy - at;
	[branch]
	if(min(min(at.x, at.y), min(other.x, other.y)) > args.y)
		return own;
	[branch]
	if(Worth(Next(i.uv), i.uv, own.xy).y < 0.3)
		return own;
	static const float steps[8] = { 1.0, 3.0, 6.0, 10.0, 16.0, 26.0, 42.0, 64.0 };
	static const float2 inward[4] = { float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1) };
	float nearest = 1.0e6;
	float2 found = own.xy;
	[loop]
	for(int k = 0; k < 4; k++)
	{
		float edge = k == 0 ? at.x : k == 1 ? other.x : k == 2 ? at.y : other.y;
		if(edge > args.y)
			continue;
		[loop]
		for(int n = 0; n < 8 && steps[n] < nearest; n++)
		{
			float2 q = i.uv + inward[k] * steps[n] * size0.zw;
			float2 g = tex3.SampleLevel(sampPoint, q, 0).xy;
			if(Worth(tex0.SampleLevel(sampPoint, q, 0).r, q, g) > 0.3)
				continue;
			float2 further = q + inward[k] * 16.0 * size0.zw, g2 = tex3.SampleLevel(sampPoint, further, 0).xy;
			if(length(g - g2) < 0.2 * length(g) && Worth(tex0.SampleLevel(sampPoint, further, 0).r, further, g2) < 0.3)
				g += clamp((g - g2) * steps[n] / 16.0, -0.35 * length(g), 0.35 * length(g));
			float2 land = i.uv + args.x * g * size0.zw;
			if(any(land < 0.0) || any(land > 1.0))
			{
				nearest = steps[n];
				found = g;
			}
			break;
		}
	}
	return float4(found, own.z, any(found != 0.0) ? 1.0 : 0.0);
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
	// (args.z: the whole slope counts, an edge included: its motion was found by
	// comparing the pictures, not by following the slope across it)
	if(args.z > 0.5)
		least = mean;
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
	// (args2.z < 0: the field is kept as the opposite motion, see MotionEstimator::Field::flowPrevious)
	return float4(f * keep * (args2.z < 0.0 ? -1.0 : 1.0), moved / 9.0, keep);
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
