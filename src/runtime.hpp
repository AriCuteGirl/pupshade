#pragma once

#include <atomic>
#include <memory>
#include <string>

#include "config.hpp"
#include "hotkey.hpp"
#include "process.hpp"

namespace pupshade {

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

  /// Whether effects are currently on. Checks the toggle key first.
  bool effects_enabled();

 private:
  Runtime();

  process::Identity identity_;
  bool active_ = true;
  Config config_;
  std::unique_ptr<Hotkey> hotkey_;
  std::atomic<bool> effects_enabled_{true};
};

}  // namespace pupshade
