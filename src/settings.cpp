#include "settings.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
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

// Settings files are a few hundred bytes; anything far bigger is not ours.
constexpr off_t kMaxFileSize = 64 * 1024;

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

}  // namespace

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
    if (key != "effects" && key != "clarity" && key != "keys") parsed.unknown.emplace_back(key.str());
  }
  read_table(root, "effects", problems, parsed.unknown, [&](std::string_view key, const toml::node& value) {
    if (key != "enabled") return false;
    read_bool(value, "enabled", s.effects, problems);
    return true;
  });
  read_table(root, "clarity", problems, parsed.unknown, [&](std::string_view key, const toml::node& value) {
    if (key == "sharpen") {
      read_number(value, key, 0.0f, 1.0f, s.sharpen, problems);
    } else if (key == "vibrance") {
      read_number(value, key, -1.0f, 1.0f, s.vibrance, problems);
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
      "sharpen = {:.3f}   # 0 to 1\n"
      "vibrance = {:.3f}  # -1 to 1\n"
      "\n"
      "[keys]\n"
      "menu = \"{}\"\n"
      "effects = \"{}\"\n",
      game, s.effects, s.sharpen, s.vibrance, keybind::to_string(s.menu_key),
      keybind::to_string(s.effects_key));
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
  const int fd = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    if (errno == ENOENT) return {};
    return std::format("cannot open {}: {}", path_.string(), errno_text(errno));
  }
  struct stat info {};
  std::string text;
  std::string error;
  if (::fstat(fd, &info) != 0) {
    error = std::format("cannot read {}: {}", path_.string(), errno_text(errno));
  } else if (!S_ISREG(info.st_mode)) {
    error = std::format("{} is not a regular file", path_.string());
  } else if (info.st_size > kMaxFileSize) {
    error = std::format("{} is too big ({} bytes, limit {})", path_.string(), info.st_size, kMaxFileSize);
  } else {
    text.resize(static_cast<size_t>(info.st_size));
    size_t done = 0;
    while (done < text.size()) {
      const ssize_t n = ::read(fd, text.data() + done, text.size() - done);
      if (n < 0 && errno == EINTR) continue;
      if (n < 0) {
        error = std::format("cannot read {}: {}", path_.string(), errno_text(errno));
        break;
      }
      if (n == 0) break;  // shrank while reading; parse what is there
      done += static_cast<size_t>(n);
    }
    text.resize(done);
  }
  ::close(fd);
  if (!error.empty()) return error;

  Parsed parsed = parse(text, settings);
  if (unknown != nullptr) *unknown = std::move(parsed.unknown);
  settings = parsed.settings;
  return parsed.error;
}

std::string File::save(const Settings& settings, std::string_view game) {
  std::error_code ec;
  // Write through a symlink (dotfile managers) instead of replacing it.
  std::filesystem::path target = path_;
  if (std::filesystem::is_symlink(path_, ec)) {
    target = std::filesystem::weakly_canonical(path_, ec);
    if (ec) return std::format("cannot follow {}: {}", path_.string(), ec.message());
  }
  std::filesystem::create_directories(target.parent_path(), ec);
  if (ec) return std::format("cannot create {}: {}", target.parent_path().string(), ec.message());

  const std::string text = serialize(settings, game);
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
  seen_ = stamp();
  return {};
}

}  // namespace pupshade::settings
