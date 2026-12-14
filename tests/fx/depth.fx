#include "common.fxh"
texture DepthTex : DEPTH;
sampler Depth { Texture = DepthTex; };
float4 ShowDepthPS(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	return tex2D(Depth, uv).rrrr;
}
technique ShowDepth { pass { VertexShader = PostProcessVS; PixelShader = ShowDepthPS; } }
