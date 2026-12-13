#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>

#include "config.hpp"
#include "input.hpp"
#include "process.hpp"

namespace pupshade {

/// What one present should do, decided once per frame.
struct FrameState {
  bool effects = false;
  bool menu_open = false;
  InputState input;
  float delta_seconds = 1.0f / 60.0f;
};

/// Process-wide state, created on the first vkCreateInstance.
class Runtime {
 public:
  /// Returns the runtime, creating it on first use.
  static Runtime& get();

  /// False in helper processes (gamescope, Wine helpers): there every hook
  /// passes straight through.
  bool active() const { return active_; }
  const Config& config() const { return config_; }
  const process::Identity& identity() const { return identity_; }

  /// Polls input, applies the hotkeys and measures frame time. Call once per present.
  FrameState begin_frame();
  /// Tells input which X window the game presents to.
  void set_window(unsigned long window);
  /// Whether the menu can be opened at all (an X display is available).
  bool has_input() const { return input_ != nullptr; }

  /// Live settings, written by the menu and read when recording a frame.
  std::atomic<float> sharpen{0.0f};
  std::atomic<float> vibrance{0.0f};
  std::atomic<bool> effects_enabled{true};
  std::atomic<bool> menu_open{false};

  /// Smoothed frames per second over recent presents.
  float fps() const { return fps_.load(); }
  /// Rendering engine the game reported (DXVK, vkd3d, ...), for the menu.
  std::string engine() const;
  void set_engine(std::string engine);

 private:
  Runtime();

  process::Identity identity_;
  bool active_ = true;
  Config config_;

  mutable std::mutex mutex_;  // guards input_, detectors, timing and engine_
  std::unique_ptr<X11Input> input_;
  PressDetector menu_press_;
  PressDetector effects_press_;
  PressDetector escape_press_;
  bool grabbed_ = false;
  std::chrono::steady_clock::time_point last_frame_{};
  std::atomic<float> fps_{0.0f};
  std::string engine_;
};

}  // namespace pupshade
