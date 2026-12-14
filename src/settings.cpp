#include "settings.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <system_error>

#include "helper_channel.hpp"  // sanitize_key

#define TOML_ENABLE_FORMATTERS 0
#include <toml.hpp>

namespace pupshade::settings {
namespace {

// Settings files are a few KiB (more with many effect values); anything far bigger is not ours.
constexpr off_t kMaxFileSize = 1024 * 1024;
constexpr size_t kMaxChain = 256;
constexpr size_t kMaxValues = 64;  // per uniform (float4x4 is 16; arrays rarely more)

std::string errno_text(int error) { return std::generic_category().message(error); }

/// Collects every problem with its line; the menu shows the first.
class Problems {
 public:
  void add(const toml::node& node, std::string_view message) {
    add(std::format("line {}: {}", node.source().begin.line, message));
  }
  void add(std::string message) {
    if (!first_.empty()) {
      ++more_;
      return;
    }
    first_ = std::move(message);
  }
  std::string text() const {
    if (more_ == 0) return first_;
    return std::format("{} (and {} more)", first_, more_);
  }

 private:
  std::string first_;
  int more_ = 0;
};

void read_number(const toml::node& node, std::string_view name, float min, float max, float& out,
                 Problems& problems) {
  const std::optional<double> value = node.value<double>();
  if (!node.is_number() || !value || !std::isfinite(*value)) {
    problems.add(node, std::format("'{}' must be a number from {} to {}", name, min, max));
    return;
  }
  out = std::clamp(static_cast<float>(*value), min, max);
}

void read_bool(const toml::node& node, std::string_view name, bool& out, Problems& problems) {
  if (const auto* value = node.as_boolean()) {
    out = value->get();
  } else {
    problems.add(node, std::format("'{}' must be true or false", name));
  }
}

void read_binding(const toml::node& node, std::string_view name, keybind::Binding& out, Problems& problems) {
  const auto* value = node.as_string();
  const std::optional<keybind::Binding> binding =
      value != nullptr ? keybind::parse(value->get()) : std::nullopt;
  if (!binding) {
    problems.add(node, std::format("'{}' must be a key name such as \"Home\" or \"Ctrl+F10\"", name));
  } else if (keybind::is_reserved(*binding)) {
    problems.add(node, std::format("'{}' cannot be Escape: it always closes the menu", name));
  } else {
    out = *binding;
  }
}

/// Calls `read` for each entry of the table `name`, reporting unknown keys.
template <typename Read>
void read_table(const toml::table& root, std::string_view name, Problems& problems,
                std::vector<std::string>& unknown, Read read) {
  const toml::node* node = root.get(name);
  if (node == nullptr) return;
  const toml::table* table = node->as_table();
  if (table == nullptr) {
    problems.add(*node, std::format("'{}' must be a table, written [{}]", name, name));
    return;
  }
  for (const auto& [key, value] : *table) {
    if (!read(key.str(), value)) unknown.push_back(std::format("{}.{}", name, key.str()));
  }
}

/// A TOML basic string: quotes, backslashes and control characters escaped.
std::string toml_string(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
          out += std::format("\\u{:04X}", static_cast<unsigned char>(c));
        } else {
          out += c;
        }
    }
  }
  return out + "\"";
}

/// Reads [hud] on top of `hud`.
void read_hud(const toml::node& node, HudSettings& hud, Problems& problems,
              std::vector<std::string>& unknown) {
  const toml::table* table = node.as_table();
  if (table == nullptr) {
    problems.add(node, "'hud' must be a table, written [hud]");
    return;
  }
  for (const auto& [key, value] : *table) {
    if (key == "enabled") {
      read_bool(value, "enabled", hud.enabled, problems);
    } else if (key == "boxes") {
      const toml::array* array = value.as_array();
      if (array == nullptr) {
        problems.add(value, "'hud.boxes' must be a list of [left, top, right, bottom]");
        continue;
      }
      std::vector<HudBox> boxes;
      for (const toml::node& item : *array) {
        const toml::array* edges = item.as_array();
        std::array<float, 4> v{};
        bool good = edges != nullptr && edges->size() == 4;
        for (size_t i = 0; good && i < 4; ++i) {
          const std::optional<double> d = (*edges)[i].value<double>();
          good = (*edges)[i].is_number() && d && std::isfinite(*d);
          if (good) v[i] = static_cast<float>(*d);
        }
        HudBox box{v[0], v[1], v[2], v[3]};
        if (!good || !normalize(box)) {
          problems.add(item, "every hud box is [left, top, right, bottom], numbers from 0 to 1");
          continue;
        }
        if (boxes.size() == kMaxHudBoxes) {
          problems.add(item, std::format("hud.boxes holds at most {} boxes", kMaxHudBoxes));
          break;
        }
        boxes.push_back(box);
      }
      hud.boxes = std::move(boxes);
    } else {
      unknown.push_back(std::format("hud.{}", key.str()));
    }
  }
}

