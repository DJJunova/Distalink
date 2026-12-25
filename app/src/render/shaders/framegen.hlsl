cbuffer FrameGenParams : register(b0)
{
	float4 fieldSize; // xy: size of the motion field in texels, zw: 1 / size
	float4 outSize;   // same for the picture produced
	float4 args;      // x: t, y: 1 - t, z: (placing texels) share of its motion a texel is moved by, w: leftover that tells a change of scene
	float4 args2;     // x: 1 for the current picture's grid, 0 for the previous one's, y: debug view, z: half size of the square a texel covers, w: under what share of the two pictures found again both ways they may be of two scenes (PSJudge)
	float4 args3;     // x: agreeLow, y: agreeHigh, z: cubic, w: edgeLow (for PSFixed: xy: how alike the two patterns must be, z: how strong a detail, w: what a pixel gains per interval)
	float4 args4;     // x: edgeHigh, y: what to show where nothing can be believed (0: the middle of the three readings, 1: the plain mix), z: 1 when, of two things nothing tells apart, the one that moves most is in front, w: and under which part of what that share was before
};

// Both fields hold the same thing, the motion from the current picture towards
// the previous one, in texels of the field: texFlow for the points of the
// current picture (a point at p was at p + f in the previous picture), texFlowPrev
// for the points of the previous picture (a point at p will be at p - f).
Texture2D texFlow : register(t0);
Texture2D texFlowPrev : register(t1);
Texture2D texLumaCur : register(t2);   // luma of the two pictures at the size of the field
Texture2D texLumaPrev : register(t3);
Texture2D texPrev : register(t4);     // the previous picture as shown
Texture2D texCur : register(t5);      // the current one
Texture2D texVectors : register(t6);  // the in-between picture: motion (xy), how sure (z), which picture shows it (w: -1 the previous one only, +1 the current one only, 0 both)
Texture2D texChange : register(t7);   // its smallest mip: mean leftover difference of the estimate
Texture2D texSeenPrev : register(t8); // per texel of the previous picture: x: the current picture shows this point too, y: it leaves the picture
Texture2D texSeenCur : register(t9);  // the same for the current picture
Texture2D texHidesPrev : register(t10); // per texel of the previous picture: something the current picture shows was behind it
Texture2D texHidesCur : register(t11);  // per texel of the current picture: something the previous picture showed is behind it
Texture2D<uint> texLandPrev : register(t12); // what lands on each texel at the instant asked for, from the previous picture (see CSPlace, Land)
Texture2D<uint> texLandCur : register(t13);  // and from the current one
Texture2D texFixed : register(t14);    // at twice the field's size: 1 where a detail stands at the same place, the same, in both pictures
Texture2D texDetail : register(t15);   // at the same size: what each pixel stands out by, in the previous picture (x) and in the current one (y)
Texture2D texFixedBefore : register(t16); // texFixed one interval earlier
Texture2D texRankPrev : register(t17); // per texel of the previous picture: how far in front it is drawn (see PSRank)
Texture2D texRankCur : register(t18);  // the same for the current picture
Texture2D texMatched : register(t19);    // its smallest mip: how much of the two pictures is found again both ways (see PSMatched)
Texture2D texScene : register(t20);      // one texel: are the two pictures of one scene (see PSJudge)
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

// ------------------------------------------------------------------------
// Where every point of the two pictures is at the instant asked for.
//
// A pixel of the in-between picture is not asked "which motion explains you":
// two places that look alike prove nothing (two pieces of one plain ground do),
// and that question wipes out the thin thing that passes over a pixel between
// the two pictures, or drags a fixed text along with what moves behind it.
// Instead every texel of both pictures is drawn where its own motion puts it at
// that instant, and what lands on a pixel is what the pixel shows. Where two
// things land on the same pixel, the one in front wins:
//  - what only one of the two pictures shows is behind (that is why the other
//    picture does not show it: something covers it there);
//  - what covers, in one picture, something the other picture showed, is in
//    front of whatever else both pictures show (a post passing in front of a
//    landscape: the landscape behind it was visible a moment before);
//  - failing that, what moves most: when the camera turns or slides, what is
//    near goes by faster.

