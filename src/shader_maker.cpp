#include "shader_maker.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <system_error>

#include "fx_catalog.hpp"  // data_dir
#include "settings.hpp"    // write_atomic, read_small_file

#define TOML_ENABLE_FORMATTERS 0
#include <toml.hpp>

namespace pupshade::maker {
namespace {

constexpr size_t kMaxBlocks = 40;
constexpr float kNodeGap = 230.0f;  // canvas spacing when a list becomes a graph
constexpr std::string_view kRecipePrefix = "//@ ";

// Shared pieces of every generated file. `px` is one pixel in uv units.
constexpr const char* kHeader = R"(
namespace PupMaker
{
	texture BackTex : COLOR;
	sampler Back { Texture = BackTex; };
	sampler BackPoint { Texture = BackTex; MinFilter = POINT; MagFilter = POINT; MipFilter = POINT; };

	void FullscreenVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 uv : TEXCOORD)
	{
		uv.x = (id == 2) ? 2.0 : 0.0;
		uv.y = (id == 1) ? 2.0 : 0.0;
		position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
	}

	float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
	float Hash(float2 p) { return frac(sin(dot(p, float2(12.9898, 78.233))) * 43758.5453); }
)";

// Only in files with a depth block: declaring DEPTH makes PupShade feed depth.
constexpr const char* kDepthHelpers = R"(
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
namespace PupMaker
{
	texture DepthTex : DEPTH;
	sampler Depth { Texture = DepthTex; MinFilter = POINT; MagFilter = POINT; MipFilter = POINT; };

	// 0 at the camera, 1 at the far plane (ReShade.fxh's formula).
	float LinearDepth(float2 uv)
	{
#if RESHADE_DEPTH_INPUT_IS_UPSIDE_DOWN
		uv.y = 1.0 - uv.y;
#endif
		float depth = tex2Dlod(Depth, float4(uv, 0.0, 0.0)).x;
#if RESHADE_DEPTH_INPUT_IS_LOGARITHMIC
		depth = (exp(depth * log(1.01)) - 1.0) / 0.01;
#endif
#if RESHADE_DEPTH_INPUT_IS_REVERSED
		depth = 1.0 - depth;
#endif
		const float far_plane = RESHADE_DEPTH_LINEARIZATION_FAR_PLANE;
		return depth / (far_plane - depth * (far_plane - 1.0));
	}
}
)";

