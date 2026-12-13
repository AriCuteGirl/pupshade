#include "cursor_theme.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>

#include "log.hpp"

namespace pupshade::cursor_theme {
namespace {

constexpr uint32_t kImageType = 0xfffd0002;  // Xcursor chunk type for a picture
constexpr uint32_t kMaxSide = 256;           // real cursors are at most 256 px
constexpr uint32_t kMaxToc = 1024;
constexpr std::uintmax_t kMaxFileBytes = 8u << 20;
constexpr int kMaxInheritDepth = 8;

/// Little-endian u32 at `offset`, if it fits.
std::optional<uint32_t> read_u32(std::span<const uint8_t> bytes, uint64_t offset) {
  if (offset > bytes.size() || bytes.size() - offset < 4) return std::nullopt;
  const uint8_t* p = bytes.data() + offset;
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}

std::string trim(std::string text) {
  const auto not_space = [](unsigned char c) { return !std::isspace(c); };
  text.erase(text.begin(), std::find_if(text.begin(), text.end(), not_space));
  text.erase(std::find_if(text.rbegin(), text.rend(), not_space).base(), text.end());
  return text;
}

/// `key=value` from an INI-style file, in `section` ("" = any section).
std::optional<std::string> ini_value(const std::filesystem::path& path, std::string_view section,
                                     std::string_view key) {
  std::ifstream file(path);
  if (!file) return std::nullopt;
  std::string line;
  std::string current;
  while (std::getline(file, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == ';') continue;
    if (line.front() == '[' && line.back() == ']') {
      current = line.substr(1, line.size() - 2);
      continue;
    }
    if (!section.empty() && current != section) continue;
    const auto equals = line.find('=');
    if (equals == std::string::npos || trim(line.substr(0, equals)) != key) continue;
    return trim(line.substr(equals + 1));
  }
  return std::nullopt;
}

std::optional<std::vector<uint8_t>> read_file(const std::filesystem::path& path) {
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  if (error || size == 0 || size > kMaxFileBytes) return std::nullopt;
  std::ifstream file(path, std::ios::binary);
  if (!file) return std::nullopt;
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
    return std::nullopt;
  return bytes;
}

/// A theme name must stay a single folder name inside the icon dirs.
bool safe_name(const std::string& name) {
  return !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos;
}

std::optional<uint32_t> parse_size(const std::string& text) {
  char* end = nullptr;
  const long value = std::strtol(text.c_str(), &end, 10);
  if (end == text.c_str() || *end != 0 || value < 8 || value > 256) return std::nullopt;
  return static_cast<uint32_t>(value);
}

std::filesystem::path home_dir() {
  const char* home = std::getenv("HOME");
  return home != nullptr && *home != 0 ? std::filesystem::path(home) : std::filesystem::path();
}

std::filesystem::path config_dir() {
  const char* xdg = std::getenv("XDG_CONFIG_HOME");
  if (xdg != nullptr && *xdg == '/') return xdg;
  const auto home = home_dir();
  return home.empty() ? home : home / ".config";
}

/// Depth-first through `theme` and what it inherits, for the first cursor file
/// named in `names`.
std::optional<std::filesystem::path> find_cursor(const Sources& sources, const std::string& theme,
                                                 std::span<const char* const> names,
                                                 std::set<std::string>& seen, int depth) {
  if (depth > kMaxInheritDepth || !safe_name(theme) || !seen.insert(theme).second) return std::nullopt;
  std::error_code error;
  for (const auto& dir : sources.icon_dirs) {
    for (const char* name : names) {
      const auto path = dir / theme / "cursors" / name;
      if (std::filesystem::is_regular_file(path, error)) return path;
    }
  }
  for (const auto& dir : sources.icon_dirs) {
    const auto inherits = ini_value(dir / theme / "index.theme", "Icon Theme", "Inherits");
    if (!inherits) continue;
    std::stringstream list(*inherits);
    std::string parent;
    while (std::getline(list, parent, ',')) {
      if (auto found = find_cursor(sources, trim(parent), names, seen, depth + 1)) return found;
    }
  }
  return std::nullopt;
}

}  // namespace

std::optional<Image> parse_xcursor(std::span<const uint8_t> bytes, uint32_t size) {
  if (bytes.size() < 16 || bytes[0] != 'X' || bytes[1] != 'c' || bytes[2] != 'u' || bytes[3] != 'r') {
    return std::nullopt;
  }
  const auto header_size = read_u32(bytes, 4);
  const auto toc_count = read_u32(bytes, 12);
  if (!header_size || !toc_count || *header_size < 16 || *toc_count == 0 || *toc_count > kMaxToc) {
    return std::nullopt;
  }

  // Pick the picture whose nominal size is closest to the one asked for; the
  // first one listed wins ties (animated cursors list their frames in order).
  std::optional<uint32_t> best_position;
  uint32_t best_size = 0;
  uint32_t best_distance = std::numeric_limits<uint32_t>::max();
  for (uint32_t i = 0; i < *toc_count; ++i) {
    const uint64_t entry = static_cast<uint64_t>(*header_size) + static_cast<uint64_t>(i) * 12;
    const auto type = read_u32(bytes, entry);
    const auto nominal = read_u32(bytes, entry + 4);
    const auto position = read_u32(bytes, entry + 8);
    if (!type || !nominal || !position) return std::nullopt;
    if (*type != kImageType) continue;
    const uint32_t distance = *nominal > size ? *nominal - size : size - *nominal;
    if (distance < best_distance) {
      best_distance = distance;
      best_size = *nominal;
      best_position = *position;
    }
  }
  if (!best_position) return std::nullopt;

  const uint64_t chunk = *best_position;
  const auto chunk_header = read_u32(bytes, chunk);
  const auto type = read_u32(bytes, chunk + 4);
  const auto width = read_u32(bytes, chunk + 16);
  const auto height = read_u32(bytes, chunk + 20);
  const auto hot_x = read_u32(bytes, chunk + 24);
  const auto hot_y = read_u32(bytes, chunk + 28);
  if (!chunk_header || !type || !width || !height || !hot_x || !hot_y) return std::nullopt;
  if (*chunk_header < 36 || *type != kImageType || *width == 0 || *height == 0 || *width > kMaxSide ||
      *height > kMaxSide || *hot_x >= *width || *hot_y >= *height) {
    return std::nullopt;
  }
  const uint64_t pixels = chunk + *chunk_header;
  const uint64_t count = static_cast<uint64_t>(*width) * *height;
  if (pixels > bytes.size() || (bytes.size() - pixels) / 4 < count) return std::nullopt;

  Image image{.width = *width,
              .height = *height,
              .hot_x = *hot_x,
              .hot_y = *hot_y,
              .nominal_size = best_size,
              .rgba = std::vector<uint8_t>(static_cast<size_t>(count) * 4)};
  for (uint64_t i = 0; i < count; ++i) {
    // Xcursor stores premultiplied ARGB; ImGui blends straight alpha.
    const uint32_t argb = *read_u32(bytes, pixels + i * 4);
    const uint32_t a = argb >> 24;
    const auto unpremultiply = [a](uint32_t c) {
      return a == 0 ? 0u : std::min(255u, (c * 255u + a / 2) / a);
    };
    uint8_t* out = image.rgba.data() + i * 4;
    out[0] = static_cast<uint8_t>(unpremultiply((argb >> 16) & 0xff));
    out[1] = static_cast<uint8_t>(unpremultiply((argb >> 8) & 0xff));
    out[2] = static_cast<uint8_t>(unpremultiply(argb & 0xff));
    out[3] = static_cast<uint8_t>(a);
  }
  return image;
}

Sources from_environment() {
  Sources sources;
  const auto home = home_dir();
  const auto kde = config_dir() / "kcminputrc";

  if (const char* theme = std::getenv("XCURSOR_THEME"); theme != nullptr && *theme != 0) {
    sources.theme = theme;
  } else if (auto value = ini_value(kde, "Mouse", "cursorTheme")) {
    sources.theme = *value;
  } else {
    sources.theme = "default";  // ~/.icons/default/index.theme points GNOME & co. at the real one
  }
  if (const char* size = std::getenv("XCURSOR_SIZE"); size != nullptr && parse_size(size)) {
    sources.size = *parse_size(size);
  } else if (auto value = ini_value(kde, "Mouse", "cursorSize"); value && parse_size(*value)) {
    sources.size = *parse_size(*value);
  }

  if (const char* path = std::getenv("XCURSOR_PATH"); path != nullptr && *path != 0) {
    std::stringstream list(path);
    std::string dir;
    while (std::getline(list, dir, ':')) {
      if (!dir.empty() && dir[0] == '~') dir = home.string() + dir.substr(1);
      if (!dir.empty() && dir[0] == '/') sources.icon_dirs.emplace_back(dir);
    }
  }
  if (!home.empty()) {
    const char* data = std::getenv("XDG_DATA_HOME");
    sources.icon_dirs.push_back(data != nullptr && *data == '/' ? std::filesystem::path(data) / "icons"
                                                                : home / ".local/share/icons");
    sources.icon_dirs.push_back(home / ".icons");
  }
  // Steam's runtime replaces /usr; the desktop's own themes are under /run/host.
  for (const char* dir : {"/run/host/usr/share/icons", "/usr/share/icons", "/usr/share/pixmaps"}) {
    sources.icon_dirs.emplace_back(dir);
  }
  return sources;
}

std::optional<Image> load(const Sources& sources, std::span<const char* const> names, uint32_t size) {
  std::optional<std::filesystem::path> path;
  for (const std::string& theme : {sources.theme, std::string("default"), std::string("Adwaita")}) {
    std::set<std::string> seen;
    path = find_cursor(sources, theme, names, seen, 0);
    if (path) break;
  }
  if (!path) {
    log::debug("cursor theme '{}': no '{}' cursor", sources.theme, names.empty() ? "" : names[0]);
    return std::nullopt;
  }
  const auto bytes = read_file(*path);
  if (!bytes) {
    log::debug("cursor {}: cannot read it", path->string());
    return std::nullopt;
  }
  auto image = parse_xcursor(*bytes, size);
  if (!image) {
    log::debug("cursor {}: not a cursor file this reads", path->string());
    return std::nullopt;
  }
  log::debug("menu cursor: {} ({} px)", path->string(), image->nominal_size);
  return image;
}

}  // namespace pupshade::cursor_theme
