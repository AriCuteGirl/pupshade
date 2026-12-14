// PupShade retro pack: shared pieces. Original work, MIT licensed like PupShade.
#pragma once

namespace PupShadeRetro
{
	texture BackBufferTex : COLOR;
	// Point sampling: the retro looks are made of hard-edged pixels.
	sampler BackBuffer { Texture = BackBufferTex; MinFilter = POINT; MagFilter = POINT; MipFilter = POINT; };

	void FullscreenVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 uv : TEXCOORD)
	{
		uv.x = (id == 2) ? 2.0 : 0.0;
		uv.y = (id == 1) ? 2.0 : 0.0;
		position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
	}

	// A grid `rows` tall with square cells across the screen's aspect ratio.
	float2 Grid(float rows)
	{
		return float2(round(rows * BUFFER_WIDTH / BUFFER_HEIGHT), rows);
	}

	// The centre of the grid cell `uv` falls in.
	float2 CellCentre(float2 uv, float2 grid)
	{
		return (floor(uv * grid) + 0.5) / grid;
	}

	// The colour of one grid cell. Averaging 4x4 points across it keeps thin
	// details such as HUD text (they turn into soft grey pixels instead of
	// vanishing); one centre sample is crunchier and drops them.
	float3 CellColour(int2 cell, float2 grid, bool average)
	{
		cell = clamp(cell, int2(0, 0), int2(grid) - 1);
		if (!average)
			return tex2Dlod(BackBuffer, float4((float2(cell) + 0.5) / grid, 0.0, 0.0)).rgb;
		float3 sum = 0.0;
		[unroll] for (int y = 0; y < 4; ++y)
			[unroll] for (int x = 0; x < 4; ++x)
				sum += tex2Dlod(BackBuffer, float4((float2(cell) + (float2(x, y) + 0.5) / 4.0) / grid, 0.0, 0.0)).rgb;
		return sum / 16.0;
	}

	// 4x4 ordered dither, -0.5 to 0.5 (Bayer).
	float Bayer4(int2 cell)
	{
		static const float4x4 kBayer = float4x4(
			 0.0,  8.0,  2.0, 10.0,
			12.0,  4.0, 14.0,  6.0,
			 3.0, 11.0,  1.0,  9.0,
			15.0,  7.0, 13.0,  5.0);
		return (kBayer[cell.y % 4][cell.x % 4] + 0.5) / 16.0 - 0.5;
	}

	// Rounds each channel down to `levels` steps after adding `offset` (in steps).
	float3 Quantize(float3 colour, float levels, float3 offset)
	{
		const float top = levels - 1.0;
		return saturate(floor(saturate(colour) * top + 0.5 + offset) / top);
	}

	float Luma(float3 colour)
	{
		return dot(colour, float3(0.2126, 0.7152, 0.0722));
	}
}
