#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "settings.hpp"

/// Start-up settings: the settings files (settings.hpp), then environment
/// variables on top, so a launch option always wins for that session.
namespace pupshade {

struct Config {
  /// From the files, overridden by:
  ///   PUPSHADE_SHARPEN (0..1), PUPSHADE_VIBRANCE (-1..1),
  ///   PUPSHADE_MENU_KEY and PUPSHADE_TOGGLE_KEY (key names such as Home or Ctrl+F10),
  ///   PUPSHADE_START_OFF=1 (effects start off),
  ///   PUPSHADE_DEPTH=1 (track the game's depth, as [depth] enabled = true),
  ///   PUPSHADE_FX=/path/a.fx:/path/b.fx (this effect chain, every technique on).
  settings::Settings settings;
  /// PUPSHADE_MENU_OPEN=1 starts with the menu open (handy for screenshots and tests).
  bool start_menu_open = false;

  /// Applies the environment on top of `base`, logging a warning for each invalid value.
  static Config from_environment(const settings::Settings& base);
};

/// Parses a float and clamps it to [min, max]; nullopt if it is not a number.
std::optional<float> parse_clamped(std::string_view text, float min, float max);

}  // namespace pupshade
