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

void read_binding(const char* name, keybind::Binding& value) {
  const char* text = std::getenv(name);
  if (text == nullptr || *text == '\0') return;
  if (auto binding = keybind::parse(text); binding && !keybind::is_reserved(*binding)) {
    value = *binding;
  } else {
    log::warn("{}='{}' is not a usable key (try Home, F10 or Ctrl+F10); using {}", name, text,
              keybind::to_string(value));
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

Config Config::from_environment(const settings::Settings& base) {
  Config config;
  settings::Settings& s = config.settings;
  s = base;
  read_float("PUPSHADE_SHARPEN", 0.0f, 1.0f, s.sharpen);
  read_float("PUPSHADE_VIBRANCE", -1.0f, 1.0f, s.vibrance);
  // Asking for Clarity values means wanting Clarity.
  if (std::getenv("PUPSHADE_SHARPEN") != nullptr || std::getenv("PUPSHADE_VIBRANCE") != nullptr)
    s.clarity = true;
  read_binding("PUPSHADE_MENU_KEY", s.menu_key);
  read_binding("PUPSHADE_TOGGLE_KEY", s.effects_key);
  if (s.menu_key == s.effects_key) {
    log::warn("menu and effects keys are both {}; using {} and {}", keybind::to_string(s.menu_key),
              keybind::to_string(base.menu_key), keybind::to_string(base.effects_key));
    s.menu_key = base.menu_key;
    s.effects_key = base.effects_key;
  }
  if (flag_set("PUPSHADE_START_OFF")) s.effects = false;
  if (flag_set("PUPSHADE_DEPTH")) s.depth.enabled = true;
  config.start_menu_open = flag_set("PUPSHADE_MENU_OPEN");
  if (const char* fx = std::getenv("PUPSHADE_FX"); fx != nullptr) {
    const std::string_view list(fx);
    std::vector<settings::FxEntry> chain;
    size_t start = 0;
    while (start <= list.size()) {
      const size_t end = std::min(list.find(':', start), list.size());
      if (end > start) chain.push_back({std::string(list.substr(start, end - start)), "", true});
      start = end + 1;
    }
    s.fx.chain = std::move(chain);
    s.fx.preset.clear();
  }
  return config;
}

}  // namespace pupshade
