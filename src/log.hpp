#pragma once

#include <format>
#include <optional>
#include <string_view>
#include <utility>

/// Logging for the layer. Configured once from the environment:
///   PUPSHADE_LOG       error | warn | info | debug   (default: info)
///   PUPSHADE_LOG_FILE  path to append to             (default: stderr)
namespace pupshade::log {

enum class Level { Error = 0, Warn, Info, Debug };

/// Parses a PUPSHADE_LOG value; nullopt for anything unknown.
std::optional<Level> parse_level(std::string_view text);

bool enabled(Level level);
void write(Level level, std::string_view message);

template <typename... Args>
void print(Level level, std::format_string<Args...> fmt, Args&&... args) {
  if (enabled(level)) {
    write(level, std::format(fmt, std::forward<Args>(args)...));
  }
}

template <typename... Args>
void error(std::format_string<Args...> fmt, Args&&... args) {
  print(Level::Error, fmt, std::forward<Args>(args)...);
}
template <typename... Args>
void warn(std::format_string<Args...> fmt, Args&&... args) {
  print(Level::Warn, fmt, std::forward<Args>(args)...);
}
template <typename... Args>
void info(std::format_string<Args...> fmt, Args&&... args) {
  print(Level::Info, fmt, std::forward<Args>(args)...);
}
template <typename... Args>
void debug(std::format_string<Args...> fmt, Args&&... args) {
  print(Level::Debug, fmt, std::forward<Args>(args)...);
}

}  // namespace pupshade::log
