#pragma once

#include <cstdint>
#include <string_view>

namespace pupshade {

/// Layout of the page shared with the Windows-side input helper
/// (helper/, loaded into Proton games as dinput8.dll). Both sides map the same
/// file, $XDG_RUNTIME_DIR/pupshade-<exe>.state, so they see one copy. It is keyed
/// by the game's .exe name because under Wine the helper cannot learn its own
/// Linux pid: /proc/self opened from Windows code resolves to wineserver.
/// Keep this header self-contained: it is compiled by both GCC for Linux and
/// MinGW for Windows.
struct HelperState {
  static constexpr uint32_t kMagic = 0x53505550;  // "PUPS"
  static constexpr uint32_t kVersion = 1;

  uint32_t magic;
  uint32_t version;
  /// Nonzero while the menu is open: the helper hides input from the game.
  volatile uint32_t block_input;
  /// Running total of mouse wheel movement the helper hid from the game, in
  /// Windows units (120 per notch). Only the helper writes it; it wraps.
  /// Was a reserved zero before, so an older helper simply never scrolls.
  volatile int32_t wheel;
};

/// Lowercases `name` and replaces anything outside [a-z0-9._-] with '_', so it is
/// safe in a file name. Shared with the helper, which must produce the same key.
inline void sanitize_key(char* name) {
  for (char* c = name; *c != 0; ++c) {
    if (*c >= 'A' && *c <= 'Z') *c = static_cast<char>(*c - 'A' + 'a');
    const bool ok = (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '-';
    if (!ok) *c = '_';
  }
}

namespace helper_channel {

/// Creates the shared file for the game `exe_name` (the .exe's base name). Safe
/// to call repeatedly; only the first call does work. Returns false (after
/// logging) if it is unavailable.
bool open(std::string_view exe_name);

/// Tells the helper to hide (or stop hiding) input from the game.
void set_block_input(bool block);

/// Wheel notches (positive = away from the user) the helper saw since the
/// previous call. 0 when there is no helper.
float take_wheel();

}  // namespace helper_channel
}  // namespace pupshade
