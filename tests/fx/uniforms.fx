// Uniform layouts: scalars, vectors, arrays, matrices, integers, sources.
#include "common.fxh"

uniform int Mode < ui_type = "combo"; ui_items = "Off\0Soft\0Hard\0"; > = 2;
uniform bool Enabled < ui_label = "Enable"; > = true;
uniform float2 Offset < ui_type = "drag"; ui_min = -1.0; ui_max = 1.0; ui_step = 0.01; > = float2(0.25, -0.5);
uniform float Weights[3] = { 1.0, 2.0, 3.0 };
uniform float3x3 Mat = float3x3(1, 2, 3, 4, 5, 6, 7, 8, 9);
uniform uint Frames < source = "framecount"; >;
uniform float Wiggle < source = "pingpong"; min = 0.0; max = 1.0; step = 2.0; >;
uniform float Hidden < hidden = true; > = 4.0;

float4 UseAllPS(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	float m = mul(float3(1, 1, 1), Mat).x;
	return float4(Mode * 0.1 + Enabled + Offset.x + Weights[2] + m + Frames + Wiggle + Hidden, 0, 0, 1);
}
technique Uniforms { pass { VertexShader = PostProcessVS; PixelShader = UseAllPS; } }
