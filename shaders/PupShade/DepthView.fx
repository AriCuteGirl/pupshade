// Depth View: shows the game's depth so you can check PupShade found it and
// set it up right (Settings > Depth). Near things should be dark, far things
// bright, the sky white, and the shapes should line up with the picture.
// Original work for PupShade, MIT licensed.

// Set by PupShade from Settings > Depth; the fallbacks match ReShade.fxh.
#ifndef RESHADE_DEPTH_INPUT_IS_REVERSED
	#define RESHADE_DEPTH_INPUT_IS_REVERSED 1
#endif
#ifndef RESHADE_DEPTH_INPUT_IS_UPSIDE_DOWN
	#define RESHADE_DEPTH_INPUT_IS_UPSIDE_DOWN 0
#endif
#ifndef RESHADE_DEPTH_INPUT_IS_LOGARITHMIC
	#define RESHADE_DEPTH_INPUT_IS_LOGARITHMIC 0
#endif
#ifndef RESHADE_DEPTH_LINEARIZATION_FAR_PLANE
	#define RESHADE_DEPTH_LINEARIZATION_FAR_PLANE 1000.0
#endif

uniform int View <
	ui_type = "combo"; ui_items = "Depth\0Split: game left, depth right\0Raw depth (no settings applied)\0";
	ui_label = "Show";
	ui_tooltip = "Split helps check the depth lines up with the picture. Raw ignores Settings > Depth.";
> = 0;

uniform float Contrast <
	ui_type = "slider"; ui_min = 0.1; ui_max = 4.0; ui_step = 0.05;
	ui_label = "Contrast";
	ui_tooltip = "Lower brings out detail near the camera.";
> = 1.0;

namespace PupShadeDepthView
{
	texture BackBufferTex : COLOR;
	sampler BackBuffer { Texture = BackBufferTex; };
	texture DepthTex : DEPTH;
	sampler Depth { Texture = DepthTex; MinFilter = POINT; MagFilter = POINT; MipFilter = POINT; };

	void FullscreenVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 uv : TEXCOORD)
	{
		uv.x = (id == 2) ? 2.0 : 0.0;
		uv.y = (id == 1) ? 2.0 : 0.0;
		position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
	}

	// 0 at the camera, 1 at the far plane, the same way ReShade.fxh does it.
	float LinearDepth(float2 uv)
	{
#if RESHADE_DEPTH_INPUT_IS_UPSIDE_DOWN
		uv.y = 1.0 - uv.y;
#endif
		float depth = tex2Dlod(Depth, float4(uv, 0.0, 0.0)).x;
#if RESHADE_DEPTH_INPUT_IS_LOGARITHMIC
		const float c = 0.01;
		depth = (exp(depth * log(c + 1.0)) - 1.0) / c;
#endif
#if RESHADE_DEPTH_INPUT_IS_REVERSED
		depth = 1.0 - depth;
#endif
		const float far_plane = RESHADE_DEPTH_LINEARIZATION_FAR_PLANE;
		return depth / (far_plane - depth * (far_plane - 1.0));
	}

	float3 DepthViewPS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target
	{
		if (View == 1 && uv.x < 0.5)
			return tex2D(BackBuffer, uv).rgb;
		const float depth = View == 2 ? tex2Dlod(Depth, float4(uv, 0.0, 0.0)).x : LinearDepth(uv);
		return pow(saturate(depth), 1.0 / Contrast).xxx;
	}
}

technique DepthView <
	ui_label = "Depth View";
	ui_tooltip = "Shows the game's depth. Use it to check Settings > Depth, then remove it.";
>
{
	pass
	{
		VertexShader = PupShadeDepthView::FullscreenVS;
		PixelShader = PupShadeDepthView::DepthViewPS;
	}
}
