#include "runtime.hpp"

#include "helper_channel.hpp"
#include "input_filter.hpp"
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
  sharpen = config_.sharpen;
  vibrance = config_.vibrance;
  effects_enabled = config_.start_enabled;
  input_ = X11Input::open(config_.menu_key, config_.toggle_key);
  if (active_) helper_channel::open(process::label(identity_));
  menu_open = config_.start_menu_open;
}

void Runtime::set_window(unsigned long window) {
  std::lock_guard lock(mutex_);
  if (input_ != nullptr) input_->set_window(window);
}

FrameState Runtime::begin_frame() {
  std::lock_guard lock(mutex_);
  FrameState frame;

  const auto now = std::chrono::steady_clock::now();
  if (last_frame_.time_since_epoch().count() != 0) {
    const float dt = std::chrono::duration<float>(now - last_frame_).count();
    if (dt > 0.0f && dt < 1.0f) {
      frame.delta_seconds = dt;
      const float previous = fps_.load();
      const float instant = 1.0f / dt;
      fps_ = previous == 0.0f ? instant : previous + (instant - previous) * 0.05f;
    }
  }
  last_frame_ = now;

  if (input_ != nullptr) {
    frame.input = input_->poll(menu_open.load());
    if (menu_press_.update(frame.input.down(Key::Menu))) {
      menu_open = !menu_open.load();
    }
    if (escape_press_.update(frame.input.down(Key::Escape)) && menu_open.load()) {
      menu_open = false;
    }
    if (effects_press_.update(frame.input.down(Key::Effects))) {
      effects_enabled = !effects_enabled.load();
      log::info("effects {}", effects_enabled.load() ? "on" : "off");
    }
    // Keep game input out of the menu while it is open.
    const bool open = menu_open.load();
    // Under Wine the game may already own the X grab; the filter covers that.
    if (open) input_filter::install();
    input_filter::set_blocking(open);
    input_->grab(open);
    // DirectInput and raw input reach Proton games outside X; the Windows-side
    // helper (helper/) hides them.
    helper_channel::set_block_input(open);
  }
  frame.menu_open = menu_open.load();
  frame.effects = effects_enabled.load();
  return frame;
}

std::string Runtime::engine() const {
  std::lock_guard lock(mutex_);
  return engine_;
}

void Runtime::set_engine(std::string engine) {
  std::lock_guard lock(mutex_);
  engine_ = std::move(engine);
}

}  // namespace pupshade
