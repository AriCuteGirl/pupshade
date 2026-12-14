// Handheld: four shades with ordered dither on a low-res grid, like an early
// handheld's screen, with a choice of palettes. Original work for PupShade,
// MIT licensed.
#include "Retro.fxh"

uniform float Rows <
	ui_type = "slider"; ui_min = 72.0; ui_max = 288.0; ui_step = 1.0;
	ui_label = "Resolution"; ui_units = "lines";
> = 144.0;

uniform int Palette <
	ui_type = "combo";
	ui_items = "Pea green\0Pocket grey\0Bubblegum pink\0Midnight\0";
	ui_label = "Palette";
> = 0;

uniform float Contrast <
	ui_type = "slider"; ui_min = 0.5; ui_max = 2.0;
	ui_label = "Contrast";
> = 1.15;

uniform float Dither <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Dither";
> = 0.8;

uniform float Grid <
	ui_type = "slider"; ui_min = 0.0; ui_max = 0.5;
	ui_label = "Pixel grid";
	ui_tooltip = "Faint lines between pixels, like an LCD.";
> = 0.15;

uniform int Sampling <
	ui_type = "combo"; ui_items = "Average (text stays readable)\0Centre (crunchier)\0";
	ui_label = "Sampling";
	ui_tooltip = "How each big pixel picks its colour. Average keeps thin text and lines visible.";
> = 0;

float3 Shade(int index)
{
	// Darkest to lightest, four per palette.
	static const float3 kPalettes[16] = {
		float3(0.059, 0.220, 0.059), float3(0.188, 0.384, 0.188), float3(0.545, 0.675, 0.059), float3(0.608, 0.737, 0.059),
		float3(0.110, 0.110, 0.102), float3(0.333, 0.341, 0.310), float3(0.635, 0.647, 0.596), float3(0.847, 0.855, 0.812),
		float3(0.239, 0.078, 0.184), float3(0.592, 0.204, 0.447), float3(0.957, 0.533, 0.737), float3(1.000, 0.890, 0.937),
		float3(0.035, 0.039, 0.106), float3(0.153, 0.204, 0.420), float3(0.431, 0.592, 0.792), float3(0.835, 0.902, 0.965)
	};
	return kPalettes[clamp(Palette, 0, 3) * 4 + clamp(index, 0, 3)];
}

float3 HandheldPS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	const float2 grid = PupShadeRetro::Grid(Rows);
	const int2 cell = int2(floor(uv * grid));
	const float3 colour = PupShadeRetro::CellColour(cell, grid, Sampling == 0);
	const float luma = saturate((PupShadeRetro::Luma(colour) - 0.5) * Contrast + 0.5);
	const int index = int(floor(luma * 3.0 + 0.5 + PupShadeRetro::Bayer4(cell) * Dither));
	float3 result = Shade(index);

	const float2 inside = frac(uv * grid);
	const float2 hairline = grid / float2(BUFFER_WIDTH, BUFFER_HEIGHT);
	if (inside.x < hairline.x || inside.y < hairline.y) result = lerp(result, Shade(0), Grid);
	return result;
}

technique Handheld < ui_label = "Handheld"; ui_tooltip = "Four shades, dithered, with palettes."; >
{
	pass
	{
		VertexShader = PupShadeRetro::FullscreenVS;
		PixelShader = HandheldPS;
	}
}
