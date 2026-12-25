// What goes around the pictures made between two of the game (see PictureGuide), whether one of
// NVIDIA's networks or Distalink's own generator makes them: what is fixed on the screen taken off
// the two they are made from, and what is made of them, small, finished from the real ones.

cbuffer GuideParams : register(b0)
{
	float4 size;      // xy: size the pictures are made at, zw: 1 / size
	float4 outSize;   // the same for the picture shown
	float4 fieldSize; // the same for the motion field
	float4 args;      // x: t, y: 1 - t, zw: the same held between 0 and 1 (what each picture weighs: past the current one, that one is all there is)
	float4 fixing;    // what is fixed: xy: how alike the patterns must be, z: how strong a detail, w: the share of the newest picture in the memory of what stands at each place
	float4 fixing2;   // xy: how much of the detail of now that memory must hold, zw: how alike what is there and where it would come from, if it went with what is around it, may be
	float4 trust;     // finishing: xy: how far a place of a real picture may be from the picture made (0: the same, 1: unrelated), z: what the encoder leaves, w: 1 to set each place right to a fraction of a pixel
	float4 more;      // xy: how much a pixel of what is fixed may change between the two pictures, z: 1 when the pixel around it is taken off too, w: 1 when what is behind it is looked for in the other picture
	float4 sharing;   // xy: how sure of itself Distalink's own making of that instant has to be to be taken for a network's, zw: to be left as it is (PSCalm)
	float4 finish;    // x: what a colour may go past those the picture made has right there by, y: the same as a share of what they span, z: 1 when it is known whether the two pictures are of one scene, w: 1 when what is fixed was taken off (more: a development view)
	float4 coding;    // x: what a difference of colour is worth: 1, or less for pictures in HDR10 values, y: how many times the motion given is the one between the two pictures
	float4 moving;    // xy: how many of the 24 places around one have to move for it to prove anything by not moving, zw: and how much of the whole picture
};

Texture2D texBefore : register(t0);      // the previous picture, at that size
Texture2D texCurrent : register(t1);     // the current one
Texture2D texDetail : register(t2);      // what each pixel stands out by, in the previous picture (x, z) and in the current one (y, w), at two scales
Texture2D texMemory : register(t3);      // what stands at each place in the long run, at the same two scales (PSMemory)
Texture2D texStill : register(t4);       // what has not changed (PSStill)
Texture2D texMask : register(t5);        // what is taken off the pictures (PSMask)
Texture2D texMade : register(t6);        // the picture made
Texture2D texVectors : register(t7);     // the motion at that instant, as Distalink's own generator has it: xy, from the current picture towards the previous one, in texels of the field
Texture2D texPlaces : register(t8);      // where each pixel of that picture is in the previous one (xy) and in the current one (zw), from its own place, in pixels of that size (PSGuide)
Texture2D texTrust : register(t9);       // how sure that is, for the previous one (x) and for the current one (y)
Texture2D texBeforeFull : register(t10); // the two pictures as they are shown
Texture2D texCurrentFull : register(t11);
Texture2D texFlow : register(t12);       // the motion of the points of the current picture, towards the previous one, in texels of the field
Texture2D texHolesBefore : register(t13); // the two pictures with holes where something was taken off, and their smaller copies (PSHoles)
Texture2D texHolesCurrent : register(t14);
Texture2D texFlowBefore : register(t15); // the same motion as texFlow, for the points of the previous picture
Texture2D texOwn : register(t16);        // the same instant as Distalink's own generator makes it (alpha: how sure of itself it is)
Texture2D texScene : register(t17);      // one texel: x: 1 when the two pictures are of one scene (PSJudge of framegen.hlsl)
Texture2D texMoving : register(t18);     // its smallest mip: how much of the picture moves (PSMoving)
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

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float LumaAt(Texture2D tex, float2 uv)
{
	return dot(tex.SampleLevel(sampLinear, uv, 0).rgb, kLuma);
}

// ------------------------------------------------------------------------
// What is fixed on the screen: the texts, bars and icons a game lays over its scene. They stay
// where they are while everything behind them moves, and whoever sees both together carries a part
// of the one along with the other. (See also PSFixed of framegen.hlsl, which goes by two pictures.)