// Does the other picture show this texel's point? x: yes, y: the point leaves the picture.
float4 PSSeen(VSOut i) : SV_Target
{
	bool current = args2.x > 0.5;
	float2 f = current ? texFlow.SampleLevel(sampPoint, i.uv, 0).xy : texFlowPrev.SampleLevel(sampPoint, i.uv, 0).xy;
	float2 there = i.uv + (current ? f : -f) * fieldSize.zw;
	if(!Inside(there))
		return float4(0.0, 1.0, 0.0, 1.0);
	// (one of the four texels around the place it lands on moves the same way)
	float2 o = fieldSize.zw * 0.5;
	float apart = 1.0;
	for(int k = 0; k < 4; k++)
	{
		float2 p = there + float2((k & 1) ? o.x : -o.x, (k & 2) ? o.y : -o.y);
		float2 g = current ? texFlowPrev.SampleLevel(sampPoint, p, 0).xy : texFlow.SampleLevel(sampPoint, p, 0).xy;
		apart = min(apart, Apart(g, f));
	}
	return float4(1.0 - apart, 0.0, 0.0, 1.0);
}

// ------------------------------------------------------------------------
// Another scene, or the same one a moment later? The mean difference the motion leaves does not
// always tell: two views of one place have the same colours, and something alike is found for
// everything. But not twice the same: what a point of the one finds in the other seldom finds it
// back. x: this place is found again both ways, y: it counts (what leaves the picture does not, nor
// what is black in both: the bars of a film are found again whatever is shown between them). Where the
// motion leaves too much, nothing is found.
static const float2 kMatchedSize = float2(128.0, 64.0); // (see kMatchedWidth in FrameGen.cpp)

float4 PSMatched(VSOut i) : SV_Target
{
	if(texChange.SampleLevel(sampPoint, float2(0.5, 0.5), 16.0).r > args.w)
		return float4(0.0, 1.0, 0.0, 1.0);
	float2 found = 0.0;
	[unroll]
	for(int k = 0; k < 4; k++)
	{
		float2 p = i.uv + float2((k & 1) ? 0.25 : -0.25, (k & 2) ? 0.25 : -0.25) / kMatchedSize;
		float shown = max(texLumaPrev.SampleLevel(sampPoint, p, 0).r, texLumaCur.SampleLevel(sampPoint, p, 0).r) > 0.02 ? 0.125 : 0.0;
		float4 a = texSeenPrev.SampleLevel(sampPoint, p, 0), b = texSeenCur.SampleLevel(sampPoint, p, 0);
		found += float2(a.x >= 0.5 ? 1.0 : 0.0, 1.0) * (a.y > 0.5 ? 0.0 : shown) + float2(b.x >= 0.5 ? 1.0 : 0.0, 1.0) * (b.y > 0.5 ? 0.0 : shown);
	}
	return float4(found, 0.0, 1.0);
}

// The answer, for the whole picture. x: 1 when the two are of one scene, y: what that share usually is
// by now, z: what it is this time. Rain, a storm of sparks, a fire all over the screen find little
// again either, picture after picture: a change of scene is a sudden fall.
float4 PSJudge(VSOut i) : SV_Target
{
	float2 matched = texMatched.SampleLevel(sampPoint, float2(0.5, 0.5), 16.0).xy;
	float now = matched.y > 1.0e-4 ? matched.x / matched.y : 1.0; // (a black screen: nothing to tell)
	float usual = texScene.Load(int3(0, 0, 0)).y; // (0: not known)
	bool another = now < args2.w && (usual <= 0.0 || now < usual * args4.w);
	return float4(another ? 0.0 : 1.0, max(usual > 0.0 ? lerp(usual, now, 0.5) : now, 1.0e-3), now, 1.0);
}