const std::vector<BlockDef>& definitions() {
  using enum ParamKind;
  static const std::vector<BlockDef> kBlocks = {
      {"exposure",
       "Exposure",
       "Brighter or darker, like a camera.",
       BlockKind::Colour,
       {{"Stops", "Stops", Slider, -3.0f, 3.0f, 0.0f, {0.0f}}},
       "c *= exp2({Stops});"},
      {"contrast",
       "Contrast",
       "Pushes darks and lights apart.",
       BlockKind::Colour,
       {{"Amount", "Amount", Slider, 0.0f, 2.0f, 0.0f, {1.2f}}},
       "c = saturate((c - 0.5) * {Amount} + 0.5);"},
      {"saturation",
       "Saturation",
       "More or less colour, down to grey.",
       BlockKind::Colour,
       {{"Amount", "Amount", Slider, 0.0f, 2.0f, 0.0f, {1.2f}}},
       "c = max(lerp(Luma(c).xxx, c, {Amount}), 0.0);"},
      {"tint",
       "Tint",
       "Colours the whole picture.",
       BlockKind::Colour,
       {{"Colour", "Colour", Colour, 0.0f, 1.0f, 0.0f, {1.0f, 0.85f, 0.7f}},
        {"Strength", "Strength", Slider, 0.0f, 1.0f, 0.0f, {0.4f}}},
       "c = lerp(c, c * {Colour} * (1.0 / max(Luma({Colour}), 0.05)), {Strength});"},
      {"split_tone",
       "Split tone",
       "Two colours: shadows and lights.",
       BlockKind::Colour,
       {{"Shadows", "Shadows", Colour, 0.0f, 1.0f, 0.0f, {0.2f, 0.45f, 0.55f}},
        {"Lights", "Lights", Colour, 0.0f, 1.0f, 0.0f, {1.0f, 0.75f, 0.5f}},
        {"Strength", "Strength", Slider, 0.0f, 1.0f, 0.0f, {0.35f}}},
       "const float l = Luma(c);\n"
       "c = lerp(c, c * {Shadows} * 2.0, (1.0 - smoothstep(0.0, 0.5, l)) * {Strength});\n"
       "c = lerp(c, c * {Lights} * 1.4, smoothstep(0.5, 1.0, l) * {Strength});"},
      {"posterize",
       "Posterize",
       "Fewer colour steps, retro look.",
       BlockKind::Colour,
       {{"Levels", "Levels", Slider, 2.0f, 32.0f, 1.0f, {8.0f}}},
       "c = floor(c * {Levels} + 0.5) / {Levels};"},
      {"vignette",
       "Vignette",
       "Darkens the edges.",
       BlockKind::Colour,
       {{"Strength", "Strength", Slider, 0.0f, 1.0f, 0.0f, {0.5f}},
        {"Size", "Size", Slider, 0.0f, 1.0f, 0.0f, {0.5f}}},
       "const float2 d = (uv - 0.5) * float2(BUFFER_WIDTH * BUFFER_RCP_HEIGHT, 1.0);\n"
       "c *= lerp(1.0, smoothstep({Size} + 0.45, {Size} - 0.35, length(d)), {Strength});"},
      {"grain",
       "Film grain",
       "Moving noise, like film.",
       BlockKind::Colour,
       {{"Amount", "Amount", Slider, 0.0f, 0.3f, 0.0f, {0.06f}}},
       "c += (Hash(uv * float2(BUFFER_WIDTH, BUFFER_HEIGHT) + frac(Timer * 0.001) * 1000.0) - 0.5) * "
       "{Amount};"},
      {"scanlines",
       "Scanlines",
       "Dark lines like an old TV.",
       BlockKind::Colour,
       {{"Strength", "Strength", Slider, 0.0f, 1.0f, 0.0f, {0.3f}},
        {"Lines", "Lines", Slider, 120.0f, 1080.0f, 1.0f, {360.0f}}},
       "c *= 1.0 - {Strength} * (0.5 + 0.5 * sin(uv.y * {Lines} * 3.14159265));"},
      {"sharpen",
       "Sharpen",
       "Crisper edges and detail.",
       BlockKind::Sample,
       {{"Amount", "Amount", Slider, 0.0f, 1.0f, 0.0f, {0.5f}}},
       "const float3 around = (tex2D(Back, uv + float2(px.x, 0.0)).rgb + tex2D(Back, uv - float2(px.x, "
       "0.0)).rgb +\n"
       "                       tex2D(Back, uv + float2(0.0, px.y)).rgb + tex2D(Back, uv - float2(0.0, "
       "px.y)).rgb) * 0.25;\n"
       "c = saturate(c + (c - around) * {Amount} * 2.0);"},
      {"blur",
       "Blur",
       "Soft, out of focus.",
       BlockKind::Sample,
       {{"Radius", "Radius", Slider, 0.0f, 8.0f, 0.0f, {2.0f}}},
       "float3 sum = 0.0;\n"
       "for (int y = -2; y <= 2; ++y)\n"
       "\tfor (int x = -2; x <= 2; ++x)\n"
       "\t\tsum += tex2Dlod(Back, float4(uv + float2(x, y) * {Radius} * 0.5 * px, 0.0, 0.0)).rgb;\n"
       "c = sum / 25.0;"},
      {"glow",
       "Glow",
       "Bright things bleed light.",
       BlockKind::Sample,
       {{"Amount", "Amount", Slider, 0.0f, 1.0f, 0.0f, {0.4f}},
        {"Threshold", "Threshold", Slider, 0.0f, 1.0f, 0.0f, {0.7f}},
        {"Radius", "Radius", Slider, 1.0f, 24.0f, 0.0f, {8.0f}}},
       "float3 sum = 0.0;\n"
       "for (int i = 0; i < 12; ++i)\n"
       "{\n"
       "\tconst float angle = i * 0.5235988;\n"
       "\tfor (int r = 1; r <= 2; ++r)\n"
       "\t{\n"
       "\t\tconst float3 s = tex2Dlod(Back, float4(uv + float2(cos(angle), sin(angle)) * r * {Radius} * px, "
       "0.0, 0.0)).rgb;\n"
       "\t\tsum += max(s - {Threshold}, 0.0);\n"
       "\t}\n"
       "}\n"
       "c = saturate(c + sum / 24.0 * {Amount} * 4.0);"},
      {"fringe",
       "Colour fringe",
       "Red and blue split at the edges.",
       BlockKind::Sample,
       {{"Strength", "Strength", Slider, 0.0f, 8.0f, 0.0f, {2.0f}}},
       "const float2 d = (uv - 0.5) * {Strength} * px * 2.0;\n"
       "c = float3(tex2D(Back, uv - d).r, c.g, tex2D(Back, uv + d).b);"},
      {"pixelate",
       "Pixelate",
       "Big square pixels.",
       BlockKind::Sample,
       {{"Size", "Pixel size", Slider, 1.0f, 32.0f, 1.0f, {6.0f}}},
       "const float2 cell = {Size} * px;\n"
       "c = tex2D(BackPoint, (floor(uv / cell) + 0.5) * cell).rgb;"},
      {"fog",
       "Depth fog",
       "Fog that grows with distance.",
       BlockKind::Depth,
       {{"Colour", "Colour", Colour, 0.0f, 1.0f, 0.0f, {0.55f, 0.6f, 0.65f}},
        {"Amount", "Amount", Slider, 0.0f, 1.0f, 0.0f, {0.5f}},
        {"Distance", "Distance", Slider, 0.001f, 0.2f, 0.0f, {0.04f}}},
       "const float depth = LinearDepth(uv);\n"
       "if (depth < 0.999)\n"
       "\tc = lerp(c, {Colour}, {Amount} * smoothstep(0.0, {Distance}, depth));"},
      // Graph-only nodes: mixing pictures and masks that pick where effects land.
      {"mix",
       "Mix",
       "Lays the Top picture over the Base, where the mask lets it.",
       BlockKind::Colour,
       {{"Mode", "Blend", Choice, 0.0f, 5.0f, 1.0f, {0.0f}, "Normal|Add|Screen|Multiply|Overlay|Soft light"},
        {"Amount", "Amount", Slider, 0.0f, 1.0f, 0.0f, {1.0f}}},
       "const float3 a = c;\n"
       "const float3 b = $1;\n"
       "float3 r = b;\n"
       "if ({Mode} == 1) r = a + b;\n"
       "else if ({Mode} == 2) r = 1.0 - (1.0 - a) * (1.0 - b);\n"
       "else if ({Mode} == 3) r = a * b;\n"
       "else if ({Mode} == 4) r = lerp(2.0 * a * b, 1.0 - 2.0 * (1.0 - a) * (1.0 - b), step(0.5, a));\n"
       "else if ({Mode} == 5)\n"
       "\tr = lerp(a - (1.0 - 2.0 * b) * a * (1.0 - a), a + (2.0 * b - 1.0) * (sqrt(saturate(a)) - a), "
       "step(0.5, b));\n"
       "c = lerp(a, r, saturate({Amount} * $2));",
       {{"Base", PortKind::Picture}, {"Top", PortKind::Picture}, {"Mask", PortKind::Mask}}},
      {"bright_mask",
       "Brightness mask",
       "Picks the bright or the dark parts.",
       BlockKind::Colour,
       {{"Low", "From", Slider, 0.0f, 1.0f, 0.0f, {0.6f}},
        {"High", "To", Slider, 0.0f, 1.0f, 0.0f, {1.0f}},
        {"Soft", "Softness", Slider, 0.001f, 0.5f, 0.0f, {0.1f}}},
       "const float l = Luma($0);\n"
       "m = smoothstep({Low} - {Soft}, {Low}, l) * (1.0 - smoothstep({High}, {High} + {Soft}, l));",
       {{"Picture", PortKind::Picture}},
       PortKind::Mask},
      {"depth_mask",
       "Depth mask",
       "Picks a distance range.",
       BlockKind::Depth,
       {{"Near", "From", Slider, 0.0f, 0.3f, 0.0f, {0.03f}},
        {"Far", "To", Slider, 0.0f, 1.0f, 0.0f, {1.0f}},
        {"Soft", "Softness", Slider, 0.001f, 0.2f, 0.0f, {0.02f}}},
       "const float d = LinearDepth(uv);\n"
       "m = smoothstep({Near} - {Soft}, {Near}, d) * (1.0 - smoothstep({Far}, {Far} + {Soft}, d));",
       {},
       PortKind::Mask},
      {"edge_mask",
       "Edge mask",
       "Picks outlines and fine detail.",
       BlockKind::Sample,
       {{"Threshold", "Threshold", Slider, 0.0f, 1.0f, 0.0f, {0.05f}},
        {"Strength", "Strength", Slider, 1.0f, 30.0f, 0.0f, {10.0f}}},
       "const float gx = Luma(tex2D(Back, uv + float2(px.x, 0.0)).rgb) - Luma(tex2D(Back, uv - float2(px.x, "
       "0.0)).rgb);\n"
       "const float gy = Luma(tex2D(Back, uv + float2(0.0, px.y)).rgb) - Luma(tex2D(Back, uv - float2(0.0, "
       "px.y)).rgb);\n"
       "m = saturate((length(float2(gx, gy)) - {Threshold}) * {Strength});",
       {{"Picture", PortKind::Picture}},
       PortKind::Mask},
      {"radial_mask",
       "Centre mask",
       "Picks the middle of the screen.",
       BlockKind::Colour,
       {{"Size", "Size", Slider, 0.0f, 1.0f, 0.0f, {0.3f}},
        {"Soft", "Softness", Slider, 0.01f, 1.0f, 0.0f, {0.3f}}},
       "const float2 d = (uv - 0.5) * float2(BUFFER_WIDTH * BUFFER_RCP_HEIGHT, 1.0);\n"
       "m = 1.0 - smoothstep({Size}, {Size} + {Soft}, length(d));",
       {},
       PortKind::Mask},
      {"colour_mask",
       "Colour mask",
       "Picks one colour, like blood red or sky blue.",
       BlockKind::Colour,
       {{"Colour", "Colour", Colour, 0.0f, 1.0f, 0.0f, {0.7f, 0.1f, 0.1f}},
        {"Range", "Range", Slider, 0.01f, 1.0f, 0.0f, {0.3f}}},
       "m = 1.0 - smoothstep({Range}, {Range} + 0.1, distance($0, {Colour}));",
       {{"Picture", PortKind::Picture}},
       PortKind::Mask},
      {"invert_mask",
       "Invert mask",
       "Swaps picked and not picked.",
       BlockKind::Colour,
       {},
       "m = 1.0 - $0;",
       {{"Mask", PortKind::Mask}},
       PortKind::Mask},
      {"combine_mask",
       "Combine masks",
       "Joins two masks.",
       BlockKind::Colour,
       {{"Mode", "Keep", Choice, 0.0f, 2.0f, 1.0f, {0.0f}, "Where both|Where either|Sum"}},
       "if ({Mode} == 0) m = $0 * $1;\n"
       "else if ({Mode} == 1) m = max($0, $1);\n"
       "else m = saturate($0 + $1);",
       {{"Mask A", PortKind::Mask}, {"Mask B", PortKind::Mask}},
       PortKind::Mask},
  };
  return kBlocks;
}