/// Reads [fx] on top of `fx`.
void read_fx(const toml::node& node, FxSettings& fx, Problems& problems, std::vector<std::string>& unknown) {
  const toml::table* table = node.as_table();
  if (table == nullptr) {
    problems.add(node, "'fx' must be a table, written [fx]");
    return;
  }
  for (const auto& [key, value] : *table) {
    if (key == "preset") {
      if (const auto* text = value.as_string()) {
        fx.preset = text->get();
      } else {
        problems.add(value, "'fx.preset' must be a string");
      }
    } else if (key == "chain") {
      const toml::array* array = value.as_array();
      if (array == nullptr) {
        problems.add(value, "'fx.chain' must be a list of { file = \"...\", technique = \"...\" }");
        continue;
      }
      std::vector<FxEntry> chain;
      for (const toml::node& item : *array) {
        const toml::table* entry = item.as_table();
        const toml::node* file = entry != nullptr ? entry->get("file") : nullptr;
        if (file == nullptr || !file->is_string() || file->as_string()->get().empty()) {
          problems.add(item, "every fx.chain entry needs file = \"...\"");
          continue;
        }
        FxEntry e;
        e.file = file->as_string()->get();
        for (const auto& [entry_key, entry_value] : *entry) {
          if (entry_key == "file") continue;
          if (entry_key == "technique") {
            if (const auto* text = entry_value.as_string())
              e.technique = text->get();
            else
              problems.add(entry_value, "'technique' must be a string");
          } else if (entry_key == "enabled") {
            read_bool(entry_value, "enabled", e.enabled, problems);
          } else {
            unknown.push_back(std::format("fx.chain.{}", entry_key.str()));
          }
        }
        if (chain.size() == kMaxChain) {
          problems.add(item, std::format("fx.chain holds at most {} entries", kMaxChain));
          break;
        }
        chain.push_back(std::move(e));
      }
      fx.chain = std::move(chain);
    } else if (key == "values") {
      const toml::table* files = value.as_table();
      if (files == nullptr) {
        problems.add(value, "'fx.values' must be a table of [fx.values.\"File.fx\"] tables");
        continue;
      }
      for (const auto& [file, uniforms_node] : *files) {
        const toml::table* uniforms = uniforms_node.as_table();
        if (uniforms == nullptr) {
          problems.add(uniforms_node, std::format("fx.values.\"{}\" must be a table", file.str()));
          continue;
        }
        auto& out = fx.values[std::string(file.str())];
        for (const auto& [name, v] : *uniforms) {
          std::vector<float> numbers;
          bool good = true;
          auto take = [&](const toml::node& n) {
            if (const auto* b = n.as_boolean()) {
              numbers.push_back(b->get() ? 1.0f : 0.0f);
            } else if (const std::optional<double> d = n.value<double>();
                       n.is_number() && d && std::isfinite(*d)) {
              numbers.push_back(static_cast<float>(*d));
            } else {
              good = false;
            }
          };
          if (const toml::array* list = v.as_array()) {
            for (const toml::node& n : *list) take(n);
          } else {
            take(v);
          }
          if (!good || numbers.empty() || numbers.size() > kMaxValues) {
            problems.add(
                v, std::format("fx value '{}' must be a number, true/false or a list of up to {} numbers",
                               name.str(), kMaxValues));
            continue;
          }
          out[std::string(name.str())] = std::move(numbers);
        }
      }
    } else {
      unknown.push_back(std::format("fx.{}", key.str()));
    }
  }
}

