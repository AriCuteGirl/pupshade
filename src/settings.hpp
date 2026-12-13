#pragma once

#include <sys/types.h>

#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "keybind.hpp"

/// Settings the menu edits and saves, one TOML file per game:
///   $XDG_CONFIG_HOME/pupshade/pupshade.toml          shared defaults (never written)
///   $XDG_CONFIG_HOME/pupshade/games/<game>.toml       per game, saved by the menu
/// Later files override earlier ones key by key.
namespace pupshade::settings {

struct Settings {
  bool effects = true;
  /// Clarity sharpening strength, 0..1.
  float sharpen = 0.6f;
  /// Clarity vibrance, -1..1.
  float vibrance = 0.3f;
  keybind::Binding menu_key{0, "Home"};
  keybind::Binding effects_key{0, "Delete"};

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