// What a pixel stands out by. x: from what is right around it (a letter's stroke, an edge); y: as a
// ridge a few pixels wide (a thick digit, a frame), which has to stand out from both of its sides:
// next to it, nothing does.
float2 Detail(Texture2D tex, float2 uv)
{
	float2 o = size.zw * 1.5;
	float centre = LumaAt(tex, uv);
	float narrow = centre - 0.25 * (LumaAt(tex, uv + float2(o.x, o.y)) + LumaAt(tex, uv + float2(-o.x, o.y)) + LumaAt(tex, uv + float2(o.x, -o.y)) + LumaAt(tex, uv - o));
	static const float2 axes[4] = { float2(1, 0), float2(0, 1), float2(0.7071, 0.7071), float2(0.7071, -0.7071) };
	float wide = 0.0;
	[unroll]
	for(int k = 0; k < 4; k++)
	{
		float2 d = axes[k] * 5.0 * size.zw;
		float l = centre - LumaAt(tex, uv + d), r = centre - LumaAt(tex, uv - d);
		float ridge = l * r > 0.0 ? (abs(l) < abs(r) ? l : r) : 0.0;
		wide = abs(ridge) > abs(wide) ? ridge : wide;
	}
	return float2(narrow, wide);
}

float4 PSDetail(VSOut i) : SV_Target
{
	float2 a = Detail(texBefore, i.uv), b = Detail(texCurrent, i.uv);
	return float4(a.x, b.x, a.y, b.y);
}

// How alike two patterns of nine details are: 1 the same, 0 or less unrelated.
float Alike(float pp, float qq, float pq)
{
	return pq / (sqrt(pp * qq) + 1.0e-6);
}

static const float2 kAround[8] = { float2(1, 0), float2(0.7071, 0.7071), float2(0, 1), float2(-0.7071, 0.7071), float2(-1, 0), float2(-0.7071, -0.7071), float2(0, -1), float2(0.7071, -0.7071) };

// What has not changed. Both pictures have to show, over nine pixels, the pattern that stands there
// in the long run (see PSMemory), and nearly as strong: between two pictures alone, what drifts by
// a third of a pixel looks as fixed as a text does; not over a fifth of a second.
float4 PSStill(VSOut i) : SV_Target
{
	float2 rr = 0.0, aa = 0.0, bb = 0.0, ra = 0.0, rb = 0.0;
	[unroll]
	for(int n = 0; n < 9; n++)
	{
		float2 p = i.uv + float2(n % 3 - 1, n / 3 - 1) * size.zw;
		float2 r = texMemory.SampleLevel(sampPoint, p, 0).xy;
		float4 d = texDetail.SampleLevel(sampPoint, p, 0);
		rr += r * r;
		aa += d.xz * d.xz;
		bb += d.yw * d.yw;
		ra += r * d.xz;
		rb += r * d.yw;
	}
	float2 like = min(ra / (sqrt(rr * aa) + 1.0e-6), rb / (sqrt(rr * bb) + 1.0e-6));
	float2 strength = sqrt(rr / max(max(aa, bb), 1.0e-8));
	float least = fixing.z * fixing.z * 9.0;
	// (and this very pixel stands out, not only one next to it)
	float2 own = abs(texMemory.SampleLevel(sampPoint, i.uv, 0).xy);
	float2 still = smoothstep(fixing.x, fixing.y, like) * smoothstep(fixing2.x, fixing2.y, strength) * smoothstep(least, least * 3.0, rr) * smoothstep(fixing.z * 0.5, fixing.z, own);
	// (its colour is the same in both, but for a share of what it stands out by)
	float3 d = abs(texBefore.SampleLevel(sampPoint, i.uv, 0).rgb - texCurrent.SampleLevel(sampPoint, i.uv, 0).rgb);
	still *= 1.0 - smoothstep(0.5, 1.0, max(d.r, max(d.g, d.b)) / (0.03 * coding.x + 0.5 * own));
	return float4(max(still.x, still.y), 0.0, 0.0, 1.0);
}

// What has not changed and is known to belong to the screen.
float OnScreen(float2 uv)
{
	return texStill.SampleLevel(sampPoint, uv, 0).r * smoothstep(0.35, 0.6, texMemory.SampleLevel(sampPoint, uv, 0).z);
}

