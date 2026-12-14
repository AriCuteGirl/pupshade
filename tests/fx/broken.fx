float4 BadPS(float4 pos : SV_Position) : SV_Target
{
	return undefined_thing;
}
technique Bad { pass { PixelShader = BadPS; } }
