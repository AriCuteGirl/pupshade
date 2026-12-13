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

constexpr size_t kMaxBlocks = 32;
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
  std::string out = p + "version = 1\n" + p + "name = " + toml_quote(recipe.name) + "\n";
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

std::optional<Block> make_block(const Recipe& recipe, std::string_view type) {
  const BlockDef* def = find_block(type);
  if (def == nullptr) return std::nullopt;
  Block block;
  block.type = def->type;
  for (const Block& other : recipe.blocks) block.id = std::max(block.id, other.id + 1);
  for (const ParamDef& param : def->params) {
    block.values.emplace_back(param.fallback.begin(),
                              param.fallback.begin() + static_cast<std::ptrdiff_t>(width(param)));
  }
  return block;
}

std::string uniform_name(const Block& block, const ParamDef& param) {
  return std::format("B{}_{}", block.id, param.key);
}

std::string generate(const Recipe& recipe) {
  const std::string name =
      clean_name(recipe.name).empty() ? std::string("My shader") : clean_name(recipe.name);
  std::string out = std::format(
      "// {} - made with the PupShade shader maker. Open it in the menu's Create tab to edit.\n"
      "// The //@ lines below are the block list the maker reads back; the shader ignores them.\n",
      name);
  out += recipe_comment(recipe);

  // Which blocks run, and what the file needs for them.
  std::vector<std::pair<const BlockDef*, const Block*>> active;
  bool depth = false;
  bool timer = false;
  for (const Block& block : recipe.blocks) {
    const BlockDef* def = find_block(block.type);
    if (def == nullptr || !block.enabled) continue;
    active.emplace_back(def, &block);
    depth = depth || def->kind == BlockKind::Depth;
    timer = timer || block.type == "grain";
  }

  out += "\n";
  if (depth) out += kDepthHelpers;
  // Uniforms: one group per block, labelled so the menu reads "2. Tint: Strength".
  for (size_t i = 0; i < recipe.blocks.size(); ++i) {
    const Block& block = recipe.blocks[i];
    const BlockDef* def = find_block(block.type);
    if (def == nullptr) continue;
    for (size_t p = 0; p < def->params.size(); ++p) {
      const ParamDef& param = def->params[p];
      const std::string label = hlsl_string(std::format("{}. {}: {}", i + 1, def->name, param.label));
      if (param.kind == ParamKind::Colour) {
        out += std::format("uniform float3 {} < ui_type = \"color\"; ui_label = {}; > = {};\n",
                           uniform_name(block, param), label, hlsl_value(value_of(block, p, param)));
      } else {
        out += std::format(
            "uniform float {} < ui_type = \"slider\"; ui_min = {}; ui_max = {}; ui_step = {}; ui_label = {}; "
            "> = {};\n",
            uniform_name(block, param), hlsl_float(param.min), hlsl_float(param.max),
            hlsl_float(param.step > 0.0f ? param.step : (param.max - param.min) / 100.0f), label,
            hlsl_value(value_of(block, p, param)));
      }
    }
  }
  if (timer) out += "uniform float Timer < source = \"timer\"; >;\n";
  out += kHeader;

  // Passes: a block that reads neighbours needs the picture as it is after the
  // blocks before it, so it starts a new pass. Colour blocks share one.
  std::vector<std::vector<std::pair<const BlockDef*, const Block*>>> passes;
  for (const auto& item : active) {
    if (passes.empty() || (item.first->kind == BlockKind::Sample && !passes.back().empty()))
      passes.emplace_back();
    passes.back().push_back(item);
  }
  if (passes.empty()) passes.emplace_back();  // nothing on: one pass that leaves the picture alone
  for (size_t p = 0; p < passes.size(); ++p) {
    out += std::format(
        "\n\tfloat3 Pass{}PS(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target\n\t{{\n"
        "\t\tconst float2 px = float2(BUFFER_RCP_WIDTH, BUFFER_RCP_HEIGHT);\n"
        "\t\tfloat3 c = tex2D(Back, uv).rgb;\n",
        p);
    for (const auto& [def, block] : passes[p]) {
      out += std::format("\t\t// {}\n\t\t{{\n", def->name);
      out += indent(replace_params(*def, *block), "\t\t\t");
      out += "\t\t}\n";
    }
    out += "\t\treturn c;\n\t}\n";
  }
  out += "}\n\n";

  std::string technique = "PupMaker_";
  for (const char c : name) technique += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  out += std::format(
      "technique {} < ui_label = {}; ui_tooltip = \"Made with the PupShade shader maker.\"; >\n{{\n",
      technique, hlsl_string(name));
  for (size_t p = 0; p < passes.size(); ++p) {
    out += std::format(
        "\tpass\n\t{{\n\t\tVertexShader = PupMaker::FullscreenVS;\n\t\tPixelShader = "
        "PupMaker::Pass{}PS;\n\t}}\n",
        p);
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
  if (root["version"].value<int64_t>() != 1) return std::nullopt;
  Recipe recipe;
  recipe.name = root["name"].value_or(std::string());
  const toml::array* list = root["blocks"].as_array();
  if (list == nullptr) return recipe;
  for (const toml::node& node : *list) {
    const toml::table* entry = node.as_table();
    if (entry == nullptr || recipe.blocks.size() == kMaxBlocks) continue;
    Block block;
    block.type = (*entry)["type"].value_or(std::string());
    const BlockDef* def = find_block(block.type);
    if (def == nullptr) continue;  // a block from a newer PupShade: skip it, keep the rest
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
    for (size_t p = 0; p < def->params.size(); ++p) clean.push_back(value_of(block, p, def->params[p]));
    block.values = std::move(clean);
    const bool taken = std::any_of(recipe.blocks.begin(), recipe.blocks.end(),
                                   [&](const Block& other) { return other.id == block.id; });
    if (taken) block.id = make_block(recipe, block.type)->id;
    recipe.blocks.push_back(std::move(block));
  }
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
