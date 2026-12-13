// PS1 look: low resolution, 15-bit colour and the console's own 4x4 dither.
// Original work for PupShade, MIT licensed. A screen effect cannot add the
// wobbling vertices or warping textures; those come from the game's geometry.
#include "Retro.fxh"

uniform float Rows <
	ui_type = "slider"; ui_min = 120.0; ui_max = 480.0; ui_step = 1.0;
	ui_label = "Resolution"; ui_units = "lines";
	ui_tooltip = "How many pixel rows the picture has. The PS1 mostly ran 240.";
> = 240.0;

uniform int ColourBits <
	ui_type = "slider"; ui_min = 3; ui_max = 8;
	ui_label = "Colour depth"; ui_units = "bits";
	ui_tooltip = "Bits per channel. 5 is the PS1's 15-bit colour.";
> = 5;

uniform float Dither <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Dither";
	ui_tooltip = "The PS1's checker-like pattern that hides colour banding.";
> = 1.0;

uniform int Sampling <
	ui_type = "combo"; ui_items = "Average (text stays readable)\0Centre (crunchier)\0";
	ui_label = "Sampling";
	ui_tooltip = "How each big pixel picks its colour. Average keeps thin text and lines visible.";
> = 0;

float3 PS1PS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	const float2 grid = PupShadeRetro::Grid(Rows);
	// The PS1 GPU added this matrix (in 8-bit steps) before cutting to 5 bits.
	static const float4x4 kPs1Dither = float4x4(
		-4.0,  0.0, -3.0,  1.0,
		 2.0, -2.0,  3.0, -1.0,
		-3.0,  1.0, -4.0,  0.0,
		 3.0, -1.0,  2.0, -2.0);
	const int2 cell = int2(floor(uv * grid));
	const float3 colour = PupShadeRetro::CellColour(cell, grid, Sampling == 0);
	const float levels = exp2(float(ColourBits));
	// One 8-bit step is 1/8 of a 5-bit step; scale to the chosen depth.
	const float offset = kPs1Dither[cell.y % 4][cell.x % 4] * Dither * levels / 256.0;
	return PupShadeRetro::Quantize(colour, levels, offset);
}

technique PS1 < ui_label = "PS1"; ui_tooltip = "Low-res, 15-bit colour, PS1 dither."; >
{
	pass
	{
		VertexShader = PupShadeRetro::FullscreenVS;
		PixelShader = PS1PS;
	}
}