// What is taken off the pictures: that, and what it holds on two sides (the inside of a thick
// digit stands out from nothing around it). A speck on its own is nobody's text.
float4 PSMask(VSOut i) : SV_Target
{
	float mask = 0.0, about = 0.0;
	[unroll]
	for(int y = -2; y <= 2; y++)
	{
		[unroll]
		for(int x = -2; x <= 2; x++)
		{
			float f = OnScreen(i.uv + float2(x, y) * size.zw);
			about += f;
			if(max(abs(x), abs(y)) <= more.z)
				mask = max(mask, f);
		}
	}
	mask = smoothstep(0.35, 0.65, mask) * smoothstep(2.0, 4.0, about);
	[branch]
	if(mask < 0.99)
	{
		float3 d = abs(texBefore.SampleLevel(sampPoint, i.uv, 0).rgb - texCurrent.SampleLevel(sampPoint, i.uv, 0).rgb);
		float still = 1.0 - smoothstep(0.02 * coding.x, 0.05 * coding.x, max(d.r, max(d.g, d.b)));
		[branch]
		if(still > 0.0)
		{
			float held = 0.0;
			[unroll]
			for(int k = 0; k < 4; k++)
			{
				float one = 0.0, two = 0.0;
				[unroll]
				for(int r = 1; r <= 5; r++)
				{
					float2 o = kAround[k] * (r * 2.0) * size.zw;
					one = max(one, OnScreen(i.uv + o));
					two = max(two, OnScreen(i.uv - o));
				}
				held = max(held, min(one, two));
			}
			mask = max(mask, smoothstep(0.35, 0.65, held) * still);
		}
	}
	return float4(mask, 0.0, 0.0, 1.0);
}

// How much of the picture moves. x: this place has some detail, and moves; y: it has some detail (a
// plain sky says nothing). What is known to belong to the screen does not count.
float4 PSMoving(VSOut i) : SV_Target
{
	float2 found = 0.0, scale = size.xy * fieldSize.zw * coding.y;
	[unroll]
	for(int k = 0; k < 16; k++)
	{
		float2 p = i.uv + (float2(k & 3, k >> 2) - 1.5) * 0.25 / float2(64.0, 32.0);
		float2 d = abs(texDetail.SampleLevel(sampPoint, p, 0).yw);
		float there = smoothstep(fixing.z, fixing.z * 3.0, max(d.x, d.y)) * (1.0 - smoothstep(0.35, 0.6, texMemory.SampleLevel(sampPoint, p, 0).z));
		found += float2(smoothstep(0.7, 1.5, length(texFlow.SampleLevel(sampLinear, p, 0).xy * scale)), 1.0) * there / 16.0;
	}
	return float4(found, 0.0, 1.0);
}

// What stands at each place in the long run (xy): the mean of its detail over the last pictures of
// the game. What is fixed is there as strong as it is; what moves, however slowly, wears itself out.
//
// And how sure it is by now that this belongs to the screen (z). Not having changed is no proof: a
// joint of a wall that slides along itself, when the camera turns, does not either, nor does
// anything of the scene when the camera stands still. The proof is that it would have, had it gone
// with what is around it, in a picture that moves as a whole. It takes a few pictures, wears off
// without new ones, and goes at once when the place changes. A place that cannot prove it, the bar
// of a letter along which the scene slides, gets it from the ones right next to it. While the
// camera stands still nothing is learnt, and nothing forgotten.
float4 PSMemory(VSOut i) : SV_Target
{
	float4 before = texMemory.SampleLevel(sampPoint, i.uv, 0);
	float4 detail = texDetail.SampleLevel(sampPoint, i.uv, 0);
	float still = texStill.SampleLevel(sampPoint, i.uv, 0).r;
	float sure = 0.0;
	[branch]
	if(still > 0.25)
	{
		float next = 0.0;
		float2 now[9];
		[unroll]
		for(int n = 0; n < 9; n++)
		{
			float2 o = float2(n % 3 - 1, n / 3 - 1) * size.zw;
			next = max(next, max(texMemory.SampleLevel(sampPoint, i.uv + o, 0).z, texMemory.SampleLevel(sampPoint, i.uv + 3.0 * o, 0).z));
			now[n] = texDetail.SampleLevel(sampPoint, i.uv + o, 0).yw;
		}
		// The motions around: does the pattern of the current picture come from where they say?
		float2 scale = size.xy * fieldSize.zw * coding.y;
		float moves = 0.0, goes = 0.0;
		[loop]
		for(int k = 0; k < 24 && fieldSize.x > 1.0; k++)
		{
			float2 f = texFlow.SampleLevel(sampLinear, i.uv + kAround[k & 7] * (k < 8 ? 12.0 : k < 16 ? 26.0 : 48.0) * size.zw, 0).xy * scale;
			float far = length(f);
			moves += smoothstep(0.7, 1.5, far);
			[branch]
			if(far > 0.7)
			{
				float pp = 0.0, pq = 0.0, qq = 0.0;
				[unroll]
				for(int m = 0; m < 9; m++)
				{
					float2 was = texDetail.SampleLevel(sampLinear, i.uv + (float2(m % 3 - 1, m / 3 - 1) + f) * size.zw, 0).xz;
					pp += dot(was, was);
					qq += dot(now[m], now[m]);
					pq += dot(was, now[m]);
				}
				goes = max(goes, Alike(pp, qq, pq));
			}
		}
		// (where nothing moves around, nothing is learnt: what was known stays)
		float2 whole = texMoving.SampleLevel(sampPoint, float2(0.5, 0.5), 16.0).xy;
		float turns = smoothstep(moving.z, moving.w, whole.x / max(whole.y, 1.0e-4));
		float proof = still * smoothstep(moving.x, moving.y, moves) * (1.0 - smoothstep(fixing2.z, fixing2.w, goes)) * turns;
		sure = moves < 1.0 ? before.z : saturate(max(before.z + 0.35 * proof - 0.03 * turns, (next - 0.05) * turns));
	}
	return float4(lerp(before.xy, detail.yw, fixing.w), sure, 1.0);
}

