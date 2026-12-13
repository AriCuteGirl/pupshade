#include "config.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>

#include "log.hpp"

namespace pupshade {
namespace {

void read_float(const char* name, float min, float max, float& value) {
  const char* text = std::getenv(name);
  if (text == nullptr || *text == '\0') {
    return;
  }
  if (auto parsed = parse_clamped(text, min, max)) {
    value = *parsed;
  } else {
    log::warn("{}='{}' is not a number; using {}", name, text, value);
  }
}

}  // namespace

std::optional<float> parse_clamped(std::string_view text, float min, float max) {
  float value = 0.0f;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size() || !std::isfinite(value)) {
    return std::nullopt;
  }
  return std::clamp(value, min, max);
}

Config Config::from_environment() {
  Config config;
  read_float("PUPSHADE_SHARPEN", 0.0f, 1.0f, config.sharpen);
  read_float("PUPSHADE_VIBRANCE", -1.0f, 1.0f, config.vibrance);
  if (const char* key = std::getenv("PUPSHADE_TOGGLE_KEY"); key != nullptr && *key != '\0') {
    config.toggle_key = key;
  }
  if (const char* off = std::getenv("PUPSHADE_START_OFF"); off != nullptr && std::string_view(off) == "1") {
    config.start_enabled = false;
  }
  return config;
}

}  // namespace pupshade