// ------------------------------------------------------------------------
// What is fixed on the screen.
//
// A game's picture carries things that do not belong to the scene: scores,
// bars, texts, the frame of a map. They do not move while everything behind
// them does, they are thin (a letter's stroke is two pixels wide), and a motion
// field half the size of the picture cannot hold them apart from what moves
// behind. They are told apart from the pictures themselves instead: a detail
// (what stands out from its surroundings) that shows the same pattern, at the
// very same place, in both pictures, picture after picture, is not moving. Such
// a pixel is shown as it is in the in-between picture, and is never carried
// elsewhere along the motion of what is around it.
//
// (A thin thing that passes over a plain ground between the two pictures is
// not concerned: at the place it passes, neither picture has a detail.)

// The two pictures are compared at twice the size of the field: the size of the
// stream itself for a 1080p or 720p one.
// A pixel's detail: what its luma stands out by from the mean of four places
// around it. x: in the previous picture, y: in the current one.
float Detail(Texture2D tex, float2 uv)
{
	static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);
	float2 o = fieldSize.zw * 0.75;
	float centre = dot(tex.SampleLevel(sampLinear, uv, 0).rgb, kLuma);
	float around = dot(tex.SampleLevel(sampLinear, uv + float2(o.x, o.y), 0).rgb + tex.SampleLevel(sampLinear, uv + float2(-o.x, o.y), 0).rgb
			+ tex.SampleLevel(sampLinear, uv + float2(o.x, -o.y), 0).rgb + tex.SampleLevel(sampLinear, uv - float2(o.x, o.y), 0).rgb, kLuma);
	return centre - around * 0.25;
}

float4 PSDetail(VSOut i) : SV_Target
{
	return float4(Detail(texPrev, i.uv), Detail(texCur, i.uv), 0.0, 1.0);
}

// texDetail: PSDetail, texFixedBefore: what this pass said one interval earlier.
// The two pictures' details are compared over nine pixels: a fixed thing shows
// the same pattern in both, whatever the compression did to each pixel (exact
// sameness does not survive it when everything else moves fast), a moving
// texture does not. And since a moving texture can look fixed once by chance,
// a pixel only becomes fixed little by little (args3.w per interval), and stops
// being so at once.
float4 PSFixed(VSOut i) : SV_Target
{
	float2 o = fieldSize.zw * 0.5;
	float pp = 0.0, cc = 0.0, pc = 0.0;
	for(int y = -1; y <= 1; y++)
	{
		for(int x = -1; x <= 1; x++)
		{
			float2 d = texDetail.SampleLevel(sampPoint, i.uv + float2(x, y) * o, 0).xy;
			pp += d.x * d.x;
			cc += d.y * d.y;
			pc += d.x * d.y;
		}
	}
	float together = pc / (sqrt(pp * cc) + 1.0e-6);
	// (args3.x, args3.y: how alike the patterns must be; args3.z: how strong a detail, as a mean over the nine)
	float now = smoothstep(args3.x, args3.y, together) * smoothstep(args3.z * args3.z * 9.0, args3.z * args3.z * 36.0, min(pp, cc));
	float before = texFixedBefore.SampleLevel(sampPoint, i.uv, 0).r;
	return float4(min(now, before + args3.w), 0.0, 0.0, 1.0);
}

