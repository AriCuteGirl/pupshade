#pragma once

#include <optional>
#include <string>
#include <string_view>

/// Runtime settings. M1 reads them from the environment; M3 moves them to a
/// per-game TOML file with hot reload.
namespace pupshade {

struct Config {
  /// PUPSHADE_SHARPEN, 0..1. Contrast-adaptive sharpening strength.
  float sharpen = 0.6f;
  /// PUPSHADE_VIBRANCE, -1..1. Boosts muted colours more than saturated ones.
  float vibrance = 0.3f;
  /// PUPSHADE_MENU_KEY, an X11 keysym name such as Home, F10 or Scroll_Lock.
  std::string menu_key = "Home";
  /// PUPSHADE_TOGGLE_KEY, the key that turns effects on and off.
  std::string toggle_key = "Delete";
  /// PUPSHADE_MENU_OPEN=1 starts with the menu open (handy for screenshots and tests).
  bool start_menu_open = false;
  /// PUPSHADE_START_OFF=1 starts with effects off until the toggle key is pressed.
  bool start_enabled = true;

  /// Reads the environment, logging a warning for each invalid value.
  static Config from_environment();
};

/// Parses a float and clamps it to [min, max]; nullopt if it is not a number.
std::optional<float> parse_clamped(std::string_view text, float min, float max);

}  // namespace pupshade
