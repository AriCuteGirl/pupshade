#pragma once

#include <cstdint>

namespace pupshade {

/// Layout of the page shared with the Windows-side input helper
/// (helper/, loaded into Proton games as dinput8.dll). Both sides map the same
/// file, $XDG_RUNTIME_DIR/pupshade-<unix pid>.state, so they see one copy.
/// Keep this header free of anything but fixed-size fields: it is compiled by
/// both GCC for Linux and MinGW for Windows.
struct HelperState {
  static constexpr uint32_t kMagic = 0x53505550;  // "PUPS"
  static constexpr uint32_t kVersion = 1;

  uint32_t magic;
  uint32_t version;
  /// Nonzero while the menu is open: the helper hides input from the game.
  volatile uint32_t block_input;
  uint32_t reserved;
};

namespace helper_channel {

/// Creates the shared file for this process. Safe to call repeatedly; only the
/// first call does work. Returns false (after logging) if it is unavailable.
bool open();

/// Tells the helper to hide (or stop hiding) input from the game.
void set_block_input(bool block);

}  // namespace helper_channel
}  // namespace pupshade