size_t width(const ParamDef& param) { return param.kind == ParamKind::Colour ? 3 : 1; }

/// The block's values, falling back to defaults for anything missing or the wrong size.
std::vector<float> value_of(const Block& block, size_t index, const ParamDef& param) {
  if (index < block.values.size() && block.values[index].size() == width(param)) {
    std::vector<float> v = block.values[index];
    for (float& x : v) x = std::isfinite(x) ? std::clamp(x, param.min, param.max) : param.min;
    return v;
  }
  return {param.fallback.begin(), param.fallback.begin() + static_cast<std::ptrdiff_t>(width(param))};
}

std::string hlsl_float(float x) {
  return std::format("{:.6g}", x).find_first_of(".e") == std::string::npos ? std::format("{:.6g}.0", x)
                                                                           : std::format("{:.6g}", x);
}

std::string hlsl_value(const std::vector<float>& v) {
  if (v.size() == 1) return hlsl_float(v[0]);
  return std::format("float3({}, {}, {})", hlsl_float(v[0]), hlsl_float(v[1]), hlsl_float(v[2]));
}

/// Quotes text for an HLSL string annotation (only plain characters reach it).
std::string hlsl_string(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20) continue;
    out += c;
  }
  return out + "\"";
}

std::string replace_params(const BlockDef& def, const Block& block) {
  std::string code = def.code;
  for (const ParamDef& param : def.params) {
    const std::string key = std::format("{{{}}}", param.key);
    const std::string name = uniform_name(block, param);
    for (size_t at = code.find(key); at != std::string::npos; at = code.find(key, at + name.size())) {
      code.replace(at, key.size(), name);
    }
  }
  return code;
}

