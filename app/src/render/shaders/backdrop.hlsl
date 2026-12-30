// The still picture behind the interface: the last picture of the game, or another the user
// chose, filling the window, darkened where the page's texts stand.
//
// PSSoft  : the picture brought down and blurred, for the pages that cover it with text
// PSStill : the window's whole picture
// PSShade : the darkening alone, laid over a picture the video path has drawn

cbuffer Params : register(b0) // (as large as the one of video.hlsl, with names of its own)
{
	float4 srcSize; // xy: size of the texture sampled as tex0, zw: 1 / size
	float4 dstSize; // xy: size of the render target, zw: 1 / size
	float4 cover;   // from a place in the window to the same in the picture: xy: scale, zw: offset
	float4 ink;     // rgb: the colour it is darkened with, w: how much of it everywhere, 0..1
	float4 left;    // how much from the left edge: x at the edge, y at the distance z, none at w
	float4 right;   // (distances in shares of the window), then from the three other edges
	float4 top;
	float4 bottom;
	float4 axis;    // soft: xy: from one sample to the next
	float4 blend;   // x: share of this picture over the one before (1: alone), y: blur 0..1, z: colour kept 0..1
	float4 spare0;
	float4 spare1;
};

Texture2D tex0 : register(t0); // the picture
Texture2D tex1 : register(t1); // the same, soft
Texture2D tex2 : register(t2); // what the window showed before
SamplerState sampLinear : register(s0);
SamplerState sampPoint : register(s1);

struct VSOut
{
	float4 pos : SV_Position;
	float2 uv : TEXCOORD0;
};

// Catmull-Rom filtering with 9 bilinear fetches (as in video.hlsl).
float3 SampleSharp(Texture2D tex, float2 uv, float2 size)
{
	float2 place = uv * size;
	float2 centre = floor(place - 0.5) + 0.5;
	float2 f = place - centre;
	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	float2 w3 = f * f * (-0.5 + 0.5 * f);
	float2 w12 = w1 + w2;
	float2 p0 = (centre - 1.0) / size;
	float2 p12 = (centre + w2 / w12) / size;
	float2 p3 = (centre + 2.0) / size;
	float3 sum = 0;
	sum += tex.SampleLevel(sampLinear, float2(p0.x, p0.y), 0).rgb * w0.x * w0.y;
	sum += tex.SampleLevel(sampLinear, float2(p12.x, p0.y), 0).rgb * w12.x * w0.y;
	sum += tex.SampleLevel(sampLinear, float2(p3.x, p0.y), 0).rgb * w3.x * w0.y;
	sum += tex.SampleLevel(sampLinear, float2(p0.x, p12.y), 0).rgb * w0.x * w12.y;
	sum += tex.SampleLevel(sampLinear, float2(p12.x, p12.y), 0).rgb * w12.x * w12.y;
	sum += tex.SampleLevel(sampLinear, float2(p3.x, p12.y), 0).rgb * w3.x * w12.y;
	sum += tex.SampleLevel(sampLinear, float2(p0.x, p3.y), 0).rgb * w0.x * w3.y;
	sum += tex.SampleLevel(sampLinear, float2(p12.x, p3.y), 0).rgb * w12.x * w3.y;
	sum += tex.SampleLevel(sampLinear, float2(p3.x, p3.y), 0).rgb * w3.x * w3.y;
	return saturate(sum);
}

// A small picture enlarged many times without its pixels showing: the cubic B-spline.
float3 SampleSmooth(Texture2D tex, float2 uv, float2 size)
{
	float2 place = uv * size - 0.5;
	float2 f = frac(place);
	float2 base = floor(place);
	float2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
	float2 w1 = (4.0 + f * f * (3.0 * f - 6.0)) / 6.0;
	float2 w2 = (4.0 + (1.0 - f) * (1.0 - f) * (3.0 * (1.0 - f) - 6.0)) / 6.0;
	float2 w3 = f * f * f / 6.0;
	float2 g0 = w0 + w1, g1 = w2 + w3;
	float2 a = (base - 0.5 + w1 / g0) / size;
	float2 b = (base + 1.5 + w3 / g1) / size;
	return g0.y * (g0.x * tex.SampleLevel(sampLinear, float2(a.x, a.y), 0).rgb + g1.x * tex.SampleLevel(sampLinear, float2(b.x, a.y), 0).rgb)
		+ g1.y * (g0.x * tex.SampleLevel(sampLinear, float2(a.x, b.y), 0).rgb + g1.x * tex.SampleLevel(sampLinear, float2(b.x, b.y), 0).rgb);
}

// How much an edge darkens at this distance from it. (Eased at its far end: a straight ramp
// shows as a line where it stops.)
float Edge(float4 e, float distance)
{
	if(e.w <= 0.0 || distance >= e.w)
		return 0.0;
	if(distance < e.z)
		return lerp(e.x, e.y, distance / e.z);
	float t = (e.w - distance) / max(e.w - e.z, 1e-4);
	return e.y * t * t * (3.0 - 2.0 * t);
}

// What goes through all of it, 0..1.
float Through(float2 uv)
{
	return (1.0 - ink.w) * (1.0 - Edge(left, uv.x)) * (1.0 - Edge(right, 1.0 - uv.x)) * (1.0 - Edge(top, uv.y)) * (1.0 - Edge(bottom, 1.0 - uv.y));
}

// Two uneven steps of 8 bits, in no pattern the eye finds: dark gradients show their steps otherwise.
float Grain(float2 pos)
{
	float a = frac(52.9829189 * frac(dot(pos, float2(0.06711056, 0.00583715))));
	float b = frac(52.9829189 * frac(dot(pos + 71.37, float2(0.00583715, 0.06711056))));
	return (a + b - 1.0) / 255.0;
}

float4 PSSoft(VSOut i) : SV_Target
{
	if(axis.x == 0.0 && axis.y == 0.0)
	{
		// (brought down first: sixteen samples of the picture for each of these)
		float3 sum = 0;
		[unroll] for(int y = 0; y < 4; y++)
			[unroll] for(int x = 0; x < 4; x++)
				sum += tex0.SampleLevel(sampLinear, i.uv + (float2(x, y) - 1.5) * 0.25 * dstSize.zw, 0).rgb;
		return float4(sum / 16.0, 1.0);
	}
	float3 sum = 0;
	float weight = 0;
	[unroll] for(int k = -8; k <= 8; k++)
	{
		float w = exp(-0.5 * k * k / 16.0);
		sum += tex0.SampleLevel(sampLinear, i.uv + axis.xy * k, 0).rgb * w;
		weight += w;
	}
	return float4(sum / weight, 1.0);
}

float4 PSStill(VSOut i) : SV_Target
{
	float2 uv = i.uv * cover.xy + cover.zw;
	float3 colour = 0;
	if(blend.y < 1.0)
		colour = SampleSharp(tex0, uv, srcSize.xy);
	if(blend.y > 0.0)
	{
		float2 size;
		tex1.GetDimensions(size.x, size.y);
		colour = lerp(colour, SampleSmooth(tex1, uv, size), blend.y);
	}
	colour = lerp(dot(colour, float3(0.2126, 0.7152, 0.0722)).xxx, colour, blend.z);
	colour = lerp(ink.rgb, colour, Through(i.uv));
	if(blend.x < 1.0)
		colour = lerp(tex2.SampleLevel(sampPoint, i.uv, 0).rgb, colour, blend.x);
	return float4(colour + Grain(i.pos.xy), 1.0);
}

float4 PSShade(VSOut i) : SV_Target
{
	return float4(ink.rgb, 1.0 - Through(i.uv));
}
