#version 450
// Copies the game's depth (any depth format, depth aspect) into the chain's
// R32_SFLOAT image, scaling when the game renders depth at another size.
// Raw values: linearising, reversing and flipping are left to the effects
// (ReShade.fxh reads the RESHADE_DEPTH_INPUT_* macros).

layout(binding = 0) uniform sampler2D game_depth;

layout(push_constant) uniform Params {
  vec2 inv_size;  // 1 / the chain's size
} params;

layout(location = 0) out float out_depth;

void main() {
  out_depth = texture(game_depth, gl_FragCoord.xy * params.inv_size).r;
}