std::string indent(std::string_view code, std::string_view tabs) {
  std::string out;
  size_t start = 0;
  while (start <= code.size()) {
    const size_t end = code.find('\n', start);
    const std::string_view line = code.substr(start, end == std::string_view::npos ? end : end - start);
    out += std::string(tabs) + std::string(line) + "\n";
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  return out;
}

/// A TOML basic string (names only hold clean_name characters, but be safe).
std::string toml_quote(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') out += '\\';
    if (static_cast<unsigned char>(c) >= 0x20) out += c;
  }
  return out + "\"";
}

/// The recipe as TOML, each line behind kRecipePrefix.
std::string recipe_comment(const Recipe& recipe) {
  const std::string p(kRecipePrefix);
  // Version 2 adds graphs; lists stay version 1 so older PupShade builds can still open them.
  std::string out =
      std::format("{}version = {}\n{}name = {}\n", p, recipe.graph ? 2 : 1, p, toml_quote(recipe.name));
  if (recipe.graph) out += p + "graph = true\n";
  for (const Block& block : recipe.blocks) {
    out += p + "[[blocks]]\n";
    out += p + "type = " + toml_quote(block.type) + "\n";
    out += std::format("{}id = {}\n{}enabled = {}\n{}values = [", p, block.id, p, block.enabled, p);
    for (size_t i = 0; i < block.values.size(); ++i) {
      out += i ? ", [" : "[";
      for (size_t j = 0; j < block.values[i].size(); ++j) {
        out += (j ? ", " : "") + hlsl_float(std::isfinite(block.values[i][j]) ? block.values[i][j] : 0.0f);
      }
      out += "]";
    }
    out += "]\n";
    if (recipe.graph) {
      out += p + "inputs = [";
      for (size_t i = 0; i < block.inputs.size(); ++i)
        out += std::format("{}{}", i ? ", " : "", block.inputs[i]);
      out += std::format("]\n{}pos = [{}, {}]\n", p,
                         hlsl_float(std::isfinite(block.pos[0]) ? block.pos[0] : 0.0f),
                         hlsl_float(std::isfinite(block.pos[1]) ? block.pos[1] : 0.0f));
    }
  }
  return out;
}

}  // namespace

std::span<const BlockDef> blocks() { return definitions(); }

const BlockDef* find_block(std::string_view type) {
  for (const BlockDef& def : definitions()) {
    if (type == def.type) return &def;
  }
  return nullptr;
}

namespace {

uint32_t next_id(const Recipe& recipe) {
  uint32_t id = 0;
  for (const Block& other : recipe.blocks) id = std::max(id, other.id + 1);
  return id;
}

/// A graph always has one game and one output node, so the canvas can wire to them.
void add_missing_io(Recipe& graph) {
  for (const std::string_view type : {kGameType, kOutputType}) {
    const bool found = std::ranges::any_of(graph.blocks, [&](const Block& b) { return b.type == type; });
    if (found) continue;
    Block node{std::string(type),
               next_id(graph),
               true,
               {},
               {},
               {type == kGameType ? -kNodeGap : kNodeGap * 4, 0.0f}};
    node.inputs.resize(input_kinds(node).size(), kUnlinked);
    graph.blocks.push_back(std::move(node));
  }
}

}  // namespace

std::optional<Block> make_block(const Recipe& recipe, std::string_view type) {
  const BlockDef* def = find_block(type);
  if (def == nullptr) return std::nullopt;
  Block block;
  block.type = def->type;
  block.id = next_id(recipe);
  if (recipe.graph) block.inputs.assign(def->inputs.size(), kUnlinked);
  for (const ParamDef& param : def->params) {
    block.values.emplace_back(param.fallback.begin(),
                              param.fallback.begin() + static_cast<std::ptrdiff_t>(width(param)));
  }
  return block;
}

std::string uniform_name(const Block& block, const ParamDef& param) {
  return std::format("B{}_{}", block.id, param.key);
}

bool fits_list(const BlockDef& def) {
  return def.output == PortKind::Picture && def.inputs.size() == 1 && def.inputs[0].kind == PortKind::Picture;
}

bool is_io(std::string_view type) { return type == kGameType || type == kOutputType; }