/// The [hud] table as TOML text (empty while it holds the defaults).
std::string write_hud(const HudSettings& hud) {
  if (hud == HudSettings{}) return {};
  std::string out =
      std::format("\n[hud]  # boxes effects leave alone, 0..1 of the screen\nenabled = {}\n", hud.enabled);
  out += "boxes = [\n";
  for (const HudBox& b : hud.boxes) {
    out += std::format("  [{:.4f}, {:.4f}, {:.4f}, {:.4f}],\n", b.left, b.top, b.right, b.bottom);
  }
  return out + "]\n";
}

/// The [fx] table as TOML text (empty when there is nothing to say).
std::string write_fx(const FxSettings& fx) {
  std::string out;
  if (!fx.chain && fx.values.empty() && fx.preset.empty()) return out;
  out += "[fx]\n";
  if (!fx.preset.empty()) out += "preset = " + toml_string(fx.preset) + "\n";
  if (fx.chain) {
    out += "# Drawn top to bottom. technique = \"\" means every technique in the file.\n";
    out += "chain = [\n";
    for (const FxEntry& e : *fx.chain) {
      out += std::format("  {{ file = {}, technique = {}, enabled = {} }},\n", toml_string(e.file),
                         toml_string(e.technique), e.enabled);
    }
    out += "]\n";
  }
  for (const auto& [file, uniforms] : fx.values) {
    if (uniforms.empty()) continue;
    out += "\n[fx.values." + toml_string(file) + "]\n";
    for (const auto& [name, values] : uniforms) {
      out += toml_string(name) + " = ";
      if (values.size() == 1) {
        out += std::format("{}", values[0]);
      } else {
        out += "[";
        for (size_t i = 0; i < values.size(); ++i) out += std::format("{}{}", i ? ", " : "", values[i]);
        out += "]";
      }
      out += "\n";
    }
  }
  return out;
}

}  // namespace

/// Writes `text` to `path` atomically (temporary file, then rename), creating the
/// directory if needed. A symlinked file is updated where it points.
std::string write_atomic(const std::filesystem::path& path, const std::string& text) {
  std::error_code ec;
  // Write through a symlink (dotfile managers) instead of replacing it.
  std::filesystem::path target = path;
  if (std::filesystem::is_symlink(path, ec)) {
    target = std::filesystem::weakly_canonical(path, ec);
    if (ec) return std::format("cannot follow {}: {}", path.string(), ec.message());
  }
  std::filesystem::create_directories(target.parent_path(), ec);
  if (ec) return std::format("cannot create {}: {}", target.parent_path().string(), ec.message());

  const std::filesystem::path temp = target.string() + std::format(".tmp-{}", ::getpid());
  ::unlink(temp.c_str());  // a leftover from a crashed save; ENOENT is the normal case
  const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
  if (fd < 0) return std::format("cannot write {}: {}", temp.string(), errno_text(errno));
  size_t done = 0;
  int write_error = 0;
  while (done < text.size()) {
    const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      write_error = n < 0 ? errno : EIO;
      break;
    }
    done += static_cast<size_t>(n);
  }
  if (::close(fd) != 0 && write_error == 0) write_error = errno;
  // No fsync: it can stall a frame for tens of milliseconds. Rename-over-existing
  // is ordered after the data on ext4, btrfs and xfs, so a crash leaves the old
  // file or the new one, never a torn one.
  if (write_error == 0 && ::rename(temp.c_str(), target.c_str()) != 0) write_error = errno;
  if (write_error != 0) {
    ::unlink(temp.c_str());
    return std::format("cannot save {}: {}", target.string(), errno_text(write_error));
  }
  return {};
}

