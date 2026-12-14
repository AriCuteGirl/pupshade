// N64 look: low resolution smoothed by bilinear filtering, 16-bit colour with
// dither, and a touch of the console's soft video blur. Original work for
// PupShade, MIT licensed.
#include "Retro.fxh"

uniform float Rows <
	ui_type = "slider"; ui_min = 120.0; ui_max = 480.0; ui_step = 1.0;
	ui_label = "Resolution"; ui_units = "lines";
> = 240.0;

uniform int ColourBits <
	ui_type = "slider"; ui_min = 3; ui_max = 8;
	ui_label = "Colour depth"; ui_units = "bits";
> = 5;

uniform float Dither <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Dither";
> = 0.6;

uniform float Softness <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Smoothing";
	ui_tooltip = "0 keeps pixels sharp; 1 is the full N64 bilinear smear.";
> = 1.0;

uniform int Sampling <
	ui_type = "combo"; ui_items = "Average (text stays readable)\0Centre (crunchier)\0";
	ui_label = "Sampling";
	ui_tooltip = "How each big pixel picks its colour. Average keeps thin text and lines visible.";
> = 0;

// One low-res pixel: sampled at its centre, then cut to the colour depth with
// a dither that stays put on that pixel.
float3 LowResTexel(int2 cell, float2 grid)
{
	cell = clamp(cell, int2(0, 0), int2(grid) - 1);
	const float3 colour = PupShadeRetro::CellColour(cell, grid, Sampling == 0);
	const float levels = exp2(float(ColourBits));
	return PupShadeRetro::Quantize(colour, levels, PupShadeRetro::Bayer4(cell) * Dither);
}

float3 N64PS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	const float2 grid = PupShadeRetro::Grid(Rows);
	const float2 at = uv * grid - 0.5;
	const int2 base = int2(floor(at));
	const float2 blend = lerp(step(0.5, frac(at)), frac(at), Softness);
	const float3 top = lerp(LowResTexel(base, grid), LowResTexel(base + int2(1, 0), grid), blend.x);
	const float3 bottom = lerp(LowResTexel(base + int2(0, 1), grid), LowResTexel(base + int2(1, 1), grid), blend.x);
	return lerp(top, bottom, blend.y);
}

technique N64 < ui_label = "N64"; ui_tooltip = "Low-res with bilinear smear and 16-bit colour."; >
{
	pass
	{
		VertexShader = PupShadeRetro::FullscreenVS;
		PixelShader = N64PS;
	}
}