struct Two
{
	float4 before : SV_Target0;
	float4 current : SV_Target1;
};

// The two pictures without it, first with nothing there (alpha: what is left of each pixel). Their
// smaller and smaller copies then hold the mean of what is around, further and further away.
Two PSHoles(VSOut i)
{
	Two o;
	float left = 1.0 - texMask.SampleLevel(sampPoint, i.uv, 0).r;
	o.before = float4(texBefore.SampleLevel(sampPoint, i.uv, 0).rgb * left, left);
	o.current = float4(texCurrent.SampleLevel(sampPoint, i.uv, 0).rgb * left, left);
	return o;
}

float3 Filled(Texture2D tex, float2 uv)
{
	float4 s = tex.SampleLevel(sampLinear, uv, 6.0);
	float3 c = s.rgb / max(s.a, 1.0e-3);
	[unroll]
	for(int l = 5; l >= 1; l--)
	{
		s = tex.SampleLevel(sampLinear, uv, (float)l);
		c = lerp(c, s.rgb / max(s.a, 1.0e-3), smoothstep(0.0, 0.6, s.a));
	}
	return c;
}

// How what is behind this place moves: of the motions around it, the one the others are nearest to.
// (Those of what was taken off count for nothing.)
float2 Behind(Texture2D flow, float2 uv)
{
	float2 found[16];
	float counts[16];
	[unroll]
	for(int k = 0; k < 16; k++)
	{
		float2 p = uv + kAround[k & 7] * (k < 8 ? 11.0 : 22.0) * size.zw;
		found[k] = flow.SampleLevel(sampLinear, p, 0).xy;
		counts[k] = (1.0 - texMask.SampleLevel(sampLinear, p, 1).r) * (k < 8 ? 1.0 : 0.6) + 0.001;
	}
	float2 best = 0.0;
	float least = 1.0e9;
	[unroll]
	for(int n = 0; n < 16; n++)
	{
		float far = 0.0;
		[unroll]
		for(int m = 0; m < 16; m++)
			far += counts[m] * min(length(found[n] - found[m]), 8.0);
		if(far < least && counts[n] > 0.3)
		{
			least = far;
			best = found[n];
		}
	}
	return best;
}