/// Reads a whole regular file of at most kMaxFileSize bytes. Sets `missing` for ENOENT.
std::string read_small_file(const std::filesystem::path& path, std::string& text, bool& missing) {
  missing = false;
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    if (errno == ENOENT) {
      missing = true;
      return {};
    }
    return std::format("cannot open {}: {}", path.string(), errno_text(errno));
  }
  struct stat info {};
  std::string error;
  if (::fstat(fd, &info) != 0) {
    error = std::format("cannot read {}: {}", path.string(), errno_text(errno));
  } else if (!S_ISREG(info.st_mode)) {
    error = std::format("{} is not a regular file", path.string());
  } else if (info.st_size > kMaxFileSize) {
    error = std::format("{} is too big ({} bytes, limit {})", path.string(), info.st_size, kMaxFileSize);
  } else {
    text.resize(static_cast<size_t>(info.st_size));
    size_t done = 0;
    while (done < text.size()) {
      const ssize_t n = ::read(fd, text.data() + done, text.size() - done);
      if (n < 0 && errno == EINTR) continue;
      if (n < 0) {
        error = std::format("cannot read {}: {}", path.string(), errno_text(errno));
        break;
      }
      if (n == 0) break;  // shrank while reading; parse what is there
      done += static_cast<size_t>(n);
    }
    text.resize(done);
  }
  ::close(fd);
  return error;
}

Parsed parse(std::string_view text, const Settings& base) {
  Parsed parsed{base, {}, {}};
  toml::table root;
  try {
    root = toml::parse(text);
  } catch (const toml::parse_error& error) {
    parsed.error = std::format("line {}: {}", error.source().begin.line, error.description());
    return parsed;
  }

  Problems problems;
  Settings& s = parsed.settings;
  for (const auto& [key, value] : root) {
    if (key != "effects" && key != "clarity" && key != "keys" && key != "fx" && key != "depth" &&
        key != "hud")
      parsed.unknown.emplace_back(key.str());
  }
  if (const toml::node* fx = root.get("fx")) read_fx(*fx, s.fx, problems, parsed.unknown);
  if (const toml::node* hud = root.get("hud")) read_hud(*hud, s.hud, problems, parsed.unknown);
  read_table(root, "effects", problems, parsed.unknown, [&](std::string_view key, const toml::node& value) {
    if (key != "enabled") return false;
    read_bool(value, "enabled", s.effects, problems);
    return true;
  });
  read_table(root, "clarity", problems, parsed.unknown, [&](std::string_view key, const toml::node& value) {
    if (key == "enabled") {
      read_bool(value, "enabled", s.clarity, problems);
    } else if (key == "sharpen") {
      read_number(value, key, 0.0f, 1.0f, s.sharpen, problems);
    } else if (key == "vibrance") {
      read_number(value, key, -1.0f, 1.0f, s.vibrance, problems);
    } else {
      return false;
    }
    return true;
  });
  read_table(root, "depth", problems, parsed.unknown, [&](std::string_view key, const toml::node& value) {
    if (key == "enabled") {
      read_bool(value, "enabled", s.depth.enabled, problems);
    } else if (key == "reversed") {
      read_bool(value, "reversed", s.depth.reversed, problems);
    } else if (key == "upside_down") {
      read_bool(value, "upside_down", s.depth.upside_down, problems);
    } else if (key == "logarithmic") {
      read_bool(value, "logarithmic", s.depth.logarithmic, problems);
    } else if (key == "far_plane") {
      read_number(value, key, 1.0f, 100000.0f, s.depth.far_plane, problems);
    } else {
      return false;
    }
    return true;
  });
  read_table(root, "keys", problems, parsed.unknown, [&](std::string_view key, const toml::node& value) {
    if (key == "menu") {
      read_binding(value, key, s.menu_key, problems);
    } else if (key == "effects") {
      read_binding(value, key, s.effects_key, problems);
    } else {
      return false;
    }
    return true;
  });
  if (s.menu_key == s.effects_key) {
    problems.add(std::format("keys: menu and effects are both {}; using {} for the menu and {} for effects",
                             keybind::to_string(s.menu_key), keybind::to_string(base.menu_key),
                             keybind::to_string(base.effects_key)));
    s.menu_key = base.menu_key;
    s.effects_key = base.effects_key;
  }
  parsed.error = problems.text();
  return parsed;
}

