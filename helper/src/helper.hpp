// PupShade input helper: the Windows-side half of the in-game menu.
//
// Proton games read the mouse and keyboard through DirectInput, raw input and
// window messages, which Wine feeds from outside the game's X connection. The
// Linux layer cannot see those, so this small DLL, loaded into the game as
// dinput8.dll, hides them from the game while the PupShade menu is open.
#pragma once

#include <windows.h>

#include <cstdint>

namespace pupshade::helper {

/// True while the Linux layer says the menu is open. Cheap: one load from a
/// shared page once it is mapped; until then it retries the mapping about
/// once a second.
bool input_blocked();

/// Where a hidden wheel turn was seen.
enum class WheelSource { Message = 1, RawInput = 2, DirectInput = 3 };

/// Hands a wheel turn the game did not get to the menu (120 = one notch away
/// from the user). Call only for input that was hidden because the menu is open.
void add_wheel(WheelSource source, int delta);

/// Appends a line to PUPSHADE_LOG_FILE (if set), prefixed like the layer's log.
void log_line(const char* level, const char* format, ...);

/// The system dinput8.dll this proxy forwards to; null if it failed to load.
HMODULE real_dinput8();

/// Hooks: patched once at startup and again whenever input becomes blocked,
/// to catch modules the game loaded later.
void install_import_hooks();
/// Wraps a DirectInput object returned by the real DirectInput8Create.
void hook_direct_input(void* direct_input);

}  // namespace pupshade::helper