std::vector<PortKind> input_kinds(const Block& block) {
  if (block.type == kOutputType) return {PortKind::Picture};
  std::vector<PortKind> kinds;
  if (const BlockDef* def = find_block(block.type)) {
    for (const Port& port : def->inputs) kinds.push_back(port.kind);
  }
  return kinds;
}

std::optional<PortKind> output_kind(const Block& block) {
  if (block.type == kGameType) return PortKind::Picture;
  const BlockDef* def = find_block(block.type);
  return def != nullptr ? std::optional(def->output) : std::nullopt;
}

namespace {

const Block* find_node(const Recipe& recipe, int64_t id) {
  for (const Block& block : recipe.blocks) {
    if (block.id == id) return &block;
  }
  return nullptr;
}

/// The node wired to `port` of `block`, if that is a real node of the right kind.
const Block* linked(const Recipe& graph, const Block& block, size_t port) {
  const std::vector<PortKind> kinds = input_kinds(block);
  if (port >= kinds.size() || port >= block.inputs.size()) return nullptr;
  const Block* from = find_node(graph, block.inputs[port]);
  if (from == nullptr || from == &block || output_kind(*from) != kinds[port]) return nullptr;
  return from;
}

}  // namespace

Recipe to_graph(const Recipe& recipe) {
  if (recipe.graph) return recipe;
  Recipe graph{recipe.name, {}, true};
  uint32_t next = 0;
  for (const Block& block : recipe.blocks) next = std::max(next, block.id + 1);
  Block game{std::string(kGameType), next, true, {}, {}, {0.0f, 0.0f}};
  int32_t previous = static_cast<int32_t>(game.id);
  graph.blocks.push_back(std::move(game));
  float x = kNodeGap;
  for (const Block& block : recipe.blocks) {
    Block node = block;
    node.inputs = {previous};
    node.pos = {x, 0.0f};
    x += kNodeGap;
    previous = static_cast<int32_t>(node.id);
    graph.blocks.push_back(std::move(node));
  }
  graph.blocks.push_back(Block{std::string(kOutputType), next + 1, true, {}, {previous}, {x, 0.0f}});
  return graph;
}

std::optional<Recipe> to_list(const Recipe& graph) {
  if (!graph.graph) return graph;
  const Block* output = nullptr;
  size_t games = 0;
  for (const Block& block : graph.blocks) {
    if (block.type == kOutputType) output = output == nullptr ? &block : nullptr;
    games += block.type == kGameType;
  }
  if (output == nullptr || games != 1) return std::nullopt;
  // Walk back from the output; every other node must be on that one line.
  std::vector<Block> line;
  const Block* at = linked(graph, *output, 0);
  while (at != nullptr && at->type != kGameType) {
    const BlockDef* def = find_block(at->type);
    if (def == nullptr || !fits_list(*def) || line.size() > graph.blocks.size()) return std::nullopt;
    line.push_back(*at);
    at = linked(graph, *at, 0);
  }
  if (at == nullptr || line.size() + 2 != graph.blocks.size()) return std::nullopt;
  Recipe list{graph.name, {}, false};
  for (auto it = line.rbegin(); it != line.rend(); ++it) {
    it->inputs.clear();
    list.blocks.push_back(std::move(*it));
  }
  return list;
}

bool can_link(const Recipe& graph, uint32_t from, uint32_t to, size_t port) {
  const Block* source = find_node(graph, from);
  const Block* target = find_node(graph, to);
  if (source == nullptr || target == nullptr || source == target) return false;
  const std::vector<PortKind> kinds = input_kinds(*target);
  if (port >= kinds.size() || output_kind(*source) != kinds[port]) return false;
  // A loop would mean `to` already feeds `from`.
  std::vector<const Block*> stack{source};
  std::vector<uint32_t> seen;
  while (!stack.empty()) {
    const Block* node = stack.back();
    stack.pop_back();
    if (node == target) return false;
    if (std::ranges::find(seen, node->id) != seen.end()) continue;
    seen.push_back(node->id);
    for (size_t p = 0; p < node->inputs.size(); ++p) {
      if (const Block* up = linked(graph, *node, p)) stack.push_back(up);
    }
  }
  return true;
}

namespace {

/// Writes the HLSL for a graph. Nodes become local variables (n<id>) in pixel
/// shaders. A node that reads neighbouring pixels (blur, glow, edges...) needs
/// its input as a texture, so that input gets a pass of its own writing Tex<id>;
/// everything else is computed inline in the pass that needs it.
class GraphWriter {
 public:
  explicit GraphWriter(const Recipe& graph) : graph_(graph) {
    for (const Block& block : graph_.blocks) {
      if (block.type == kOutputType && output_ == nullptr) output_ = &block;
    }
    if (output_ != nullptr) visit(*output_);
    for (const Block* node : order_) {
      const BlockDef* def = find_block(node->type);
      if (def == nullptr || !node->enabled) continue;
      depth_ = depth_ || def->kind == BlockKind::Depth;
      timer_ = timer_ || node->type == "grain";
      if (def->kind == BlockKind::Sample && !def->inputs.empty()) {
        if (const Block* source = resolve(input(*node, 0)); source != nullptr && source->type != kGameType) {
          if (std::ranges::find(textures_, source) == textures_.end()) textures_.push_back(source);
        }
      }
    }
    // Textures are written in the order nodes run, so each pass's inputs exist.
    std::vector<const Block*> sorted;
    for (const Block* node : order_) {
      if (std::ranges::find(textures_, node) != textures_.end()) sorted.push_back(node);
    }
    textures_ = std::move(sorted);
  }

