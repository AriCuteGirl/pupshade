#include "fx_compiler.hpp"

#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>

#include "effect_codegen.hpp"
#include "effect_parser.hpp"
#include "effect_preprocessor.hpp"

namespace pupshade::fx {
namespace {

/// ReShade on Windows hashes the exe stem with MSVC's std::hash, which is
/// 64-bit FNV-1a, and truncates it to 32 bits. Shader packs compare
/// __APPLICATION__ against those values for per-game tweaks, so match it.
uint32_t application_hash(const std::string& name) {
  uint64_t hash = 14695981039346656037ull;
  for (const unsigned char c : name) {
    hash ^= c;
    hash *= 1099511628211ull;
  }
  return static_cast<uint32_t>(hash & 0xFFFFFFFFu);
}

/// Macros older ReShade versions provided; packs still use them.
constexpr const char* kCompatibilityMacros =
    "#define tex2Doffset(s, coords, offset) tex2D(s, coords, offset)\n"
    "#define tex2Dlodoffset(s, coords, offset) tex2Dlod(s, coords, offset)\n"
    "#define tex2Dgather(s, t, c) tex2Dgather##c(s, t)\n"
    "#define tex2Dgatheroffset(s, t, o, c) tex2Dgather##c(s, t, o)\n"
    "#define tex2Dgather0 tex2DgatherR\n"
    "#define tex2Dgather1 tex2DgatherG\n"
    "#define tex2Dgather2 tex2DgatherB\n"
    "#define tex2Dgather3 tex2DgatherA\n";

void define_macros(reshadefx::preprocessor& pp, const CompileOptions& options) {
  // add_macro_definition keeps the first definition, so user macros go first.
  for (const auto& [name, value] : options.macros) {
    if (!name.empty()) pp.add_macro_definition(name, value.empty() ? "1" : value);
  }
  pp.add_macro_definition("__RESHADE__", std::to_string(kReshadeVersion));
  pp.add_macro_definition("__RESHADE_PERMUTATION__", "0");
  pp.add_macro_definition("__RESHADE_PERFORMANCE_MODE__", "0");
  pp.add_macro_definition("__PUPSHADE__", "1");
  pp.add_macro_definition("__VENDOR__", std::to_string(options.vendor_id));
  pp.add_macro_definition("__DEVICE__", std::to_string(options.device_id));
  pp.add_macro_definition("__RENDERER__", std::to_string(kRendererVulkan));
  pp.add_macro_definition("__APPLICATION__", std::to_string(application_hash(options.application)));
  pp.add_macro_definition("BUFFER_WIDTH", std::to_string(options.width));
  pp.add_macro_definition("BUFFER_HEIGHT", std::to_string(options.height));
  pp.add_macro_definition("BUFFER_RCP_WIDTH", "(1.0 / BUFFER_WIDTH)");
  pp.add_macro_definition("BUFFER_RCP_HEIGHT", "(1.0 / BUFFER_HEIGHT)");
  // 1 = sRGB (ReShade's color_space::srgb); HDR swapchains come later.
  pp.add_macro_definition("BUFFER_COLOR_SPACE", "1");
  pp.add_macro_definition("BUFFER_COLOR_BIT_DEPTH", std::to_string(options.color_bit_depth));
  for (const std::filesystem::path& dir : options.include_dirs) {
    if (!dir.empty()) pp.add_include_path(dir);
  }
}

std::vector<uint32_t> to_words(const std::string& bytes) {
  std::vector<uint32_t> words(bytes.size() / sizeof(uint32_t));
  std::memcpy(words.data(), bytes.data(), words.size() * sizeof(uint32_t));
  return words;
}

}  // namespace

const Shader* CompiledEffect::find_shader(const std::string& entry_point) const {
  for (const Shader& shader : shaders) {
    if (shader.entry_point == entry_point) return &shader;
  }
  return nullptr;
}

CompileResult compile(const std::filesystem::path& path, const CompileOptions& options) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return {.effect = std::nullopt, .errors = path.string() + ": cannot open file\n"};
  }
  std::ostringstream text;
  text << file.rdbuf();
  if (file.bad()) {
    return {.effect = std::nullopt, .errors = path.string() + ": read failed\n"};
  }
  return compile_source(std::move(text).str(), path, options);
}

CompileResult compile_source(std::string source, const std::filesystem::path& path,
                             const CompileOptions& options) {
  // Editors on Windows often save a UTF-8 byte order mark; the lexer does not skip it.
  if (source.starts_with("\xEF\xBB\xBF")) source.erase(0, 3);
  // The preprocessor rejects input that does not end in a line feed.
  if (source.empty() || source.back() != '\n') source.push_back('\n');

  reshadefx::preprocessor pp;
  define_macros(pp, options);
  CompileResult result;
  if (!pp.append_string(kCompatibilityMacros)) {
    result.errors = "internal: compatibility macros rejected\n" + pp.errors();
    return result;
  }
  const bool preprocessed = pp.append_string(std::move(source), path);
  result.errors = pp.errors();
  if (!preprocessed) return result;

  // Vulkan semantics, no debug info, uniforms in a buffer (so the menu can
  // change them without recompiling), 32-bit types, no Y flip.
  std::unique_ptr<reshadefx::codegen> codegen(reshadefx::create_codegen_spirv(true, false, false));
  reshadefx::parser parser;
  const bool parsed = parser.parse(pp.output(), codegen.get());
  result.errors += parser.errors();
  if (!parsed) return result;

  CompiledEffect effect;
  effect.path = path;
  effect.module = codegen->module();
  for (const auto& [entry_point, type] : effect.module.entry_points) {
    std::string binary, assembly, errors;
    if (!codegen->assemble_code_for_entry_point(entry_point, binary, assembly, errors) || binary.empty()) {
      result.errors += path.string() + ": code generation failed for " + entry_point + "\n" + errors;
      return result;
    }
    effect.shaders.push_back({.entry_point = entry_point, .type = type, .spirv = to_words(binary)});
  }
  // ReShade.fxh declares the depth texture for everyone; only sampling it counts.
  for (const reshadefx::technique& technique : effect.module.techniques) {
    for (const reshadefx::pass& pass : technique.passes) {
      for (const reshadefx::texture_binding& binding : pass.texture_bindings) {
        if (binding.index >= effect.module.samplers.size()) continue;
        const std::string& texture_name = effect.module.samplers[binding.index].texture_name;
        for (const reshadefx::texture& texture : effect.module.textures) {
          if (texture.unique_name == texture_name && texture.semantic == "DEPTH") effect.uses_depth = true;
        }
      }
    }
  }
  // Whatever the parser printed on success is warnings only.
  effect.warnings = std::move(result.errors);
  if (effect.warnings.find_first_not_of(" \t\r\n") == std::string::npos) effect.warnings.clear();
  result.errors.clear();
  result.effect = std::move(effect);
  return result;
}

}  // namespace pupshade::fx
