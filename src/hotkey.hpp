#pragma once

#include <chrono>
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

/// Polls one key on the game's X server (XWayland or gamescope's), the way
/// vkBasalt does. libX11 is loaded at runtime, so the layer still loads on a
/// system or container without it; the hotkey is then simply unavailable.
class Hotkey {
 public:
  /// Returns null (after logging why) when there is no X display or the key
  /// name is unknown.
  static std::unique_ptr<Hotkey> open(std::string_view key_name);
  ~Hotkey();

  Hotkey(const Hotkey&) = delete;
  Hotkey& operator=(const Hotkey&) = delete;

  /// True once per key press. Polls the X server at most every few ms; safe to
  /// call from any thread on every present.
  bool poll_pressed();

 private:
  struct X11;
  Hotkey(std::unique_ptr<X11> x11, unsigned char keycode);

  std::unique_ptr<X11> x11_;
  unsigned char keycode_;
  std::mutex mutex_;
  PressDetector detector_;
  std::chrono::steady_clock::time_point next_poll_{};
};

}  // namespace pupshade