// How far in front a texel is drawn, once for the interval: 1 what only its own
// picture shows, 2 what both show, 3 what both show and that covers something
// the other picture showed. That last proof is found texel by texel, where a
// covered point happens to land: it is spread to the texels around that move
// the same way (the whole width of a post is in front, not the few texels the
// proof fell on). The fraction settles what is left: see below.
float4 PSRank(VSOut i) : SV_Target
{
	bool current = args2.x > 0.5;
	float2 f = current ? texFlow.SampleLevel(sampPoint, i.uv, 0).xy : texFlowPrev.SampleLevel(sampPoint, i.uv, 0).xy;
	float4 seen = current ? texSeenCur.SampleLevel(sampPoint, i.uv, 0) : texSeenPrev.SampleLevel(sampPoint, i.uv, 0);
	bool shown = seen.x >= 0.5;
	float hides = 0.0;
	if(shown)
	{
		for(int y = -2; y <= 2; y++)
		{
			for(int x = -2; x <= 2; x++)
			{
				float2 p = i.uv + float2(x, y) * 1.5 * fieldSize.zw;
				float h = current ? texHidesCur.SampleLevel(sampPoint, p, 0).r : texHidesPrev.SampleLevel(sampPoint, p, 0).r;
				if(h > 0.5)
				{
					float2 g = current ? texFlow.SampleLevel(sampPoint, p, 0).xy : texFlowPrev.SampleLevel(sampPoint, p, 0).xy;
					hides = max(hides, 1.0 - Apart(g, f));
				}
			}
		}
	}
	float rank = shown ? 2.0 + step(0.5, hides) : 1.0;
	// Between two things of the same rank, the one that moves most: when the
	// camera turns or slides, what is near goes by faster. (args4.z = 0: the one
	// that moves least, among the things both pictures show. What is fixed on the
	// screen needs no such help: see PSFixed.)
	float slow = 1.0 / (1.0 + length(f));
	rank += 0.9 * ((shown && args4.z < 0.5) ? slow : 1.0 - slow);
	return float4(rank, 0.0, 0.0, 1.0);
}

// Each texel of a picture's field, as a small square where its motion puts it: args.z of the
// way along that motion. Of what lands on one texel of the in-between picture, what is most in
// front stays (then the first of them, row by row): it is kept as one number, the rank above
// the texel it came from.
RWTexture2D<uint> placed : register(u0);
// (marking what hides: only the texels the other picture does not show are placed, the whole
// way along their motion, and leave the mark 1 on what they land on)
RWTexture2D<unorm float> hidden : register(u1);

static const uint kPlaces = 1u << 21; // (a field of up to two million texels: that of a 4K stream)

// The texels a square covers along one side: those whose middle is inside it.
void Covered(float2 middle, out int2 first, out int2 last)
{
	first = max((int2)ceil(middle - args2.z - 0.5), int2(0, 0));
	last = min((int2)ceil(middle + args2.z - 0.5) - 1, (int2)fieldSize.xy - 1);
}

[numthreads(8, 8, 1)]
void CSPlace(uint3 id : SV_DispatchThreadID)
{
	uint2 size = (uint2)fieldSize.xy;
	if(any(id.xy >= size))
		return;
	int3 texel = int3(id.xy, 0);
	bool current = args2.x > 0.5;
	float2 f = current ? texFlow.Load(texel).xy : texFlowPrev.Load(texel).xy;
	float rank = current ? texRankCur.Load(texel).r : texRankPrev.Load(texel).r;
	int2 first, last;
	Covered(float2(id.xy) + 0.5 + args.z * f, first, last);
	uint value = ((uint)(clamp(rank, 0.0, 3.99) * 512.0) << 21) | (kPlaces - 1u - (id.y * size.x + id.x));
	for(int y = first.y; y <= last.y; y++)
	{
		for(int x = first.x; x <= last.x; x++)
			InterlockedMax(placed[int2(x, y)], value);
	}
}

[numthreads(8, 8, 1)]
void CSHide(uint3 id : SV_DispatchThreadID)
{
	if(any(id.xy >= (uint2)fieldSize.xy))
		return;
	int3 texel = int3(id.xy, 0);
	bool current = args2.x > 0.5;
	float4 seen = current ? texSeenCur.Load(texel) : texSeenPrev.Load(texel);
	if(seen.x >= 0.5 || seen.y > 0.5)
		return;
	float2 f = current ? texFlow.Load(texel).xy : texFlowPrev.Load(texel).xy;
	int2 first, last;
	Covered(float2(id.xy) + 0.5 + args.z * f, first, last);
	for(int y = first.y; y <= last.y; y++)
	{
		for(int x = first.x; x <= last.x; x++)
			hidden[int2(x, y)] = 1.0;
	}
}

