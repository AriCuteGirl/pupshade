#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The vendored ReShadeFX compiler's description of an effect (techniques,
// passes, textures, samplers, uniforms). Shared as-is with the runtime.
#include "effect_module.hpp"

/// Compiles ReShade FX (.fx) files to Vulkan SPIR-V with the vendored
/// ReShadeFX compiler. Pure CPU work: no Vulkan calls, safe on any thread.
namespace pupshade::fx {

/// Version reported to shaders as __RESHADE__ (major * 10000 + minor * 100 + patch),
/// matching the vendored compiler (v6.8.0) so version checks in shader packs pass.
inline constexpr uint32_t kReshadeVersion = 60800;
/// __RENDERER__ value ReShade uses for Vulkan.
inline constexpr uint32_t kRendererVulkan = 0x20000;

/// What the preprocessor tells the shader about the game and the frame.
struct CompileOptions {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t color_bit_depth = 8;
  uint32_t vendor_id = 0;
  uint32_t device_id = 0;
  /// Game executable name, hashed into __APPLICATION__.
  std::string application;
  /// Directories searched by #include, after the effect's own folder.
  std::vector<std::filesystem::path> include_dirs;
  /// Extra macros (user preprocessor definitions); these win over the built-ins.
  std::vector<std::pair<std::string, std::string>> macros;
};

/// SPIR-V for one entry point of the effect.
struct Shader {
  std::string entry_point;
  reshadefx::shader_type type = reshadefx::shader_type::pixel;
  std::vector<uint32_t> spirv;
};

/// A successfully compiled effect.
struct CompiledEffect {
  std::filesystem::path path;
  reshadefx::effect_module module;
  std::vector<Shader> shaders;
  /// True when a pass samples a texture with the DEPTH semantic (needs the game's depth buffer).
  bool uses_depth = false;
  /// Non-fatal compiler messages.
  std::string warnings;

  /// The shader for `entry_point`, or null if it was not compiled.
  const Shader* find_shader(const std::string& entry_point) const;
};

/// Result of compile(): either an effect or the compiler's error text.
struct CompileResult {
  std::optional<CompiledEffect> effect;
  std::string errors;
};

/// Preprocesses, parses and generates SPIR-V for every entry point of `path`.
CompileResult compile(const std::filesystem::path& path, const CompileOptions& options);

/// Same as compile(), from source held in memory. `path` names the source in
/// messages and anchors relative #includes.
CompileResult compile_source(std::string source, const std::filesystem::path& path,
                             const CompileOptions& options);

}  // namespace pupshade::fx
