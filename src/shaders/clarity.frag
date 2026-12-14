#version 450
// "Clarity": contrast-adaptive sharpening followed by vibrance.
//
// Sharpening uses the cross neighbourhood and backs off where local contrast
// is already high, so edges do not ring and noise is not amplified. Vibrance
// raises saturation of muted colours more than of already saturated ones.

layout(binding = 0) uniform sampler2D frame;

layout(push_constant) uniform Params {
  float sharpen;   // 0..1
  float vibrance;  // -1..1
  uint box_count;  // HUD boxes in use
  float split;     // compare: 0..1 shows the game's own picture left of it; < 0 off
  vec4 boxes[7];  // left, top, right, bottom in 0..1: the game's own pixels stay
} params;

layout(location = 0) out vec4 out_color;

vec4 load(ivec2 pos) {
  const ivec2 last = textureSize(frame, 0) - 1;
  return texelFetch(frame, clamp(pos, ivec2(0), last), 0);
}

void main() {
  // The render pass loads the game's frame, so skipping a pixel keeps its HUD.
  const vec2 uv = gl_FragCoord.xy / vec2(textureSize(frame, 0));
  if (params.split >= 0.0) {
    // A 2px light line with a soft dark edge, readable on any scene.
    const float distance = abs(gl_FragCoord.x - params.split * float(textureSize(frame, 0).x));
    if (distance < 1.0) {
      out_color = vec4(1.0);
      return;
    }
    if (distance < 2.5) {
      out_color = vec4(vec3(0.0), 1.0);
      return;
    }
    if (uv.x < params.split) discard;
  }
  for (uint i = 0; i < params.box_count; ++i) {
    const vec4 box = params.boxes[i];
    if (all(greaterThanEqual(uv, box.xy)) && all(lessThan(uv, box.zw))) discard;
  }
  const ivec2 pos = ivec2(gl_FragCoord.xy);
  const vec4 center = load(pos);
  const vec3 up = load(pos + ivec2(0, -1)).rgb;
  const vec3 left = load(pos + ivec2(-1, 0)).rgb;
  const vec3 right = load(pos + ivec2(1, 0)).rgb;
  const vec3 down = load(pos + ivec2(0, 1)).rgb;

  const vec3 lo = min(center.rgb, min(min(up, left), min(right, down)));
  const vec3 hi = max(center.rgb, max(max(up, left), max(right, down)));
  // Headroom to clipping, relative to the brightest neighbour: 0 at full contrast.
  const vec3 headroom = sqrt(clamp(min(lo, 1.0 - hi) / max(hi, vec3(1e-5)), 0.0, 1.0));
  const vec3 weight = headroom * (-1.0 / mix(8.0, 5.0, params.sharpen));
  vec3 color = (center.rgb + (up + left + right + down) * weight) / (1.0 + 4.0 * weight);
  color = mix(center.rgb, color, step(1e-3, params.sharpen));

  const float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
  const float saturation = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));
  color = mix(vec3(luma), color, 1.0 + params.vibrance * (1.0 - saturation));

  out_color = vec4(clamp(color, 0.0, 1.0), center.a);
}
