#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "keybind.hpp"

namespace pupshade {

/// Turns a sampled key state into one event per press (rising edge).
class PressDetector {
 public:
  /// Returns true exactly once for each press, however long the key is held.
  bool update(bool down) {
    const bool pressed = down && !was_down_;
    was_down_ = down;
    return pressed;
  }

 private:
  bool was_down_ = false;
};

/// Keys the layer reads. Hotkeys first, then menu navigation.
enum class Key : uint8_t {
  Menu,
  Effects,
  Up,
  Down,
  Left,
  Right,
  Enter,
  Space,
  Escape,
  Tab,
  Shift,
  Backspace,
  Count,
};

/// One sample of the keyboard and pointer.
struct InputState {
  std::array<bool, static_cast<size_t>(Key::Count)> keys{};
  bool has_pointer = false;  // pointer position is known and inside the game window
  float pointer_x = 0.0f;    // window pixels
  float pointer_y = 0.0f;
  float window_width = 0.0f;
  float window_height = 0.0f;
  bool left_button = false;
  bool right_button = false;
  /// Printable ASCII typed since the previous poll, for text fields.
  std::string text;
  /// Wheel notches since the previous poll (from the Windows helper; X polling
  /// cannot see the wheel). Positive scrolls up.
  float wheel = 0.0f;

  bool down(Key key) const { return keys[static_cast<size_t>(key)]; }
};

/// Reads keyboard and pointer state from the game's X server (XWayland or
/// gamescope's) over our own connection, by polling, the way vkBasalt does.
/// libX11 is loaded at runtime, so the layer still loads without it.
class X11Input {
 public:
  /// Returns null (after logging why) when there is no X display. A hotkey whose
  /// name X does not know falls back to its default (Home, Delete).
  static std::unique_ptr<X11Input> open(const keybind::Binding& menu_key,
                                        const keybind::Binding& effects_key);
  ~X11Input();

  X11Input(const X11Input&) = delete;
  X11Input& operator=(const X11Input&) = delete;

  /// The X window the game presents to, from its Vulkan surface.
  void set_window(unsigned long window);
  /// Samples all keys; the pointer too when `with_pointer` is set.
  InputState poll(bool with_pointer);
  /// Grabs keyboard and pointer so the game stops seeing input while the menu
  /// is open. Call every frame: a grab the game holds (Wine does while a game
  /// confines the cursor) is retried a few times a second until we get it.
  /// Returns true once both are ours.
  bool grab(bool on);

  /// Rebinds Key::Menu or Key::Effects. Returns false, changing nothing, if X
  /// has no such key on this keyboard.
  bool set_binding(Key key, const keybind::Binding& binding);

  /// Starts listening for a new hotkey: keys already held are ignored.
  void begin_capture();
  /// The first key pressed since begin_capture, with the modifiers held at that
  /// moment; nullopt until then. Modifier keys alone never count.
  std::optional<keybind::Binding> capture();

 private:
  struct X11;
  using Keymap = std::array<char, 32>;
  using Keycodes = std::array<unsigned char, static_cast<size_t>(Key::Count)>;

  static constexpr size_t kModKeys = 8;  // left and right Ctrl, Shift, Alt, Super
  static bool is_down(const Keymap& keymap, unsigned code) {
    return code != 0 && (keymap[code / 8] & (1 << (code % 8))) != 0;
  }
  uint8_t held_mods(const Keymap& keymap) const;
  bool is_mod_key(unsigned code) const;
  /// An invisible cursor, created on first use; 0 if that failed.
  unsigned long blank_cursor();
  X11Input(std::unique_ptr<X11> x11, Keycodes keycodes);

  std::unique_ptr<X11> x11_;
  Keycodes keycodes_;
  std::array<uint8_t, 2> hotkey_mods_{};  // for Key::Menu and Key::Effects
  std::array<unsigned char, kModKeys> mod_keycodes_{};
  Keymap capture_keymap_{};
  Keymap previous_keymap_{};  // for typed text: presses are new bits
  unsigned long window_ = 0;
  bool keyboard_grabbed_ = false;
  bool pointer_grabbed_ = false;
  bool grab_warned_ = false;  // one warning per menu opening
  std::chrono::steady_clock::time_point next_grab_try_{};
};

}  // namespace pupshade
