// Two passes through a private render target, with UI-annotated uniforms.
#include "common.fxh"

#if __RESHADE__ < 40000
	#error "version macro missing"
#endif

uniform float Strength <
	ui_type = "slider";
	ui_min = 0.0; ui_max = 2.0;
	ui_label = "Strength";
> = 0.5;

uniform float3 Tint < ui_type = "color"; > = float3(1.0, 0.8, 0.9);
uniform float Timer < source = "timer"; >;

texture HalfTex { Width = BUFFER_WIDTH / 2; Height = BUFFER_HEIGHT / 2; Format = RGBA8; };
sampler Half { Texture = HalfTex; };

float4 DownPS(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	return tex2D(BackBuffer, uv);
}

float4 CombinePS(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	float3 c = lerp(tex2D(BackBuffer, uv).rgb, tex2D(Half, uv).rgb * Tint, Strength);
	return float4(c + sin(Timer) * 0.0, 1.0);
}

technique TwoPass < ui_label = "Two pass"; >
{
	pass Down { VertexShader = PostProcessVS; PixelShader = DownPS; RenderTarget = HalfTex; }
	pass Combine { VertexShader = PostProcessVS; PixelShader = CombinePS; }
}
