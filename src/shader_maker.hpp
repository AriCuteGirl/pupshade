#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// The shader maker: players stack ready-made blocks (tint, grain, blur, fog...)
/// and get a normal ReShade FX file, so everything else (the chain, uniforms
/// in the menu, presets, sharing) works on it unchanged. The block list rides
/// along inside the file as `//@` comment lines, so a made shader can be opened
/// and edited again. Pure text work, no Vulkan; unit-tested.
namespace pupshade::maker {

enum class ParamKind : uint8_t { Slider, Colour };

struct ParamDef {
  const char* key;  // part of the uniform name: letters only
  const char* label;
  ParamKind kind;
  float min;
  float max;
  float step;  // 0: continuous
  std::array<float, 3> fallback;
};

/// How a block gets its input.
enum class BlockKind : uint8_t {
  Colour,  // changes each pixel on its own
  Sample,  // reads neighbouring pixels, so it starts a new pass
  Depth,   // reads the game's depth
};

struct BlockDef {
  const char* type;  // stable id saved in files
  const char* name;
  const char* description;
  BlockKind kind;
  std::vector<ParamDef> params;
  /// HLSL working on `float3 c` (and `uv`, `px`); `{Key}` stands for a parameter.
  const char* code;
};

/// Every block, in the order the menu offers them.
std::span<const BlockDef> blocks();
const BlockDef* find_block(std::string_view type);

struct Block {
  std::string type;
  uint32_t id = 0;  // unique in its recipe; keeps uniform names stable when blocks move
  bool enabled = true;
  /// Per parameter of the block's definition, in order (1 or 3 numbers each).
  std::vector<std::vector<float>> values;

  bool operator==(const Block&) const = default;
};

struct Recipe {
  std::string name;
  std::vector<Block> blocks;

  bool operator==(const Recipe&) const = default;
};

/// A new block of `type` with its default values and the next free id; nullopt if unknown.
std::optional<Block> make_block(const Recipe& recipe, std::string_view type);

/// The uniform a parameter of a block becomes, e.g. "B3_Strength".
std::string uniform_name(const Block& block, const ParamDef& param);

/// The complete .fx file for `recipe` (its blocks as defaults, plus the recipe itself).
std::string generate(const Recipe& recipe);
/// Reads a recipe back from a file made by generate(); nullopt for any other file.
std::optional<Recipe> parse(std::string_view fx_text);

/// Turns a shown name into something safe for a file name: letters, digits,
/// spaces, '-' and '_', at most 40 characters. Empty if nothing usable is left.
std::string clean_name(std::string_view name);

/// $XDG_DATA_HOME/pupshade/shaders/My Shaders (empty if no data dir is known).
std::filesystem::path folder();
/// The catalog name of a made shader ("My Shaders/<name>.fx").
std::string catalog_name(std::string_view clean);
/// Writes `recipe` as folder()/<clean name>.fx. Returns an error message, or empty.
std::string save(const Recipe& recipe);
/// Deletes folder()/<name>.fx, but only if it is a shader the maker wrote.
/// Returns an error message, or empty.
std::string remove(std::string_view name);
/// Recipes of the shaders in folder(), sorted by name.
std::vector<Recipe> list();

}  // namespace pupshade::maker