// Then with what is behind it: what the other picture shows a little further, where the scene has
// moved on from under it, or what is around it when neither shows it.
Two PSFill(VSOut i)
{
	Two o;
	float3 a = texBefore.SampleLevel(sampPoint, i.uv, 0).rgb, b = texCurrent.SampleLevel(sampPoint, i.uv, 0).rgb;
	float mask = texMask.SampleLevel(sampPoint, i.uv, 0).r;
	[branch]
	if(mask > 0.004)
	{
		float3 roundA = Filled(texHolesBefore, i.uv), roundB = Filled(texHolesCurrent, i.uv);
		float4 thereB = 0.0, thereA = 0.0;
		[branch]
		if(more.w > 0.5)
		{
			float2 f = Behind(texFlow, i.uv) * fieldSize.zw * coding.y, g = Behind(texFlowBefore, i.uv) * fieldSize.zw * coding.y;
			float2 pa = i.uv + f, pb = i.uv - g;
			thereB = texHolesBefore.SampleLevel(sampLinear, pa, 0) * (all(pa > 0.0) && all(pa < 1.0) ? 1.0 : 0.0);
			thereA = texHolesCurrent.SampleLevel(sampLinear, pb, 0) * (all(pb > 0.0) && all(pb < 1.0) ? 1.0 : 0.0);
		}
		a = lerp(a, lerp(roundA, thereA.rgb / max(thereA.a, 1.0e-3), smoothstep(0.7, 0.98, thereA.a)), mask);
		b = lerp(b, lerp(roundB, thereB.rgb / max(thereB.a, 1.0e-3), smoothstep(0.7, 0.98, thereB.a)), mask);
	}
	o.before = float4(a, 1.0);
	o.current = float4(b, 1.0);
	return o;
}

// ------------------------------------------------------------------------
// A picture made by Distalink's own generator (texMade, alpha: how sure of itself it is), before it
// is finished. Where it is not sure, what it reads for one place and for the next may have nothing
// to do with each other: crumbs, dashes, ragged edges. The middle of what is around stands for it
// there.

void Order(inout float3 a, inout float3 b)
{
	float3 low = min(a, b);
	b = max(a, b);
	a = low;
}

float4 PSCalm(VSOut i) : SV_Target
{
	float3 v[9];
	float least = 1.0;
	float3 mean = 0.0;
	[unroll]
	for(int n = 0; n < 9; n++)
	{
		float4 c = texMade.SampleLevel(sampPoint, i.uv + float2(n % 3 - 1, n / 3 - 1) * size.zw, 0);
		v[n] = c.rgb;
		mean += c.rgb / 9.0;
		least = min(least, c.a);
	}
	float4 own = texMade.SampleLevel(sampPoint, i.uv, 0);
	// (the middle one of nine, colour by colour)
	Order(v[1], v[2]); Order(v[4], v[5]); Order(v[7], v[8]); Order(v[0], v[1]); Order(v[3], v[4]); Order(v[6], v[7]);
	Order(v[1], v[2]); Order(v[4], v[5]); Order(v[7], v[8]); Order(v[0], v[3]); Order(v[5], v[8]); Order(v[4], v[7]);
	Order(v[3], v[6]); Order(v[1], v[4]); Order(v[2], v[5]); Order(v[4], v[7]); Order(v[4], v[2]); Order(v[6], v[4]);
	Order(v[4], v[2]);
	float3 calm = lerp(v[4], mean, 0.35);
	return float4(lerp(calm, own.rgb, smoothstep(sharing.z, sharing.w, min(own.a, 0.5 * (own.a + least)))), 1.0);
}

// The same instant by a network (texMade) and by Distalink's own generator (texOwn). A network is at
// a loss for what is small and moves on its own: it draws it twice, half there. Distalink's own
// knows better as long as nothing goes far. It is taken where it is sure of itself all around (from
// sharing.x to sharing.y), with no colour the network does not have right there.
float4 PSShare(VSOut i) : SV_Target
{
	float3 lo = 1.0, hi = 0.0;
	float sure = 1.0;
	[unroll]
	for(int n = 0; n < 9; n++)
	{
		float2 p = i.uv + float2(n % 3 - 1, n / 3 - 1) * size.zw;
		float3 c = texMade.SampleLevel(sampPoint, p, 0).rgb;
		lo = min(lo, c);
		hi = max(hi, c);
		sure = min(sure, texOwn.SampleLevel(sampPoint, p, 0).a);
	}
	float3 margin = finish.x + finish.y * (hi - lo);
	float3 own = clamp(texOwn.SampleLevel(sampPoint, i.uv, 0).rgb, lo - margin, hi + margin);
	return float4(lerp(texMade.SampleLevel(sampPoint, i.uv, 0).rgb, own, smoothstep(sharing.x, sharing.y, sure)), 1.0);
}

// ------------------------------------------------------------------------
// The picture made says what is where at that instant. It is small, and a little soft:
// the two real pictures have the same things at their full size and as sharp as they are. For each
// of its pixels, the place in each of them that shows the same thing is looked for, among those the
// motion of that place and of the places around it leads to. What is found is compared, a small
// patch with a small patch: a place that does not show the same thing is never read from. Nothing
// is thus drawn that was not there in the picture made.

