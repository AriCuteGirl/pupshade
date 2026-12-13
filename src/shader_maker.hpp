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
/// in the menu, presets, sharing) works on it unchanged. The recipe rides
/// along inside the file as `//@` comment lines, so a made shader can be opened
/// and edited again. Pure text work, no Vulkan; unit-tested.
///
/// A recipe is either a list (blocks run top to bottom) or a graph: nodes wired
/// port to port between a "game" node and an "output" node, with Mix and Mask
/// nodes for branching. Lists are what the Blocks view edits; to_graph() and
/// to_list() convert, and generate() writes both the same way.
namespace pupshade::maker {

enum class ParamKind : uint8_t { Slider, Colour, Choice };

struct ParamDef {
  const char* key;  // part of the uniform name: letters only
  const char* label;
  ParamKind kind;
  float min;
  float max;
  float step;  // 0: continuous
  std::array<float, 3> fallback;
  const char* items = nullptr;  // Choice: entries separated by '|'; the value is the index
};

/// What a port carries: a picture (float3) or a mask (one float, 0 to 1).
enum class PortKind : uint8_t { Picture, Mask };

struct Port {
  const char* name;
  PortKind kind;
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
  /// `$N` is input N. A picture node starts with c = input 0 and leaves its
  /// result in c; a mask node leaves its result in `float m`.
  const char* code;
  std::vector<Port> inputs = {{"Picture", PortKind::Picture}};
  PortKind output = PortKind::Picture;
};

/// Every block, in the order the menu offers them.
std::span<const BlockDef> blocks();
const BlockDef* find_block(std::string_view type);

/// Node types with no definition: where the game's picture comes in, and where the result goes.
inline constexpr std::string_view kGameType = "game";
inline constexpr std::string_view kOutputType = "output";
/// An input with nothing wired to it.
inline constexpr int32_t kUnlinked = -1;

struct Block {
  std::string type;
  uint32_t id = 0;  // unique in its recipe; keeps uniform names stable when blocks move
  bool enabled = true;
  /// Per parameter of the block's definition, in order (1 or 3 numbers each).
  std::vector<std::vector<float>> values;
  /// Graphs only: per input port, the id of the node wired to it, or kUnlinked.
  /// An unlinked picture input reads the game's picture; an unlinked mask is all 1.
  std::vector<int32_t> inputs;
  std::array<float, 2> pos{};  // place on the node canvas

  bool operator==(const Block&) const = default;
};

struct Recipe {
  std::string name;
  std::vector<Block> blocks;
  bool graph = false;  // false: blocks run in order and `inputs` is unused

  bool operator==(const Recipe&) const = default;
};

/// True for blocks the Blocks view can hold: one picture in, one picture out.
bool fits_list(const BlockDef& def);
bool is_io(std::string_view type);
/// The kinds of a node's input ports, and of its output (nullopt: the output node has none).
std::vector<PortKind> input_kinds(const Block& block);
std::optional<PortKind> output_kind(const Block& block);

/// The same recipe as a graph: game -> each block in order -> output. Graphs come back unchanged.
Recipe to_graph(const Recipe& recipe);
/// The graph as a list, if it is one straight line of list blocks from game to output.
std::optional<Recipe> to_list(const Recipe& graph);
/// Whether wiring node `from`'s output into input `port` of node `to` is allowed:
/// both exist, the kinds match, and it makes no loop.
bool can_link(const Recipe& graph, uint32_t from, uint32_t to, size_t port);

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
