// Blocky: chunky square pixels, flat posterised colour, a bevel on every block
// and dark outlines where blocks change, for a voxel-game look. Original work
// for PupShade, MIT licensed.
#include "Retro.fxh"

uniform float Rows <
	ui_type = "slider"; ui_min = 60.0; ui_max = 360.0; ui_step = 1.0;
	ui_label = "Blocks"; ui_units = "rows";
	ui_tooltip = "Fewer rows means bigger blocks.";
> = 160.0;

uniform int Levels <
	ui_type = "slider"; ui_min = 3; ui_max = 32;
	ui_label = "Colour steps";
	ui_tooltip = "Shades per colour channel. Fewer is flatter.";
> = 10;

uniform float Saturation <
	ui_type = "slider"; ui_min = 0.0; ui_max = 2.0;
	ui_label = "Saturation";
> = 1.25;

uniform float Bevel <
	ui_type = "slider"; ui_min = 0.0; ui_max = 0.4;
	ui_label = "Bevel";
	ui_tooltip = "Light top-left and dark bottom-right edge on each block.";
> = 0.07;

uniform float Outline <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Outlines";
	ui_tooltip = "Darkens block edges where the colour jumps.";
> = 0.6;

uniform int Sampling <
	ui_type = "combo"; ui_items = "Average (text stays readable)\0Centre (crunchier)\0";
	ui_label = "Sampling";
	ui_tooltip = "How each big pixel picks its colour. Average keeps thin text and lines visible.";
> = 0;

float3 BlockColour(int2 cell, float2 grid)
{
	float3 colour = PupShadeRetro::CellColour(cell, grid, Sampling == 0);
	colour = lerp(PupShadeRetro::Luma(colour).xxx, colour, Saturation);
	return PupShadeRetro::Quantize(colour, float(Levels), 0.0);
}

float3 BlockyPS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	const float2 grid = PupShadeRetro::Grid(Rows);
	const int2 cell = int2(floor(uv * grid));
	const float2 inside = frac(uv * grid);
	// About one screen pixel of edge, whatever the block size.
	const float2 edge = grid / float2(BUFFER_WIDTH, BUFFER_HEIGHT) * 1.5;
	float3 colour = BlockColour(cell, grid);

	float shade = 0.0;
	if (inside.x < edge.x || inside.y < edge.y) shade += Bevel;
	if (inside.x > 1.0 - edge.x || inside.y > 1.0 - edge.y) shade -= Bevel;
	colour = saturate(colour * (1.0 + shade));

	// Outline on the right and bottom edge of a block whose neighbour differs.
	const float here = PupShadeRetro::Luma(colour);
	float jump = 0.0;
	if (inside.x > 1.0 - edge.x) jump = max(jump, abs(here - PupShadeRetro::Luma(BlockColour(cell + int2(1, 0), grid))));
	if (inside.y > 1.0 - edge.y) jump = max(jump, abs(here - PupShadeRetro::Luma(BlockColour(cell + int2(0, 1), grid))));
	return colour * (1.0 - Outline * smoothstep(0.08, 0.3, jump));
}

technique Blocky < ui_label = "Blocky"; ui_tooltip = "Chunky blocks, flat colour, bevels and outlines."; >
{
	pass
	{
		VertexShader = PupShadeRetro::FullscreenVS;
		PixelShader = BlockyPS;
	}
}