static const float2 kPatch[9] = { float2(0, 0), float2(1.5, 0), float2(-1.5, 0), float2(0, 1.5), float2(0, -1.5), float2(1.5, 1.5), float2(-1.5, 1.5), float2(1.5, -1.5), float2(-1.5, -1.5) };

// How far the patch of a real picture around uv is from the one of the picture made: 0 the same, 1 unrelated.
float Apart(Texture2D tex, float2 uv, float3 made[9], float contrast)
{
	if(any(uv < 0.0) || any(uv > 1.0))
		return 9.0;
	float3 real[9];
	float3 mean = 0.0;
	[unroll]
	for(int k = 0; k < 9; k++)
	{
		real[k] = tex.SampleLevel(sampLinear, uv + kPatch[k] * size.zw, 0).rgb;
		mean += real[k];
	}
	mean /= 9.0;
	float apart = 0.0, own = 0.0;
	[unroll]
	for(int n = 0; n < 9; n++)
	{
		apart += dot(abs(real[n] - made[n]), 1.0);
		own += dot(abs(real[n] - mean), 1.0);
	}
	return apart / (0.5 * (contrast + own) + trust.z * 27.0);
}

struct Guide
{
	float4 places : SV_Target0;
	float4 sure : SV_Target1;
};

Guide PSGuide(VSOut i)
{
	float t = args.x, u = args.y;
	float3 made[9];
	float3 mean = 0.0;
	[unroll]
	for(int k = 0; k < 9; k++)
	{
		made[k] = texMade.SampleLevel(sampLinear, i.uv + kPatch[k] * size.zw, 0).rgb;
		mean += made[k];
	}
	mean /= 9.0;
	float contrast = 0.0;
	[unroll]
	for(int m = 0; m < 9; m++)
		contrast += dot(abs(made[m] - mean), 1.0);

	// (the motions tried: those of the places around, the nearest first; one that is about the same
	// as the best so far teaches nothing)
	static const float2 around[13] = { float2(0, 0), float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1), float2(3, 0), float2(-3, 0), float2(0, 3), float2(0, -3), float2(5, 5), float2(-5, 5), float2(5, -5), float2(-5, -5) };
	float2 scale = size.xy * fieldSize.zw; // pixels in a texel of the field
	float2 toA = 0.0, toB = 0.0;
	float costA = Apart(texBefore, i.uv, made, contrast) + 0.02, costB = Apart(texCurrent, i.uv, made, contrast) + 0.02; // (what does not move)
	float2 triedA = 0.0, triedB = 0.0;
	[loop]
	for(int c = 0; c < 13; c++)
	{
		if(c >= 5 && costA < trust.x && costB < trust.x)
			break;
		float2 f = texVectors.SampleLevel(sampPoint, i.uv + around[c] * fieldSize.zw, 0).xy * scale;
		float2 a = t * f, b = -u * f;
		[branch]
		if(any(abs(a - toA) > 0.2) && any(abs(a - triedA) > 0.05))
		{
			float cost = Apart(texBefore, i.uv + a * size.zw, made, contrast);
			if(cost < costA)
			{
				costA = cost;
				toA = a;
			}
			triedA = a;
		}
		[branch]
		if(any(abs(b - toB) > 0.2) && any(abs(b - triedB) > 0.05))
		{
			float cost = Apart(texCurrent, i.uv + b * size.zw, made, contrast);
			if(cost < costB)
			{
				costB = cost;
				toB = b;
			}
			triedB = b;
		}
	}
	// (to a fraction of a pixel: the lowest point of a parabola through three places, each way)
	[branch]
	if(trust.w > 0.5)
	{
		if(costA > 0.08 && costA < trust.y * 1.5)
		{
			float l = Apart(texBefore, i.uv + (toA - float2(1, 0)) * size.zw, made, contrast), r = Apart(texBefore, i.uv + (toA + float2(1, 0)) * size.zw, made, contrast);
			float d = Apart(texBefore, i.uv + (toA - float2(0, 1)) * size.zw, made, contrast), e = Apart(texBefore, i.uv + (toA + float2(0, 1)) * size.zw, made, contrast);
			float2 move = clamp(0.5 * float2(l - r, d - e) / max(float2(l + r, d + e) - 2.0 * costA, 0.02), -1.0, 1.0);
			float cost = Apart(texBefore, i.uv + (toA + move) * size.zw, made, contrast);
			if(cost < costA)
			{
				costA = cost;
				toA += move;
			}
		}
		if(costB > 0.08 && costB < trust.y * 1.5)
		{
			float l = Apart(texCurrent, i.uv + (toB - float2(1, 0)) * size.zw, made, contrast), r = Apart(texCurrent, i.uv + (toB + float2(1, 0)) * size.zw, made, contrast);
			float d = Apart(texCurrent, i.uv + (toB - float2(0, 1)) * size.zw, made, contrast), e = Apart(texCurrent, i.uv + (toB + float2(0, 1)) * size.zw, made, contrast);
			float2 move = clamp(0.5 * float2(l - r, d - e) / max(float2(l + r, d + e) - 2.0 * costB, 0.02), -1.0, 1.0);
			float cost = Apart(texCurrent, i.uv + (toB + move) * size.zw, made, contrast);
			if(cost < costB)
			{
				costB = cost;
				toB += move;
			}
		}
	}
	Guide o;
	o.places = float4(toA, toB);
	o.sure = float4(1.0 - smoothstep(trust.x, trust.y, float2(costA, costB)), 0.0, 1.0);
	return o;
}