std::string serialize(const Settings& s, std::string_view game) {
  // Key names only hold [A-Za-z0-9_+] (keybind::parse), so quoting them is safe.
  return std::format(
      "# PupShade settings for {}\n"
      "# Saved by the in-game menu. Edits made while the game runs apply live.\n"
      "# Keys are X11 key names (Home, F10, Scroll_Lock, a), optionally with\n"
      "# Ctrl+, Shift+, Alt+ or Super+ in front.\n"
      "\n"
      "[effects]\n"
      "enabled = {}\n"
      "\n"
      "[clarity]\n"
      "enabled = {}\n"
      "sharpen = {:.3f}   # 0 to 1\n"
      "vibrance = {:.3f}  # -1 to 1\n"
      "\n"
      "[depth]  # how this game stores depth, for shaders that use it\n"
      "enabled = {}  # track depth at all (costs some speed; applies after a restart)\n"
      "reversed = {}\n"
      "upside_down = {}\n"
      "logarithmic = {}\n"
      "far_plane = {:.1f}\n"
      "\n"
      "[keys]\n"
      "menu = \"{}\"\n"
      "effects = \"{}\"\n"
      "{}",
      game, s.effects, s.clarity, s.sharpen, s.vibrance, s.depth.enabled, s.depth.reversed,
      s.depth.upside_down, s.depth.logarithmic, s.depth.far_plane, keybind::to_string(s.menu_key),
      keybind::to_string(s.effects_key),
      write_hud(s.hud) + (s.fx == FxSettings{} ? "" : "\n" + write_fx(s.fx)));
}

bool normalize(HudBox& box) {
  if (box.left > box.right) std::swap(box.left, box.right);
  if (box.top > box.bottom) std::swap(box.top, box.bottom);
  box.left = std::clamp(box.left, 0.0f, 1.0f);
  box.right = std::clamp(box.right, 0.0f, 1.0f);
  box.top = std::clamp(box.top, 0.0f, 1.0f);
  box.bottom = std::clamp(box.bottom, 0.0f, 1.0f);
  return box.right - box.left > 0.001f && box.bottom - box.top > 0.001f;
}

namespace {

constexpr std::array<std::string_view, 3> kStatusShowNames{"toggle", "always", "never"};
constexpr std::array<std::string_view, 6> kStatusPlaceNames{"top-left",    "top-center",    "top-right",
                                                            "bottom-left", "bottom-center", "bottom-right"};

template <typename Enum, size_t N>
Enum enum_named(const std::array<std::string_view, N>& names, std::string_view name, Enum fallback) {
  for (size_t i = 0; i < N; ++i) {
    if (names[i] == name) return static_cast<Enum>(i);
  }
  return fallback;
}

}  // namespace

MenuPrefs load_menu_prefs() {
  MenuPrefs prefs;
  const std::filesystem::path dir = config_dir();
  if (dir.empty()) return prefs;
  std::string text;
  bool missing = false;
  if (!read_small_file(dir / "menu.toml", text, missing).empty() || missing) return prefs;
  try {
    const toml::table root = toml::parse(text);
    prefs.theme = root["theme"].value_or(prefs.theme);
    prefs.status = enum_named(kStatusShowNames, root["status"].value_or(std::string()), prefs.status);
    prefs.status_place =
        enum_named(kStatusPlaceNames, root["status_position"].value_or(std::string()), prefs.status_place);
    prefs.show_fps = root["show_fps"].value_or(prefs.show_fps);
  } catch (const toml::parse_error&) {
    // A broken file only loses these preferences; the menu still opens with the defaults.
  }
  return prefs;
}

std::string save_menu_prefs(const MenuPrefs& prefs) {
  const std::filesystem::path dir = config_dir();
  if (dir.empty()) return "neither XDG_CONFIG_HOME nor HOME is set";
  return write_atomic(
      dir / "menu.toml",
      std::format("# PupShade menu, shared by every game. Saved by the menu.\n"
                  "theme = {}\n"
                  "status = {}           # toggle, always or never\n"
                  "status_position = {}  # top-left, top-center, top-right, bottom-left, ...\n"
                  "show_fps = {}\n",
                  toml_string(prefs.theme), toml_string(kStatusShowNames[static_cast<size_t>(prefs.status)]),
                  toml_string(kStatusPlaceNames[static_cast<size_t>(prefs.status_place)]), prefs.show_fps));
}

std::filesystem::path config_dir() {
  // Only absolute XDG paths count (XDG Base Directory spec).
  if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr && xdg[0] == '/') {
    return std::filesystem::path(xdg) / "pupshade";
  }
  if (const char* home = std::getenv("HOME"); home != nullptr && home[0] == '/') {
    return std::filesystem::path(home) / ".config" / "pupshade";
  }
  return {};
}

