// Horror: a cold, drained, dark look with fog that swallows the distance,
// heavy edges, living film grain and an optional dying-bulb flicker.
// Original work for PupShade, MIT licensed. Uses depth for the fog when the
// game's depth is found (Settings > Depth); without it the fog stays off.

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

uniform float Drain <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Colour drain";
	ui_tooltip = "How much colour is pulled out. Reds survive a little longer, like blood.";
> = 0.6;

uniform float Darkness <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Darkness";
	ui_tooltip = "Lowers the light and crushes the shadows.";
> = 0.5;

uniform float3 ShadowTint <
	ui_type = "color"; ui_label = "Shadow tint";
	ui_tooltip = "The colour that creeps into dark areas.";
> = float3(0.20, 0.42, 0.40);

uniform float Fog <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Fog";
	ui_tooltip = "Dark fog that eats the distance. Needs depth.";
> = 0.55;

uniform float FogStart <
	ui_type = "slider"; ui_min = 0.0; ui_max = 0.2; ui_step = 0.001;
	ui_label = "Fog distance";
	ui_tooltip = "Lower brings the fog closer.";
> = 0.02;

uniform float Vignette <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Vignette";
> = 0.7;

uniform float Grain <
	ui_type = "slider"; ui_min = 0.0; ui_max = 0.3;
	ui_label = "Film grain";
> = 0.08;

uniform float Fringe <
	ui_type = "slider"; ui_min = 0.0; ui_max = 4.0;
	ui_label = "Edge fringe";
	ui_units = "px";
	ui_tooltip = "Colour split towards the screen's edges, like a cheap lens.";
> = 1.5;

uniform float Flicker <
	ui_type = "slider"; ui_min = 0.0; ui_max = 1.0;
	ui_label = "Flicker";
	ui_tooltip = "A failing light bulb. 0 turns it off.";
> = 0.15;

uniform float Timer < source = "timer"; >;

namespace PupShadeHorror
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

	// 0 at the camera, 1 at the far plane (ReShade.fxh's formula).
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

	float Hash(float2 p)
	{
		return frac(sin(dot(p, float2(12.9898, 78.233))) * 43758.5453);
	}

	float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

	float3 HorrorPS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target
	{
		// Colour fringe grows towards the edges.
		const float2 from_centre = uv - 0.5;
		const float2 shift = from_centre * dot(from_centre, from_centre) * 4.0 * Fringe * BUFFER_RCP_WIDTH * 2.0;
		float3 colour;
		colour.r = tex2D(BackBuffer, uv - shift).r;
		colour.g = tex2D(BackBuffer, uv).g;
		colour.b = tex2D(BackBuffer, uv + shift).b;

		// Drain the colour, letting strong reds keep a little of theirs.
		const float luma = Luma(colour);
		const float redness = saturate((colour.r - max(colour.g, colour.b)) * 2.0);
		colour = lerp(colour, luma.xxx, Drain * (1.0 - redness * 0.6));

		// Darker overall, shadows crushed, a cold tint creeping into them.
		colour *= 1.0 - Darkness * 0.35;
		colour = colour / (1.0 + colour * Darkness * 0.9);  // highlights lose their glare
		colour = pow(max(colour, 0.0), 1.0 + Darkness * 0.6);
		const float shadow = 1.0 - smoothstep(0.0, 0.45, Luma(colour));
		colour = lerp(colour, colour * (ShadowTint * 2.0), shadow * 0.5);

		// Fog where the game drew something; the sky (and no depth at all) is left alone.
		const float depth = LinearDepth(uv);
		if (depth < 0.999)
		{
			const float amount = Fog * smoothstep(FogStart * 0.25, FogStart * 4.0, depth);
			colour = lerp(colour, ShadowTint * 0.06, amount);
		}

		// Oval vignette, then flicker and grain on top of everything.
		const float2 oval = from_centre * float2(BUFFER_WIDTH * BUFFER_RCP_HEIGHT, 1.0) * 0.85;
		colour *= lerp(1.0, smoothstep(0.85, 0.15, length(oval)), Vignette);

		const float t = Timer * 0.001;
		const float wobble = Hash(floor(t * 12.0).xx);
		const float dip = step(0.92, Hash(floor(t * 6.0).xx + 3.7)) * 0.6;
		colour *= 1.0 - Flicker * (wobble * 0.15 + dip);

		const float noise = Hash(uv * float2(BUFFER_WIDTH, BUFFER_HEIGHT) + frac(t) * 1000.0) - 0.5;
		colour += noise * Grain * (0.5 + shadow);
		return saturate(colour);
	}
}

technique Horror <
	ui_label = "Horror";
	ui_tooltip = "Cold, drained and dark, with fog in the distance, grain and a flickering light.";
>
{
	pass
	{
		VertexShader = PupShadeHorror::FullscreenVS;
		PixelShader = PupShadeHorror::HorrorPS;
	}
}
