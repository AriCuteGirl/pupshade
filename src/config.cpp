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

void read_string(const char* name, std::string& value) {
  if (const char* text = std::getenv(name); text != nullptr && *text != '\0') {
    value = text;
  }
}

bool flag_set(const char* name) {
  const char* text = std::getenv(name);
  return text != nullptr && std::string_view(text) == "1";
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
  read_string("PUPSHADE_MENU_KEY", config.menu_key);
  read_string("PUPSHADE_TOGGLE_KEY", config.toggle_key);
  config.start_enabled = !flag_set("PUPSHADE_START_OFF");
  config.start_menu_open = flag_set("PUPSHADE_MENU_OPEN");
  return config;
}

}  // namespace pupshade
