#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "config.hpp"
#include "fx_catalog.hpp"
#include "gpu_timer.hpp"
#include "input.hpp"
#include "process.hpp"

namespace pupshade {

/// What one present should do, decided once per frame.
struct FrameState {
  bool effects = false;
  bool menu_open = false;
  InputState input;
  float delta_seconds = 1.0f / 60.0f;
  /// A new hotkey is being captured: keys belong to that, not to menu navigation.
  bool capturing = false;
  /// A short on-screen note while the menu is closed ("Effects off"), empty if none.
  std::string toast;
  std::string toast_hint;  // muted text after it, like the key that undoes it
  float toast_alpha = 0.0f;
  settings::StatusPlace toast_place = settings::StatusPlace::TopCenter;
  int fps = 0;  // shown in the same pill while the menu is closed; 0: hidden

  /// Whether the in-game status pill draws this frame.
  bool status_visible() const { return !menu_open && (!toast.empty() || fps > 0); }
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

  /// The current hotkey for Key::Menu or Key::Effects.
  keybind::Binding binding(Key key) const;
  /// Starts listening for a new key for `key` (Menu or Effects); nullopt stops.
  void request_rebind(std::optional<Key> key);
  /// Which hotkey is listening for a new key, if any.
  std::optional<Key> rebinding() const;
  /// Why the last rebind was refused (key already used...), or empty.
  std::string controls_notice() const;
  /// A problem with the settings files (bad value, cannot save), or empty.
  std::string settings_error() const;

  /// Live settings, written by the menu and read when recording a frame.
  std::atomic<bool> clarity{false};
  /// Split-screen compare while the menu is open; not saved.
  std::atomic<bool> compare{false};
  std::atomic<float> compare_split{0.5f};
  /// The on-screen status pill (menu.toml, shared by every game).
  std::atomic<settings::StatusShow> status_show{settings::StatusShow::OnToggle};
  std::atomic<settings::StatusPlace> status_place{settings::StatusPlace::TopCenter};
  std::atomic<bool> show_fps{false};
  std::atomic<float> sharpen{0.0f};
  std::atomic<float> vibrance{0.0f};
  std::atomic<bool> effects_enabled{true};
  std::atomic<bool> menu_open{false};
  /// A menu text field is focused (set by the menu each frame).
  std::atomic<bool> typing{false};

  /// ReShade FX settings (chain order, values) the menu edits. The version
  /// changes with every change, so frames copy them only when needed.
  settings::FxSettings fx_settings() const;
  uint64_t fx_settings_version() const { return fx_version_.load(); }
  void set_fx_settings(settings::FxSettings fx);
  /// How the game stores depth; changing it recompiles depth shaders (same version as FX).
  settings::DepthSettings depth_settings() const;
  void set_depth_settings(const settings::DepthSettings& depth);
  /// Screen boxes effects leave alone (the game's HUD).
  settings::HudSettings hud_settings() const;
  void set_hud_settings(settings::HudSettings hud);
  /// The shader files found at start (or the last rescan).
  std::shared_ptr<const fx::Catalog> fx_catalog() const;
  void rescan_shaders();
  /// Recompiles `file` (a catalog name) if it is loaded: its contents changed on disk.
  void request_fx_reload(std::string file);
  /// The files asked for since the last call.
  std::vector<std::string> take_fx_reloads();
  /// Loaded effects as the present thread last published them, for the menu.
  std::shared_ptr<const fx::Status> fx_status() const;
  void publish_fx_status(fx::Status status);
  /// GPU cost of the effects, published by the present thread a few times a second.
  GpuTimings timings() const;
  void publish_timings(GpuTimings timings);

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

  using Clock = std::chrono::steady_clock;

  /// Live values as one Settings, for saving.
  settings::Settings current_settings() const;
  /// Applies settings read from disk to the live values and hotkeys.
  void apply(const settings::Settings& s);
  /// Turns presses into a new binding while rebinding_ is set.
  void handle_capture();
  /// Saves a second after the last change; reloads files edited outside the game.
  void sync_settings(Clock::time_point now);
  /// Records a settings problem for the menu and the log.
  void report_settings_error(const settings::File& file, std::string error);

  mutable std::mutex mutex_;  // guards everything below
  std::unique_ptr<X11Input> input_;
  keybind::Binding menu_binding_;
  keybind::Binding effects_binding_;
  std::optional<Key> rebinding_;
  std::string controls_notice_;

  std::optional<settings::File> global_file_;  // read only
  std::optional<settings::File> game_file_;    // read and saved
  settings::Settings saved_;                   // what the game file holds (or would, unchanged)
  settings::Settings pending_;                 // the newest live values seen
  Clock::time_point changed_at_{};
  Clock::time_point next_disk_check_{};
  std::string settings_error_;
  bool save_failed_ = false;  // settings_error_ is about saving

  PressDetector menu_press_;
  PressDetector effects_press_;
  PressDetector escape_press_;
  std::chrono::steady_clock::time_point last_frame_{};
  std::string toast_;
  int fps_shown_ = 0;  // the FPS in the pill, refreshed a few times a second so it is readable
  std::chrono::steady_clock::time_point fps_shown_at_{};
  std::chrono::steady_clock::time_point toast_since_{};
  std::atomic<float> fps_{0.0f};
  std::string engine_;
  settings::FxSettings fx_;
  settings::DepthSettings depth_;  // under mutex_, like fx_
  settings::HudSettings hud_;      // under mutex_
  std::atomic<uint64_t> fx_version_{1};
  std::vector<std::string> fx_reloads_;  // under mutex_
  std::shared_ptr<const fx::Catalog> catalog_;
  std::shared_ptr<const fx::Status> fx_status_;
  GpuTimings timings_;  // under mutex_
  uint64_t fx_status_generation_ = 0;
};

}  // namespace pupshade