std::string game_file_name(std::string_view exe_name) {
  std::string key(exe_name.substr(0, 128));
  sanitize_key(key.data());
  // Never ".", ".." or a hidden file.
  if (key.empty() || key.front() == '.') key.insert(0, "game");
  return key + ".toml";
}

File::Stamp File::stamp() const {
  struct stat info {};
  if (::stat(path_.c_str(), &info) != 0) return {};
  return {true, info.st_ino, info.st_size, info.st_mtim};
}

bool File::changed_on_disk() const { return !(stamp() == seen_); }

std::string File::load(Settings& settings, std::vector<std::string>* unknown) {
  seen_ = stamp();
  std::string text;
  bool missing = false;
  if (std::string error = read_small_file(path_, text, missing); !error.empty() || missing) return error;
  Parsed parsed = parse(text, settings);
  if (unknown != nullptr) *unknown = std::move(parsed.unknown);
  settings = parsed.settings;
  return parsed.error;
}

std::string File::save(const Settings& settings, std::string_view game) {
  if (std::string error = write_atomic(path_, serialize(settings, game)); !error.empty()) return error;
  seen_ = stamp();
  return {};
}

ParsedPreset parse_preset(std::string_view text) {
  ParsedPreset result;
  toml::table root;
  try {
    root = toml::parse(text);
  } catch (const toml::parse_error& error) {
    result.error = std::format("line {}: {}", error.source().begin.line, error.description());
    return result;
  }
  Problems problems;
  std::vector<std::string> unknown;
  if (const toml::node* fx = root.get("fx")) read_fx(*fx, result.fx, problems, unknown);
  result.error = problems.text();
  return result;
}

std::string serialize_preset(const FxSettings& fx, std::string_view name) {
  FxSettings copy = fx;
  copy.preset.clear();  // the file name is the preset's name
  if (!copy.chain) copy.chain.emplace();
  return std::format(
      "# PupShade preset \"{}\"\n"
      "# Load it from the menu's Presets tab. Shader files are named relative to a\n"
      "# shader folder, so the preset works on any PC that has the same shaders.\n\n{}",
      name, write_fx(copy));
}

std::optional<std::filesystem::path> preset_path(std::string_view name) {
  const std::filesystem::path dir = config_dir();
  if (dir.empty()) return std::nullopt;
  // Letters, digits, space, - and _ only: no separators, no hidden files.
  std::string clean;
  for (const char c : name.substr(0, 64)) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_') clean += c;
  }
  while (!clean.empty() && clean.back() == ' ') clean.pop_back();
  while (!clean.empty() && clean.front() == ' ') clean.erase(0, 1);
  if (clean.empty()) return std::nullopt;
  return dir / "presets" / (clean + ".toml");
}

std::vector<std::string> list_presets() {
  std::vector<std::string> names;
  const std::filesystem::path dir = config_dir();
  if (dir.empty()) return names;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(dir / "presets", ec), end; !ec && it != end; it.increment(ec)) {
    const std::filesystem::path& p = it->path();
    if (p.extension() == ".toml" && it->is_regular_file(ec)) names.push_back(p.stem().string());
  }
  std::sort(names.begin(), names.end());
  return names;
}

std::string load_preset(std::string_view name, FxSettings& out) {
  const auto path = preset_path(name);
  if (!path) return std::format("'{}' is not a usable preset name", name);
  std::string text;
  bool missing = false;
  if (std::string error = read_small_file(*path, text, missing); !error.empty()) return error;
  if (missing) return std::format("preset '{}' not found", name);
  ParsedPreset parsed = parse_preset(text);
  if (!parsed.error.empty()) return std::format("preset '{}': {}", name, parsed.error);
  out = std::move(parsed.fx);
  if (!out.chain) out.chain.emplace();
  out.preset = path->stem().string();
  return {};
}

std::string save_preset(std::string_view name, const FxSettings& fx) {
  const auto path = preset_path(name);
  if (!path) return std::format("'{}' is not a usable preset name", name);
  return write_atomic(*path, serialize_preset(fx, path->stem().string()));
}

}  // namespace pupshade::settings
