#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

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

  bool down(Key key) const { return keys[static_cast<size_t>(key)]; }
};

/// Reads keyboard and pointer state from the game's X server (XWayland or
/// gamescope's) over our own connection, by polling, the way vkBasalt does.
/// libX11 is loaded at runtime, so the layer still loads without it.
class X11Input {
 public:
  /// Returns null (after logging why) when there is no X display or the hotkey
  /// names are unknown.
  static std::unique_ptr<X11Input> open(std::string_view menu_key, std::string_view effects_key);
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

 private:
  struct X11;
  /// An invisible cursor, created on first use; 0 if that failed.
  unsigned long blank_cursor();
  X11Input(std::unique_ptr<X11> x11, std::array<unsigned char, static_cast<size_t>(Key::Count)> keycodes);

  std::unique_ptr<X11> x11_;
  std::array<unsigned char, static_cast<size_t>(Key::Count)> keycodes_;
  unsigned long window_ = 0;
  bool keyboard_grabbed_ = false;
  bool pointer_grabbed_ = false;
  bool grab_warned_ = false;  // one warning per menu opening
  std::chrono::steady_clock::time_point next_grab_try_{};
};

}  // namespace pupshade