// What landed on a texel from one of the pictures: its motion (xy), its rank (z), 1 (w); all 0 when nothing did.
float4 Land(bool current, float2 uv)
{
	int3 at = int3(clamp(uv * fieldSize.xy, float2(0.0, 0.0), fieldSize.xy - 1.0), 0);
	uint value = current ? texLandCur.Load(at) : texLandPrev.Load(at);
	if(value == 0u)
		return float4(0.0, 0.0, 0.0, 0.0);
	uint place = kPlaces - 1u - (value & (kPlaces - 1u));
	uint width = (uint)fieldSize.x;
	int3 texel = int3(place % width, place / width, 0);
	return float4(current ? texFlow.Load(texel).xy : texFlowPrev.Load(texel).xy, current ? texRankCur.Load(texel).r : texRankPrev.Load(texel).r, 1.0);
}

// What each texel of the in-between picture shows, from what landed on it.
//
// The instant asked for may lie beyond the current picture (t > 1): every point is then
// carried on along its motion, and shown as the current picture has it. The previous one is
// only read for what it alone shows (what the current one hides and is about to show again).
float4 PSMerge(VSOut i) : SV_Target
{
	bool beyond = args.x > 1.0;
	float t = saturate(args.x);
	float4 a = Land(false, i.uv);
	float4 b = Land(true, i.uv);
	bool hasA = a.w > 0.5;
	bool hasB = b.w > 0.5;
	// (a point both pictures show is read from both; one that only its own picture shows, from that one)
	float sideA = a.z >= 2.0 ? 0.0 : -1.0;
	float sideB = b.z >= 2.0 ? 0.0 : 1.0;
	if(hasA && hasB)
	{
		// The same thing seen from both sides, or two things: the one in front.
		if(Apart(a.xy, b.xy) < 0.5)
			return float4(lerp(a.xy, b.xy, t), 1.0, min(abs(sideA), abs(sideB)) > 0.5 ? (t < 0.5 ? -1.0 : 1.0) : 0.0);
		if(floor(a.z) > floor(b.z) || (floor(a.z) == floor(b.z) && (a.z > b.z || (a.z == b.z && t < 0.5))))
			return float4(a.xy, 1.0, sideA);
		return float4(b.xy, 1.0, sideB);
	}
	if(hasA)
		return float4(a.xy, 1.0, sideA);
	if(hasB)
		return float4(b.xy, 1.0, sideB);
	// Nothing lands here (what neither picture shows, or motions that pull apart):
	// what stands nearest goes on, the thing behind rather than the one in front,
	// read from the nearer picture.
	static const float reach[8] = { 1.0, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0 };
	float4 best = float4(0.0, 0.0, kBig, 0.0);
	float2 from = float2(0.0, 0.0);
	for(int r = 0; r < 8 && best.w < 0.5; r++)
	{
		for(int k = 0; k < 8; k++)
		{
			float2 dir = float2(k == 0 || k == 1 || k == 7 ? 1.0 : (k == 3 || k == 4 || k == 5 ? -1.0 : 0.0),
					k == 1 || k == 2 || k == 3 ? 1.0 : (k == 5 || k == 6 || k == 7 ? -1.0 : 0.0));
			float2 p = i.uv + dir * reach[r] * fieldSize.zw;
			if(!Inside(p))
				continue;
			float4 n = Land(t >= 0.5, p);
			if(n.w > 0.5 && n.z < best.z)
			{
				best = n;
				from = dir * reach[r];
			}
			// (beyond the current picture, only what it shows itself can go on)
			n = beyond ? float4(0.0, 0.0, 0.0, 0.0) : Land(t < 0.5, p);
			if(n.w > 0.5 && n.z < best.z)
			{
				best = n;
				from = dir * reach[r];
			}
		}
	}
	// Beyond the current picture, such a place is what something that moves away leaves
	// behind it: neither picture shows what is there, and the current one still has that
	// very thing at this place. What stands next to it is laid over it, turned about the
	// edge between the two (it goes on with the same texture, and no line shows).
	if(beyond && best.w > 0.5)
		return float4(best.xy + 2.0 * from / (args.x - 1.0), 0.0, 1.0);
	// (which picture shows it is not known: the one whose own motion, at the place
	// read, is this one will be believed, see PSCompose)
	return float4(best.xy, 0.0, 0.0);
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
	// (t, u: how far the instant is from the two pictures; tw, uw: what each weighs. Beyond
	// the current picture, that one is all there is, but for what it does not show.)
	float t = args.x;
	float u = args.y;
	bool beyond = t > 1.0;
	float tw = saturate(t);
	float uw = beyond ? 1.0e-3 : u;

	// Two pictures that have nothing in common: no in-between, the nearer one. (alpha: how sure of
	// itself each pixel is, see the end of this pass: nothing here says anything of what a network
	// made of them)
	if(texScene.Load(int3(0, 0, 0)).x < 0.5)
	{
		if(t < 0.5)
			return float4(texPrev.SampleLevel(sampPoint, i.uv, 0).rgb, 0.0);
		return float4(texCur.SampleLevel(sampPoint, i.uv, 0).rgb, 0.0);
	}

	// The motion of this pixel, from the four texels of the field around it:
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
	float4 corners[4];
	float weights[4];
	[unroll]
	for(int n = 0; n < 4; n++)
	{
		float2 corner = float2(n & 1, n >> 1);
		float4 v = texVectors.Load(int3(clamp(base + corner, float2(0.0, 0.0), fieldSize.xy - 1.0), 0));
		float w = (corner.x > 0.5 ? fr.x : 1.0 - fr.x) * (corner.y > 0.5 ? fr.y : 1.0 - fr.y);
		corners[n] = v;
		weights[n] = w;
		mean += v.xy * w;
		meanSide += v.w * w;
		lo = min(lo, v.xy);
		hi = max(hi, v.xy);
	}
	float edge = smoothstep(args3.w, args4.x, max(hi.x - lo.x, hi.y - lo.y));
	// (most of the picture: the four agree, and there is nothing to choose)
	[branch]
	if(edge > 0.0)
	{
		[unroll]
		for(int c = 0; c < 4; c++)
		{
			float4 v = corners[c];
			float2 d = v.xy * fieldSize.zw;
			// (the nearest texel is this pixel's own: another one must be clearly better)
			float cost = (1.0 - weights[c]) * 0.06;
			if(v.w == 0.0)
			{
				float3 a = texPrev.SampleLevel(sampLinear, i.uv + t * d, 0).rgb;
				float3 b = texCur.SampleLevel(sampLinear, i.uv - u * d, 0).rgb;
				cost += dot(abs(a - b), float3(1.0, 1.0, 1.0)) / 3.0;
			}
			else
				cost += 0.02;
			if(cost < pickCost)
			{
				pickCost = cost;
				pick = v;
			}
		}
	}
	float2 f = lerp(mean, pick.xy, edge);
	float side = lerp(meanSide, pick.w, edge);

	float2 d = f * fieldSize.zw;
	float2 ua = i.uv + t * d;
	float2 ub = i.uv - u * d;
	bool inA = Inside(ua);
	bool inB = Inside(ub);
	float3 a = Read(texPrev, ua);
	float3 b = Read(texCur, ub);
	float e = dot(abs(a - b), float3(1.0, 1.0, 1.0)) / 3.0;
	// 1: both readings show the same thing, the time alone mixes them.
	// (a place outside the picture shows nothing: it agrees with nothing)
	float agree = (inA && inB) ? 1.0 - smoothstep(args3.x, args3.y, e) : 0.0;
	// Where they differ: the picture whose own motion, at the place read, is the
	// motion followed is the one that shows what belongs here.
	float okB = inB ? 1.0 - Apart(FlowAt(ub), f) : 0.0;
	float okA = inA ? 1.0 - Apart(FlowPrevAt(ua), f) : 0.0;
	float wa = inA ? uw * lerp(okA + 0.02, 1.0, agree) : 0.0;
	float wb = inB ? tw * lerp(okB + 0.02, 1.0, agree) : 0.0;
	// What only one picture shows is read from that one.
	wa *= saturate(1.0 - side);
	wb *= saturate(1.0 + side);
	// What is fixed on the screen at a place read stays there: it is not what
	// this pixel shows, whatever the motion says.
	float fixedA = inA ? smoothstep(0.5, 0.75, texFixed.SampleLevel(sampLinear, ua, 0).r) : 0.0;
	float fixedB = inB ? smoothstep(0.5, 0.75, texFixed.SampleLevel(sampLinear, ub, 0).r) : 0.0;
	wa *= 1.0 - fixedA;
	wb *= 1.0 - fixedB;
	float3 plain = lerp(texPrev.SampleLevel(sampLinear, i.uv, 0).rgb, texCur.SampleLevel(sampLinear, i.uv, 0).rgb, tw);
	// (nothing left to believe: what the two pictures have at this very place)
	float3 color;
	if(wa + wb < 1.0e-5)
		color = plain;
	else
		color = (a * wa + b * wb) / (wa + wb);

	// The two readings differ and nothing tells which to believe: both pictures do
	// move this way at the places read (what is seen through a panel of the HUD
	// passes under its edge, a light changes), or neither does. Then the reading
	// that is nearer to what stands at this very place in the two pictures: the
	// middle one of the three, colour by colour. It never invents a colour, and
	// lays no second picture over the first.
	float lost = beyond ? 0.0 : (1.0 - agree) * (1.0 - abs(okA - okB)) * (1.0 - abs(clamp(side, -1.0, 1.0)));
	float3 middle = max(min(a, b), min(max(a, b), plain));
	if(!inA || !inB)
		middle = color;
	color = lerp(color, args4.y > 1.5 ? lerp(a, b, tw) : args4.y > 0.5 ? plain : middle, lost);
	// Both readings were of fixed things: nothing of what moves is known here.
	color = lerp(color, plain, fixedA * fixedB);
	// And what is fixed at this very place is shown as it is.
	float fixedHere = smoothstep(0.5, 0.75, texFixed.SampleLevel(sampLinear, i.uv, 0).r);
	if(length(f) > 0.25)
		color = lerp(color, plain, fixedHere);

	if(args2.y > 2.5)
	{
		// what is fixed on the screen (white), over the picture
		return float4(lerp(saturate(color) * 0.35, float3(1.0, 1.0, 1.0), texFixed.SampleLevel(sampLinear, i.uv, 0).r), 1.0);
	}
	if(args2.y > 1.5)
	{
		// where each pixel comes from
		float total = max(wa + wb, 1.0e-5);
		float3 from = float3(wa / total * (1.0 - agree), agree, wb / total * (1.0 - agree));
		return float4(lerp(from, float3(1.0, 1.0, 1.0), lost), 1.0);
	}
	if(args2.y > 0.5)
		return float4(Hue(f, 16.0), 1.0);
	// (Sure where both pictures show this point, the same thing along its motion, and where each one's
	// own motion says so too, or where only one shows it and that one's says so, as long as what was
	// read there was believed; and of what is fixed: see PSCalm of guide.hlsl.)
	float sure = lerp(agree * min(okA, okB), side < 0.0 ? okA : okB, saturate(abs(side)));
	float believed = max(uw > 0.0 ? wa / uw : 0.0, tw > 0.0 ? wb / tw : 0.0);
	return float4(saturate(color), max(sure * saturate(believed * 4.0), fixedHere));
}
