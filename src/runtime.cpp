#include "runtime.hpp"

#include "log.hpp"

namespace pupshade {

Runtime& Runtime::get() {
  // Leaked on purpose, like the registries: must outlive static destructors.
  static auto* runtime = new Runtime();
  return *runtime;
}

Runtime::Runtime() : identity_(process::current()) {
  if (process::is_helper(identity_)) {
    active_ = false;
    log::debug("'{}' is a helper process; passing through", process::label(identity_));
    return;
  }
  config_ = Config::from_environment();
  effects_enabled_ = config_.start_enabled;
  hotkey_ = Hotkey::open(config_.toggle_key);
}

bool Runtime::effects_enabled() {
  if (hotkey_ != nullptr && hotkey_->poll_pressed()) {
    const bool now_on = !effects_enabled_.load();
    effects_enabled_ = now_on;
    log::info("effects {}", now_on ? "on" : "off");
  }
  return effects_enabled_;
}

}  // namespace pupshade
