#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "fx_uniforms.hpp"

/// Where ReShade FX shaders live and what the menu knows about them.
///
/// Shader folders, first match wins:
///   <game folder>/reshade-shaders/Shaders   packs installed the ReShade way
///   $XDG_DATA_HOME/pupshade/shaders        (~/.local/share/pupshade/shaders) for every game
/// Textures: the matching Textures / textures folders, plus every shader folder.
/// Pure filesystem work, no Vulkan; unit-tested.
namespace pupshade::fx {

struct ShaderRoots {
  std::vector<std::filesystem::path> shaders;
  std::vector<std::filesystem::path> textures;
};

/// $XDG_DATA_HOME/pupshade (~/.local/share/pupshade); empty if neither it nor HOME is set.
std::filesystem::path data_dir();

/// The default roots for a game running in `game_dir` (its working directory).
ShaderRoots default_roots(const std::filesystem::path& game_dir);

struct CatalogFile {
  /// Name relative to its shader folder, with '/' ("SweetFX/Vibrance.fx"). Settings use it.
  std::string name;
  std::filesystem::path path;
};

/// Everything found under the roots.
struct Catalog {
  std::vector<CatalogFile> files;  // sorted by name, case-insensitive
  std::vector<std::filesystem::path> include_dirs;
  std::vector<std::filesystem::path> texture_dirs;

  /// The file for a settings name: a catalog name, or an absolute path to a .fx file.
  std::optional<std::filesystem::path> resolve(const std::string& name) const;
};

/// One technique of a loaded effect, as the menu lists it.
struct TechniqueInfo {
  std::string name;
  std::string label;
  std::string tooltip;
  bool enabled_by_default = false;
  bool hidden = false;
};

/// What the menu shows for one shader file.
struct FileStatus {
  std::string name;
  bool loaded = false;
  std::string error;  // compile or load problem, empty if fine
  bool uses_depth = false;
  std::vector<TechniqueInfo> techniques;
  std::vector<UniformInfo> uniforms;
  std::vector<std::vector<float>> defaults;  // per uniform, the shader's initial values
};

/// The effect state the present thread publishes for the menu.
struct Status {
  std::vector<FileStatus> files;  // loaded or failed files, in chain order
  bool loading = false;
  bool supported = true;    // false when the game's Vulkan version is too old
  uint64_t generation = 0;  // bumps on every publish
};

/// Walks the roots (at most 6 levels deep, 4096 files, symlinks followed once).
Catalog scan(const ShaderRoots& roots);

}  // namespace pupshade::fx