// Catmull-Rom reading, nine bilinear fetches, never beyond the four texels around.
float3 Cubic(Texture2D tex, float2 uv, float2 texels)
{
	float2 pos = uv * texels;
	float2 c = floor(pos - 0.5) + 0.5;
	float2 f = pos - c;
	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	float2 w3 = f * f * (-0.5 + 0.5 * f);
	float2 w12 = w1 + w2;
	float2 t0 = (c - 1.0) / texels, t3 = (c + 2.0) / texels, t12 = (c + w2 / w12) / texels;
	float3 r = tex.SampleLevel(sampLinear, float2(t0.x, t0.y), 0).rgb * (w0.x * w0.y);
	r += tex.SampleLevel(sampLinear, float2(t12.x, t0.y), 0).rgb * (w12.x * w0.y);
	r += tex.SampleLevel(sampLinear, float2(t3.x, t0.y), 0).rgb * (w3.x * w0.y);
	r += tex.SampleLevel(sampLinear, float2(t0.x, t12.y), 0).rgb * (w0.x * w12.y);
	r += tex.SampleLevel(sampLinear, float2(t12.x, t12.y), 0).rgb * (w12.x * w12.y);
	r += tex.SampleLevel(sampLinear, float2(t3.x, t12.y), 0).rgb * (w3.x * w12.y);
	r += tex.SampleLevel(sampLinear, float2(t0.x, t3.y), 0).rgb * (w0.x * w3.y);
	r += tex.SampleLevel(sampLinear, float2(t12.x, t3.y), 0).rgb * (w12.x * w3.y);
	r += tex.SampleLevel(sampLinear, float2(t3.x, t3.y), 0).rgb * (w3.x * w3.y);
	float2 one = 1.0 / texels, at = c * one;
	float3 p = tex.SampleLevel(sampPoint, at, 0).rgb, q = tex.SampleLevel(sampPoint, at + float2(one.x, 0), 0).rgb;
	float3 v = tex.SampleLevel(sampPoint, at + float2(0, one.y), 0).rgb, w = tex.SampleLevel(sampPoint, at + one, 0).rgb;
	return clamp(r, min(min(p, q), min(v, w)), max(max(p, q), max(v, w)));
}