  bool uses_depth() const { return depth_; }
  bool uses_timer() const { return timer_; }
  size_t pass_count() const { return textures_.size() + 1; }
  /// The texture pass `index` renders to, or nullptr for the last pass (the screen).
  const Block* pass_target(size_t index) const {
    return index < textures_.size() ? textures_[index] : nullptr;
  }

  std::string textures() const {
    std::string out;
    for (const Block* node : textures_) {
      out += std::format(
          "\ttexture Tex{0} {{ Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; }};\n"
          "\tsampler Tex{0}S {{ Texture = Tex{0}; }};\n"
          "\tsampler Tex{0}P {{ Texture = Tex{0}; MinFilter = POINT; MagFilter = POINT; MipFilter = POINT; "
          "}};\n",
          node->id);
    }
    return out;
  }

  std::string pass(size_t index) const {
    const Block* target = pass_target(index);
    std::string out = std::format(
        "\n\tfloat4 Pass{}PS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target\n\t{{\n"
        "\t\tconst float2 px = float2(BUFFER_RCP_WIDTH, BUFFER_RCP_HEIGHT);\n"
        "\t\tconst float3 game = tex2D(Back, uv).rgb;\n",
        index);
    std::vector<const Block*> nodes;
    if (target != nullptr) {
      collect(*target, target, nodes);
    } else if (output_ != nullptr) {
      collect(*output_, nullptr, nodes);
    }
    for (const Block* node : nodes) out += node_code(*node, target);
    const std::string result =
        target != nullptr ? var(*target) : expr(resolve(input(*output_, 0)), PortKind::Picture);
    return out + std::format("\t\treturn float4({}, 1.0);\n\t}}\n", output_ != nullptr ? result : "game");
  }

 private:
  /// The node wired to `port`, or nullptr. Links that would loop were dropped by visit().
  const Block* input(const Block& node, size_t port) const {
    const Block* from = linked(graph_, node, port);
    if (from == nullptr) return nullptr;
    return std::ranges::find(cut_, std::pair{node.id, port}) != cut_.end() ? nullptr : from;
  }

  /// Depth-first from the output: records run order, and cuts any link that closes a loop.
  void visit(const Block& node) {
    visiting_.push_back(node.id);
    for (size_t p = 0; p < node.inputs.size(); ++p) {
      const Block* from = linked(graph_, node, p);
      if (from == nullptr) continue;
      if (std::ranges::find(visiting_, from->id) != visiting_.end()) {
        cut_.emplace_back(node.id, p);
      } else if (std::ranges::find(order_, from) == order_.end()) {
        visit(*from);
      }
    }
    visiting_.pop_back();
    order_.push_back(&node);
  }

  /// Skips switched-off nodes: they pass their first input of the same kind through.
  const Block* resolve(const Block* node) const {
    while (node != nullptr && !node->enabled && !is_io(node->type)) {
      const std::optional<PortKind> kind = output_kind(*node);
      const std::vector<PortKind> kinds = input_kinds(*node);
      const auto port = std::ranges::find(kinds, kind);
      node = port == kinds.end() ? nullptr : input(*node, static_cast<size_t>(port - kinds.begin()));
    }
    return node;
  }

  static std::string var(const Block& node) { return std::format("n{}", node.id); }

  /// The HLSL for a value: a node's variable, or what an unlinked input means.
  static std::string expr(const Block* node, PortKind kind) {
    if (node == nullptr) return kind == PortKind::Picture ? "game" : "1.0";
    if (node->type == kGameType) return "game";
    return var(*node);
  }

  /// Nodes the pass needs, inputs first. Texture nodes other than the target are read, not computed.
  void collect(const Block& node, const Block* target, std::vector<const Block*>& out) const {
    for (size_t p = 0; p < node.inputs.size(); ++p) {
      const Block* from = resolve(input(node, p));
      if (from == nullptr || from->type == kGameType || std::ranges::find(out, from) != out.end()) continue;
      const bool texture = std::ranges::find(textures_, from) != textures_.end();
      if (!texture || from == target) collect(*from, target, out);
      if (std::ranges::find(out, from) == out.end()) out.push_back(from);
    }
    if (&node == target && std::ranges::find(out, &node) == out.end()) out.push_back(&node);
  }

  std::string node_code(const Block& node, const Block* target) const {
    if (node.type == kOutputType) return {};
    const BlockDef* def = find_block(node.type);
    if (def == nullptr) return {};
    const bool picture = def->output == PortKind::Picture;
    const char* type = picture ? "float3" : "float";
    const bool texture = std::ranges::find(textures_, &node) != textures_.end();
    if (texture && &node != target) {
      return std::format("\t\tconst float3 {} = tex2D(Tex{}S, uv).rgb;\n", var(node), node.id);
    }
    std::string code = replace_params(*def, node);
    for (size_t p = 0; p < def->inputs.size(); ++p) {
      replace_all(code, std::format("${}", p), expr(resolve(input(node, p)), def->inputs[p].kind));
    }
    std::string start;
    if (def->kind == BlockKind::Sample && !def->inputs.empty()) {
      // Reads neighbours of its input: the game's picture, or the texture its input was written to.
      const Block* source = resolve(input(node, 0));
      const std::string sampler =
          source == nullptr || source->type == kGameType ? "Back" : std::format("Tex{}S", source->id);
      const std::string point =
          source == nullptr || source->type == kGameType ? "BackPoint" : std::format("Tex{}P", source->id);
      replace_all(code, "BackPoint", "\x01");
      replace_all(code, "Back", sampler);
      replace_all(code, "\x01", point);
      if (picture) start = std::format("float3 c = tex2D({}, uv).rgb;", sampler);
    } else if (picture) {
      start = std::format("float3 c = {};",
                          def->inputs.empty() ? "game" : expr(resolve(input(node, 0)), PortKind::Picture));
    }
    if (!picture) start = "float m = 1.0;";
    return std::format("\t\t// {}\n\t\t{} {};\n\t\t{{\n\t\t\t{}\n{}\t\t\t{} = {};\n\t\t}}\n", def->name, type,
                       var(node), start, indent(code, "\t\t\t"), var(node), picture ? "c" : "m");
  }

