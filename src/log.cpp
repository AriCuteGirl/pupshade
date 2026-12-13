#include "log.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace pupshade::log {
namespace {

struct Sink {
  Level level = Level::Info;
  std::FILE* out = stderr;
  std::mutex mutex;
};

std::string_view level_name(Level level) {
  switch (level) {
    case Level::Error:
      return "error";
    case Level::Warn:
      return "warn";
    case Level::Info:
      return "info";
    case Level::Debug:
      return "debug";
  }
  return "?";
}

Sink& sink() {
  // Function-local static: initialised on first use, after the loader has
  // mapped us, so no static-init-order surprises inside the game process.
  static Sink* instance = [] {
    auto* s = new Sink();  // Intentionally leaked: logging must outlive other statics at unload.
    std::string_view bad_level;
    if (const char* level = std::getenv("PUPSHADE_LOG")) {
      if (auto parsed = parse_level(level)) {
        s->level = *parsed;
      } else {
        bad_level = level;
      }
    }
    if (const char* path = std::getenv("PUPSHADE_LOG_FILE"); path && *path) {
      if (std::FILE* file = std::fopen(path, "a")) {
        s->out = file;
      } else {
        std::fprintf(stderr, "[pupshade warn] cannot open PUPSHADE_LOG_FILE '%s': %s; logging to stderr\n",
                     path, std::strerror(errno));
      }
    }
    if (!bad_level.empty()) {
      std::fprintf(s->out, "[pupshade warn] unknown PUPSHADE_LOG '%.*s'; use error, warn, info or debug\n",
                   static_cast<int>(bad_level.size()), bad_level.data());
    }
    return s;
  }();
  return *instance;
}

}  // namespace

std::optional<Level> parse_level(std::string_view text) {
  if (text == "error") return Level::Error;
  if (text == "warn") return Level::Warn;
  if (text == "info") return Level::Info;
  if (text == "debug") return Level::Debug;
  return std::nullopt;
}

bool enabled(Level level) { return level <= sink().level; }

void write(Level level, std::string_view message) {
  Sink& s = sink();
  const std::string_view name = level_name(level);
  std::lock_guard lock(s.mutex);
  std::fprintf(s.out, "[pupshade %.*s] %.*s\n", static_cast<int>(name.size()), name.data(),
               static_cast<int>(message.size()), message.data());
  std::fflush(s.out);
}

}  // namespace pupshade::log
