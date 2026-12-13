// A texture loaded from a file (resized from 4x2), a mipmapped render
// target, blending into the back buffer and an sRGB read and write.
#include "common.fxh"

texture TintTex < source = "tint.png"; > { Width = 8; Height = 4; Format = RGBA8; };
sampler Tint { Texture = TintTex; };
texture MipTex { Width = 64; Height = 64; MipLevels = 4; Format = RGBA16F; };
sampler Mip { Texture = MipTex; };
sampler BackBufferSRGB { Texture = BackBufferTex; SRGBTexture = true; };

float4 FillPS(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	return tex2D(Tint, uv);
}
float4 BlendPS(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
	return float4(tex2Dlod(Mip, float4(uv, 0, 2)).rgb * tex2D(BackBufferSRGB, uv).rgb, 0.5);
}
technique Textured
{
	pass { VertexShader = PostProcessVS; PixelShader = FillPS; RenderTarget = MipTex; }
	pass
	{
		VertexShader = PostProcessVS; PixelShader = BlendPS;
		BlendEnable = true; SrcBlend = SRCALPHA; DestBlend = INVSRCALPHA;
		SRGBWriteEnable = true;
	}
}