  static void replace_all(std::string& text, std::string_view from, std::string_view to) {
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
      text.replace(at, from.size(), to);
    }
  }

  const Recipe& graph_;
  const Block* output_ = nullptr;
  std::vector<const Block*> order_;
  std::vector<uint32_t> visiting_;
  std::vector<std::pair<uint32_t, size_t>> cut_;
  std::vector<const Block*> textures_;
  bool depth_ = false;
  bool timer_ = false;
};

}  // namespace

std::string generate(const Recipe& recipe) {
  const std::string name =
      clean_name(recipe.name).empty() ? std::string("My shader") : clean_name(recipe.name);
  std::string out = std::format(
      "// {} - made with the PupShade shader maker. Open it in the menu's Create tab to edit.\n"
      "// The //@ lines below are the recipe the maker reads back; the shader ignores them.\n",
      name);
  out += recipe_comment(recipe);

  const Recipe graph = to_graph(recipe);
  const GraphWriter writer(graph);
  out += "\n";
  if (writer.uses_depth()) out += kDepthHelpers;
  // Uniforms: one group per node, labelled so the menu reads "2. Tint: Strength".
  size_t number = 0;
  for (const Block& block : recipe.blocks) {
    const BlockDef* def = find_block(block.type);
    if (def == nullptr) continue;
    ++number;
    for (size_t p = 0; p < def->params.size(); ++p) {
      const ParamDef& param = def->params[p];
      const std::string label = hlsl_string(std::format("{}. {}: {}", number, def->name, param.label));
      const std::vector<float> value = value_of(block, p, param);
      if (param.kind == ParamKind::Colour) {
        out += std::format("uniform float3 {} < ui_type = \"color\"; ui_label = {}; > = {};\n",
                           uniform_name(block, param), label, hlsl_value(value));
      } else if (param.kind == ParamKind::Choice) {
        std::string items;
        for (const char c : std::string_view(param.items != nullptr ? param.items : "")) {
          items += c == '|' ? std::string("\\0") : std::string(1, c);
        }
        out += std::format(
            "uniform int {} < ui_type = \"combo\"; ui_items = \"{}\\0\"; ui_label = {}; > = {};\n",
            uniform_name(block, param), items, label, static_cast<int>(std::lround(value[0])));
      } else {
        out += std::format(
            "uniform float {} < ui_type = \"slider\"; ui_min = {}; ui_max = {}; ui_step = {}; ui_label = {}; "
            "> = {};\n",
            uniform_name(block, param), hlsl_float(param.min), hlsl_float(param.max),
            hlsl_float(param.step > 0.0f ? param.step : (param.max - param.min) / 100.0f), label,
            hlsl_value(value));
      }
    }
  }
  if (writer.uses_timer()) out += "uniform float Timer < source = \"timer\"; >;\n";
  out += kHeader;
  out += writer.textures();
  for (size_t p = 0; p < writer.pass_count(); ++p) out += writer.pass(p);
  out += "}\n\n";

  std::string technique = "PupMaker_";
  for (const char c : name) technique += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  out += std::format(
      "technique {} < ui_label = {}; ui_tooltip = \"Made with the PupShade shader maker.\"; >\n{{\n",
      technique, hlsl_string(name));
  for (size_t p = 0; p < writer.pass_count(); ++p) {
    const Block* target = writer.pass_target(p);
    out += std::format(
        "\tpass\n\t{{\n\t\tVertexShader = PupMaker::FullscreenVS;\n\t\tPixelShader = "
        "PupMaker::Pass{}PS;\n{}\t}}\n",
        p, target != nullptr ? std::format("\t\tRenderTarget = PupMaker::Tex{};\n", target->id) : "");
  }
  out += "}\n";
  return out;
}