float4 PSFinish(VSOut i) : SV_Target
{
	float t = args.z, u = args.w;
	// ---- two pictures of two scenes: there is nothing between them, whatever was made of them. The
	// nearer one, as it is.
	float4 scene = texScene.Load(int3(0, 0, 0));
	if(finish.w > 3.5)
	{
		float2 part = texMoving.SampleLevel(sampPoint, float2(0.5, 0.5), 16.0).xy;
		return float4((finish.w > 4.5 ? part.x / max(part.y, 1.0e-4) : scene.z).xxx, 1.0);
	}
	[branch]
	if(finish.z > 0.5 && scene.x < 0.5)
		return float4(t < 0.5 ? texBeforeFull.SampleLevel(sampPoint, i.uv, 0).rgb : texCurrentFull.SampleLevel(sampPoint, i.uv, 0).rgb, 1.0);
	// ---- the picture made, at the size shown
	float3 lo = 1.0, hi = 0.0;
	[unroll]
	for(int y = -1; y <= 1; y++)
	{
		[unroll]
		for(int x = -1; x <= 1; x++)
		{
			float3 c = texMade.SampleLevel(sampPoint, i.uv + float2(x, y) * size.zw, 0).rgb;
			lo = min(lo, c);
			hi = max(hi, c);
		}
	}
	float3 made = clamp(Cubic(texMade, i.uv, size.xy), lo, hi);
	float3 color = made;

	// ---- the same places in the two real pictures. Where the four pixels around agree, the smooth
	// mean of what they say; at an edge between two motions, what the nearest says.
	float2 pos = i.uv * size.xy - 0.5, base = floor(pos), fr = pos - base;
	float4 mix = 0.0, least = 1.0e5, most = -1.0e5, nearest = 0.0;
	float2 sure = 0.0, sureNearest = 0.0;
	float best = -1.0;
	[unroll]
	for(int n = 0; n < 4; n++)
	{
		float2 corner = float2(n & 1, n >> 1);
		int3 at = int3(clamp(base + corner, 0.0, size.xy - 1.0), 0);
		float4 p = texPlaces.Load(at);
		float w = (corner.x > 0.5 ? fr.x : 1.0 - fr.x) * (corner.y > 0.5 ? fr.y : 1.0 - fr.y);
		mix += p * w;
		least = min(least, p);
		most = max(most, p);
		float2 s = texTrust.Load(at).xy;
		sure += s * w;
		if(w > best)
		{
			best = w;
			nearest = p;
			sureNearest = s;
		}
	}
	float4 span = most - least;
	bool2 agree = float2(max(span.x, span.y), max(span.z, span.w)) < 0.8;
	float4 place = float4(agree.x ? mix.xy : nearest.xy, agree.y ? mix.zw : nearest.zw);
	// (the place of one pixel is worth what that one was sure of)
	sure = float2(agree.x ? sure.x : min(sure.x, sureNearest.x), agree.y ? sure.y : min(sure.y, sureNearest.y));
	// (the two at their full size still have what was taken off: nothing is read from there)
	if(finish.w > 0.5)
		sure *= 1.0 - smoothstep(0.05, 0.4, float2(texMask.SampleLevel(sampLinear, i.uv + place.xy * size.zw, 0).r, texMask.SampleLevel(sampLinear, i.uv + place.zw * size.zw, 0).r));
	float3 a = Cubic(texBeforeFull, i.uv + place.xy * size.zw, outSize.xy), b = Cubic(texCurrentFull, i.uv + place.zw * size.zw, outSize.xy);
	float wa = sure.x * (u + 0.05), wb = sure.y * (t + 0.05);
	// (the two do not show quite the same thing: the one nearer to the picture made)
	float3 da = abs(a - made), db = abs(b - made);
	float ea = da.r + da.g + da.b, eb = db.r + db.g + db.b;
	float3 dd = abs(a - b);
	float differ = smoothstep(0.06 * coding.x, 0.25 * coding.x, dd.r + dd.g + dd.b);
	// (never nothing for both: one may be all there is, and be the one that is further)
	wa *= max(lerp(1.0, eb / (ea + eb + 1.0e-4) * 2.0, differ), 1.0e-3);
	wb *= max(lerp(1.0, ea / (ea + eb + 1.0e-4) * 2.0, differ), 1.0e-3);
	float3 real = (a * wa + b * wb) / max(wa + wb, 1.0e-7);
	float3 margin = finish.x + finish.y * (hi - lo);
	real = clamp(real, lo - margin, hi + margin);
	float found = max(sure.x, sure.y);
	color = lerp(color, real, found);

	// ---- what is fixed on the screen, where it stands
	if(finish.w > 0.5)
	{
		float mask = texMask.SampleLevel(sampLinear, i.uv, 0).r;
		if(finish.w > 2.5)
			return float4(texCurrent.SampleLevel(sampPoint, i.uv, 0).rgb, 1.0);
		if(finish.w > 1.5)
			return float4(mask.rrr, 1.0);
		float3 was = texBeforeFull.SampleLevel(sampLinear, i.uv, 0).rgb, is = texCurrentFull.SampleLevel(sampLinear, i.uv, 0).rgb;
		// (the pixel around a letter: what passes behind it is not laid back with it)
		float3 change = abs(was - is);
		float same = 1.0 - smoothstep(more.x, more.y, max(change.r, max(change.g, change.b)));
		color = lerp(color, lerp(was, is, t), smoothstep(0.1, 0.6, mask) * same);
	}
	return float4(saturate(color), 1.0);
}
