#pragma once

#include <sys/types.h>

#include <ctime>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "keybind.hpp"

/// Settings the menu edits and saves, one TOML file per game:
///   $XDG_CONFIG_HOME/pupshade/pupshade.toml          shared defaults (never written)
///   $XDG_CONFIG_HOME/pupshade/games/<game>.toml       per game, saved by the menu
/// Later files override earlier ones key by key.
namespace pupshade::settings {

/// One technique in the effect chain. `file` is a shader file name relative to
/// a shader folder ("SweetFX/Vibrance.fx") or an absolute path. An empty
/// `technique` stands for every technique of the file.
struct FxEntry {
  std::string file;
  std::string technique;
  bool enabled = true;

  bool operator==(const FxEntry&) const = default;
};

/// User values of uniforms: file -> uniform name -> values. Missing = shader default.
using FxValues = std::map<std::string, std::map<std::string, std::vector<float>>>;

/// The ReShade FX part of the settings, [fx] in the files and in presets.
struct FxSettings {
  /// Techniques in drawing order. Unset means "not given here" (files merge).
  std::optional<std::vector<FxEntry>> chain;
  FxValues values;
  /// Name of the preset this came from, shown in the menu; empty if none.
  std::string preset;

  bool operator==(const FxSettings&) const = default;
};

/// How the game stores depth, for shaders that read it (ReShade's
/// RESHADE_DEPTH_* macros). Defaults match ReShade.fxh's, which fit most
/// DXVK/VKD3D games.
struct DepthSettings {
  bool reversed = true;      // near is 1, far is 0
  bool upside_down = false;  // depth is stored flipped vertically
  bool logarithmic = false;
  float far_plane = 1000.0f;  // for linearising: 1 to 100000
  /// Track the game's depth at all. Off by default: watching every draw and making the
  /// game's depth buffers copyable can cost frames. Read when the game starts.
  bool enabled = false;

  bool operator==(const DepthSettings&) const = default;
};

/// A screen area effects leave alone, in 0..1 of the frame (left, top, right, bottom).
struct HudBox {
  float left = 0.0f;
  float top = 0.0f;
  float right = 0.0f;
  float bottom = 0.0f;

  bool operator==(const HudBox&) const = default;
};

/// Most boxes a game can have (they travel to the GPU as push constants).
inline constexpr size_t kMaxHudBoxes = 7;

/// HUD protection: inside the boxes the game's own picture shows through.
struct HudSettings {
  bool enabled = true;
  std::vector<HudBox> boxes;

  bool operator==(const HudSettings&) const = default;
};

/// Orders the edges and clamps to the frame. False when nothing is left (no area).
bool normalize(HudBox& box);

struct Settings {
  bool effects = true;
  /// Whether the built-in Clarity pass is in use. Off until added from the menu.
  bool clarity = false;
  /// Clarity sharpening strength, 0..1.
  float sharpen = 0.6f;
  /// Clarity vibrance, -1..1.
  float vibrance = 0.3f;
  keybind::Binding menu_key{0, "Home"};
  keybind::Binding effects_key{0, "Delete"};
  FxSettings fx;
  DepthSettings depth;
  HudSettings hud;

  bool operator==(const Settings&) const = default;
};

/// The outcome of reading one file. `error` is empty on success; otherwise it
/// says what was wrong and where, and the settings keep their previous values
/// for anything that could not be read.
struct Parsed {
  Settings settings;
  std::string error;
  /// Keys PupShade does not know (typos, newer versions). Logged, not fatal.
  std::vector<std::string> unknown;
};

/// Reads TOML `text` on top of `base`. A syntax error rejects the whole text;
/// a bad value rejects only that value.
Parsed parse(std::string_view text, const Settings& base);

/// The file contents for `settings`, with a header comment naming `game`.
std::string serialize(const Settings& settings, std::string_view game);

/// A preset file: only the [fx] table. Same rules as parse().
struct ParsedPreset {
  FxSettings fx;
  std::string error;
};
ParsedPreset parse_preset(std::string_view text);
std::string serialize_preset(const FxSettings& fx, std::string_view name);

/// $XDG_CONFIG_HOME/pupshade/presets/<name>.toml for a preset name; nullopt if the
/// name is unusable (empty, or nothing printable left after cleaning).
std::optional<std::filesystem::path> preset_path(std::string_view name);
/// Preset names found in the presets folder, sorted.
std::vector<std::string> list_presets();
/// Reads or writes a preset file. Return an error message, or empty.
std::string load_preset(std::string_view name, FxSettings& out);
std::string save_preset(std::string_view name, const FxSettings& fx);

/// When the small "Effects on/off" pill shows while the menu is closed.
enum class StatusShow : uint8_t { OnToggle, Always, Never };
/// Where that pill sits.
enum class StatusPlace : uint8_t { TopLeft, TopCenter, TopRight, BottomLeft, BottomCenter, BottomRight };

/// Menu preferences shared by every game ($XDG_CONFIG_HOME/pupshade/menu.toml).
struct MenuPrefs {
  std::string theme = "pink";  // unknown names are handled by the menu
  StatusShow status = StatusShow::OnToggle;
  StatusPlace status_place = StatusPlace::TopCenter;
  bool show_fps = false;

  bool operator==(const MenuPrefs&) const = default;
};
/// Missing or broken files read as the defaults.
MenuPrefs load_menu_prefs();
/// Returns an error message, or empty.
std::string save_menu_prefs(const MenuPrefs& prefs);

/// Writes `text` to `path` atomically (temporary file, then rename), creating the
/// directory if needed. Returns an error message, or empty.
std::string write_atomic(const std::filesystem::path& path, const std::string& text);
/// Reads a small text file (settings size). Sets `missing` when it does not exist.
/// Returns an error message, or empty.
std::string read_small_file(const std::filesystem::path& path, std::string& text, bool& missing);

/// $XDG_CONFIG_HOME/pupshade, or ~/.config/pupshade; empty if neither is known.
std::filesystem::path config_dir();

/// A file name for the game's settings: the exe name, lowercased and made safe.
std::string game_file_name(std::string_view exe_name);

/// One settings file on disk. Remembers what it last read or wrote, so it can
/// tell edits made outside the game from its own saves.
class File {
 public:
  explicit File(std::filesystem::path path) : path_(std::move(path)) {}

  const std::filesystem::path& path() const { return path_; }

  /// Merges the file into `settings`. A missing file is not an error.
  /// Returns an error message, or an empty string.
  std::string load(Settings& settings, std::vector<std::string>* unknown = nullptr);

  /// True if the file was created, changed or deleted since the last load or save.
  bool changed_on_disk() const;

  /// Writes `settings` atomically (temporary file, then rename), creating the
  /// directory if needed. A symlinked file is updated where it points.
  /// Returns an error message, or an empty string.
  std::string save(const Settings& settings, std::string_view game);

 private:
  struct Stamp {
    bool exists = false;
    ino_t inode = 0;
    off_t size = 0;
    timespec mtime{};

    bool operator==(const Stamp& other) const {
      return exists == other.exists && inode == other.inode && size == other.size &&
             mtime.tv_sec == other.mtime.tv_sec && mtime.tv_nsec == other.mtime.tv_nsec;
    }
  };
  Stamp stamp() const;

  std::filesystem::path path_;
  Stamp seen_;
};

}  // namespace pupshade::settings