std::optional<Recipe> parse(std::string_view fx_text) {
  std::string toml_text;
  size_t start = 0;
  while (start < fx_text.size()) {
    const size_t end = fx_text.find('\n', start);
    const std::string_view line =
        fx_text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    if (line.starts_with(kRecipePrefix)) {
      toml_text += line.substr(kRecipePrefix.size());
      toml_text += '\n';
    }
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  if (toml_text.empty()) return std::nullopt;
  toml::table root;
  try {
    root = toml::parse(toml_text);
  } catch (const toml::parse_error&) {
    return std::nullopt;  // hand-edited into something else: not ours to open
  }
  const std::optional<int64_t> version = root["version"].value<int64_t>();
  if (version != 1 && version != 2) return std::nullopt;
  Recipe recipe;
  recipe.name = root["name"].value_or(std::string());
  recipe.graph = *version == 2 && root["graph"].value_or(false);
  const toml::array* list = root["blocks"].as_array();
  if (list == nullptr) return recipe;
  for (const toml::node& node : *list) {
    const toml::table* entry = node.as_table();
    if (entry == nullptr || recipe.blocks.size() == kMaxBlocks) continue;
    Block block;
    block.type = (*entry)["type"].value_or(std::string());
    const BlockDef* def = find_block(block.type);
    const bool io = recipe.graph && is_io(block.type);
    // A block from a newer PupShade is skipped (the rest still opens). Lists hold no io nodes.
    if (def == nullptr && !io) continue;
    if (!recipe.graph && !fits_list(*def)) continue;
    block.id = static_cast<uint32_t>(std::clamp<int64_t>((*entry)["id"].value_or(int64_t{0}), 0, 9999));
    block.enabled = (*entry)["enabled"].value_or(true);
    if (const toml::array* values = (*entry)["values"].as_array()) {
      for (const toml::node& v : *values) {
        std::vector<float> numbers;
        if (const toml::array* a = v.as_array()) {
          for (const toml::node& x : *a) numbers.push_back(static_cast<float>(x.value_or(0.0)));
        }
        block.values.push_back(std::move(numbers));
      }
    }
    // Normalise to the definition, so later code can index values freely.
    std::vector<std::vector<float>> clean;
    for (size_t p = 0; def != nullptr && p < def->params.size(); ++p) {
      clean.push_back(value_of(block, p, def->params[p]));
    }
    block.values = std::move(clean);
    if (recipe.graph) {
      if (const toml::array* inputs = (*entry)["inputs"].as_array()) {
        for (const toml::node& v : *inputs) {
          block.inputs.push_back(
              static_cast<int32_t>(std::clamp<int64_t>(v.value_or(int64_t{kUnlinked}), -1, 9999)));
        }
      }
      block.inputs.resize(input_kinds(block).size(), kUnlinked);
      if (const toml::array* pos = (*entry)["pos"].as_array(); pos != nullptr && pos->size() == 2) {
        for (size_t i = 0; i < 2; ++i) {
          const double v = (*pos)[i].value_or(0.0);
          block.pos[i] = std::isfinite(v) ? static_cast<float>(std::clamp(v, -1e5, 1e5)) : 0.0f;
        }
      }
    }
    const bool taken = std::any_of(recipe.blocks.begin(), recipe.blocks.end(),
                                   [&](const Block& other) { return other.id == block.id; });
    if (taken) block.id = next_id(recipe);  // hand-edited duplicate: its links are lost
    recipe.blocks.push_back(std::move(block));
  }
  if (recipe.graph) add_missing_io(recipe);
  return recipe;
}

std::string clean_name(std::string_view name) {
  std::string out;
  for (const char c : name) {
    const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_';
    if (ok && !(c == ' ' && (out.empty() || out.back() == ' '))) out += c;
    if (out.size() == 40) break;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::filesystem::path folder() {
  const std::filesystem::path data = fx::data_dir();
  return data.empty() ? data : data / "shaders" / "My Shaders";
}

std::string catalog_name(std::string_view clean) { return std::format("My Shaders/{}.fx", clean); }

std::string save(const Recipe& recipe) {
  const std::string name = clean_name(recipe.name);
  if (name.empty()) return "Give the shader a name first (letters, digits, spaces).";
  const std::filesystem::path dir = folder();
  if (dir.empty()) return "Neither XDG_DATA_HOME nor HOME is set, so there is nowhere to save.";
  return settings::write_atomic(dir / (name + ".fx"), generate(recipe));
}

std::string remove(std::string_view name) {
  // Only a clean name can be a file in folder(): no '/' or '..' can sneak through.
  if (name.empty() || clean_name(name) != name) return "That isn't a shader name the maker uses.";
  const std::filesystem::path dir = folder();
  if (dir.empty()) return "Neither XDG_DATA_HOME nor HOME is set, so there is no shader folder.";
  const std::filesystem::path path = dir / (std::string(name) + ".fx");
  std::string text;
  bool missing = false;
  if (std::string error = settings::read_small_file(path, text, missing); !error.empty()) {
    return missing ? "It's already gone." : error;
  }
  // A hand-written .fx dropped into My Shaders is never deleted from the menu.
  if (!parse(text)) return "It wasn't made here, so it's left alone.";
  std::error_code ec;
  if (!std::filesystem::remove(path, ec) || ec) {
    return std::format("Couldn't delete {}: {}", path.string(), ec ? ec.message() : "not found");
  }
  return {};
}

std::vector<Recipe> list() {
  std::vector<Recipe> recipes;
  std::error_code ec;
  const std::filesystem::path dir = folder();
  if (dir.empty()) return recipes;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (entry.path().extension() != ".fx") continue;
    std::string text;
    bool missing = false;
    if (!settings::read_small_file(entry.path(), text, missing).empty()) continue;
    if (std::optional<Recipe> recipe = parse(text)) {
      // The file name is what the chain uses, so it wins over the stored name.
      recipe->name = entry.path().stem().string();
      recipes.push_back(std::move(*recipe));
    }
  }
  std::sort(recipes.begin(), recipes.end(), [](const Recipe& a, const Recipe& b) { return a.name < b.name; });
  return recipes;
}

}  // namespace pupshade::maker
