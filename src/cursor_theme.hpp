#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pupshade::cursor_theme {

/// One cursor picture, ready to upload: straight-alpha RGBA, row by row.
struct Image {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t hot_x = 0;  // the pixel that points
  uint32_t hot_y = 0;
  uint32_t nominal_size = 0;  // the size the theme made it for, e.g. 24
  std::vector<uint8_t> rgba;
};

/// Reads an Xcursor file (the format of every X/Wayland cursor theme) and
/// returns its first picture at the nominal size closest to `size`. Returns
/// nullopt for anything malformed; never reads past `bytes`.
std::optional<Image> parse_xcursor(std::span<const uint8_t> bytes, uint32_t size);

/// Where the desktop's cursor theme comes from. Filled from the environment
/// and config files by from_environment(); tests build their own.
struct Sources {
  std::string theme;   // XCURSOR_THEME, KDE's cursorTheme or GNOME's index.theme
  uint32_t size = 24;  // XCURSOR_SIZE or KDE's cursorSize
  std::vector<std::filesystem::path> icon_dirs;
};

/// The user's cursor theme and size as the desktop sets them, and the icon
/// folders to search, including the host's /usr under Steam's runtime
/// (/run/host/usr).
Sources from_environment();

/// Finds the first of `names` in the theme (following Inherits=), e.g.
/// {"default", "left_ptr"}, and loads it at the given size. nullopt when there
/// is none; the reason is logged at debug level.
std::optional<Image> load(const Sources& sources, std::span<const char* const> names, uint32_t size);

}  // namespace pupshade::cursor_theme
