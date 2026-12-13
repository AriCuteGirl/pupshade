#include "runtime.hpp"

#include <algorithm>
#include <format>
#include <tuple>

#include "anticheat.hpp"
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
  // Under Proton the working folder is the game's .exe folder.
  std::error_code cwd_error;
  const std::filesystem::path game_dir = std::filesystem::current_path(cwd_error);
  if (const auto found = cwd_error ? std::nullopt : anticheat::detect(game_dir)) {
    if (!anticheat::allowed_by_user()) {
      active_ = false;
      log::warn(
          "{} found in {}: PupShade stays off in this game. Anti-cheat may treat a graphics layer as "
          "cheating. PUPSHADE_ALLOW_ANTICHEAT=1 overrides this, at your own risk.",
          found->name, found->where.string());
      return;
    }
    log::warn(
        "{} found in {}, running anyway because PUPSHADE_ALLOW_ANTICHEAT=1. Don't use the input "
        "helper here.",
        found->name, found->where.string());
  }

  settings::Settings from_files;
  if (const std::filesystem::path dir = settings::config_dir(); !dir.empty()) {
    global_file_.emplace(dir / "pupshade.toml");
    game_file_.emplace(dir / "games" / settings::game_file_name(process::label(identity_)));
    for (settings::File* file : {&*global_file_, &*game_file_}) {
      std::vector<std::string> unknown;
      std::string error = file->load(from_files, &unknown);
      for (const std::string& key : unknown)
        log::warn("{}: unknown setting '{}' ignored", file->path().string(), key);
      if (!error.empty()) report_settings_error(*file, error + ". Fix the file and it reloads by itself.");
    }
    log::info("settings: {}", game_file_->path().string());
  } else {
    log::warn("neither XDG_CONFIG_HOME nor HOME is set: settings will not be saved");
  }

  config_ = Config::from_environment(from_files);
  const settings::Settings& start = config_.settings;
  clarity = start.clarity;
  sharpen = start.sharpen;
  vibrance = start.vibrance;
  effects_enabled = start.effects;
  menu_binding_ = start.menu_key;
  effects_binding_ = start.effects_key;
  fx_ = start.fx;
  depth_ = start.depth;
  hud_ = start.hud;
  const settings::MenuPrefs prefs = settings::load_menu_prefs();
  status_show = prefs.status;
  status_place = prefs.status_place;
  show_fps = prefs.show_fps;
  rescan_shaders();
  input_ = X11Input::open(menu_binding_, effects_binding_);
  if (input_ != nullptr) {
    log::info("press {} for the menu, {} to toggle effects", keybind::to_string(menu_binding_),
              keybind::to_string(effects_binding_));
  }
  // Launch-option overrides are not written back until something changes.
  saved_ = pending_ = current_settings();
  helper_channel::open(process::label(identity_));
  menu_open = config_.start_menu_open;
}

settings::Settings Runtime::current_settings() const {
  return {effects_enabled.load(),
          clarity.load(),
          sharpen.load(),
          vibrance.load(),
          menu_binding_,
          effects_binding_,
          fx_,
          depth_,
          hud_};
}

void Runtime::report_settings_error(const settings::File& file, std::string error) {
  log::error("{}: {}", file.path().string(), error);
  settings_error_ = std::format("{}: {}", file.path().filename().string(), error);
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
    frame.input.wheel = helper_channel::take_wheel();
    // Detectors always see the keys, so a key used while rebinding never fires later.
    const bool menu_pressed = menu_press_.update(frame.input.down(Key::Menu));
    const bool escape_pressed = escape_press_.update(frame.input.down(Key::Escape));
    const bool effects_pressed = effects_press_.update(frame.input.down(Key::Effects));
    if (rebinding_) {
      frame.capturing = true;
      handle_capture();
    } else if (typing.load() && menu_open.load()) {
      // A text field has the keyboard: letters are text, not hotkeys. Esc still closes.
      if (escape_pressed) menu_open = false;
    } else {
      if (menu_pressed) menu_open = !menu_open.load();
      if (escape_pressed && menu_open.load()) menu_open = false;
      if (effects_pressed) {
        effects_enabled = !effects_enabled.load();
        log::info("effects {}", effects_enabled.load() ? "on" : "off");
        // The menu shows the state itself; in game, a short note says what the key did.
        if (!menu_open.load() && status_show.load() != settings::StatusShow::Never) {
          toast_ = effects_enabled.load() ? "Effects on" : "Effects off";
          toast_since_ = now;
        }
      }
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
  sync_settings(now);
  frame.menu_open = menu_open.load();
  frame.effects = effects_enabled.load();
  const settings::StatusShow show = status_show.load();
  frame.toast_place = status_place.load();
  if (!toast_.empty() && !frame.menu_open) {
    // Quick fade in, hold, slow fade out. With "always" the pill stays; the key hint fades.
    constexpr float kIn = 0.12f, kHold = 1.2f, kOut = 0.4f;
    const float t = std::chrono::duration<float>(now - toast_since_).count();
    if (t >= kIn + kHold + kOut) {
      toast_.clear();
    } else {
      frame.toast = toast_;
      frame.toast_hint = keybind::label(effects_binding_);
      frame.toast_alpha = t < kIn ? t / kIn : t < kIn + kHold ? 1.0f : 1.0f - (t - kIn - kHold) / kOut;
      if (show == settings::StatusShow::Always) frame.toast_alpha = 1.0f;
    }
  } else if (frame.menu_open) {
    toast_.clear();
  }
  if (show == settings::StatusShow::Always && !frame.menu_open && frame.toast.empty()) {
    frame.toast = frame.effects ? "Effects on" : "Effects off";
    frame.toast_alpha = 1.0f;
  }
  if (show_fps.load() && !frame.menu_open) {
    if (now - fps_shown_at_ >= std::chrono::milliseconds(250)) {
      fps_shown_at_ = now;
      fps_shown_ = static_cast<int>(std::lround(fps_.load()));
    }
    frame.fps = std::max(fps_shown_, 1);
    frame.toast_alpha = 1.0f;  // the pill stays; only the effects note comes and goes
  }
  return frame;
}

void Runtime::handle_capture() {
  if (!menu_open.load()) {
    rebinding_.reset();
    return;
  }
  const std::optional<keybind::Binding> pressed = input_->capture();
  if (!pressed) return;
  const Key target = *rebinding_;
  rebinding_.reset();
  if (keybind::is_reserved(*pressed)) return;  // Esc cancels

  keybind::Binding& binding = target == Key::Menu ? menu_binding_ : effects_binding_;
  const keybind::Binding& other = target == Key::Menu ? effects_binding_ : menu_binding_;
  if (*pressed == binding) {
    controls_notice_.clear();
    return;
  }
  if (*pressed == other) {
    controls_notice_ = std::format("{} already {}", keybind::label(*pressed),
                                   target == Key::Menu ? "toggles effects" : "opens the menu");
    return;
  }
  if (!input_->set_binding(target, *pressed)) {
    controls_notice_ = std::format("{} can't be used as a hotkey", keybind::label(*pressed));
    return;
  }
  binding = *pressed;
  controls_notice_.clear();
  // The key is still down: count this press as seen, so a new menu key does not
  // immediately close the menu.
  (target == Key::Menu ? menu_press_ : effects_press_).update(true);
  log::info("{} key is now {}", target == Key::Menu ? "menu" : "effects", keybind::to_string(binding));
}

void Runtime::apply(const settings::Settings& s) {
  if (s.fx != fx_) {
    fx_ = s.fx;
    ++fx_version_;
  }
  hud_ = s.hud;
  if (s.depth != depth_) {
    depth_ = s.depth;
    ++fx_version_;
  }
  effects_enabled = s.effects;
  clarity = s.clarity;
  sharpen = s.sharpen;
  vibrance = s.vibrance;
  for (const auto& [key, wanted, live] : {std::tuple{Key::Menu, &s.menu_key, &menu_binding_},
                                          std::tuple{Key::Effects, &s.effects_key, &effects_binding_}}) {
    if (input_ == nullptr || input_->set_binding(key, *wanted)) {
      *live = *wanted;
    } else {
      report_settings_error(*game_file_, std::format("unknown key '{}'; keeping {}",
                                                     keybind::to_string(*wanted), keybind::to_string(*live)));
    }
  }
}

void Runtime::sync_settings(Clock::time_point now) {
  if (!game_file_) return;
  using namespace std::chrono_literals;

  if (now >= next_disk_check_) {
    next_disk_check_ = now + 1s;
    const bool global_changed = global_file_->changed_on_disk();
    if (global_changed || game_file_->changed_on_disk()) {
      // Layered over the live values, so a broken file changes nothing.
      settings::Settings loaded = current_settings();
      settings_error_.clear();
      for (settings::File* file : {&*global_file_, &*game_file_}) {
        if (file == &*global_file_ && !global_changed) continue;
        std::vector<std::string> unknown;
        std::string error = file->load(loaded, &unknown);
        for (const std::string& key : unknown) {
          log::warn("{}: unknown setting '{}' ignored", file->path().string(), key);
        }
        if (!error.empty()) report_settings_error(*file, error + ". Fix the file and it reloads by itself.");
      }
      apply(loaded);
      saved_ = pending_ = current_settings();
      log::info("settings reloaded from disk");
      return;
    }
  }

  const settings::Settings live = current_settings();
  if (live != pending_) {
    pending_ = live;
    changed_at_ = now;
  }
  if (pending_ != saved_ && now - changed_at_ >= 1s) {
    if (std::string error = game_file_->save(pending_, process::label(identity_)); !error.empty()) {
      report_settings_error(*game_file_, error + ". Changes stay until the game closes.");
      save_failed_ = true;
    } else {
      if (save_failed_) settings_error_.clear();
      save_failed_ = false;
      log::debug("settings saved");
    }
    // Do not retry a failing save every frame; the next change tries again.
    saved_ = pending_;
  }
}

keybind::Binding Runtime::binding(Key key) const {
  std::lock_guard lock(mutex_);
  return key == Key::Menu ? menu_binding_ : effects_binding_;
}

void Runtime::request_rebind(std::optional<Key> key) {
  std::lock_guard lock(mutex_);
  if (key && *key != Key::Menu && *key != Key::Effects) return;
  rebinding_ = key;
  controls_notice_.clear();
  if (key && input_ != nullptr) input_->begin_capture();
}

std::optional<Key> Runtime::rebinding() const {
  std::lock_guard lock(mutex_);
  return rebinding_;
}

std::string Runtime::controls_notice() const {
  std::lock_guard lock(mutex_);
  return controls_notice_;
}

std::string Runtime::settings_error() const {
  std::lock_guard lock(mutex_);
  return settings_error_;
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

namespace pupshade {

settings::FxSettings Runtime::fx_settings() const {
  std::lock_guard lock(mutex_);
  return fx_;
}

void Runtime::set_fx_settings(settings::FxSettings fx) {
  std::lock_guard lock(mutex_);
  if (fx == fx_) return;
  fx_ = std::move(fx);
  ++fx_version_;  // sync_settings sees the change and autosaves it
}

settings::DepthSettings Runtime::depth_settings() const {
  std::lock_guard lock(mutex_);
  return depth_;
}

void Runtime::set_depth_settings(const settings::DepthSettings& depth) {
  std::lock_guard lock(mutex_);
  if (depth == depth_) return;
  depth_ = depth;
  ++fx_version_;  // reloads the effects with the new macros; autosaved like FX changes
}

settings::HudSettings Runtime::hud_settings() const {
  std::lock_guard lock(mutex_);
  return hud_;
}

void Runtime::set_hud_settings(settings::HudSettings hud) {
  std::lock_guard lock(mutex_);
  hud_ = std::move(hud);  // sync_settings sees the change and autosaves it
}

GpuTimings Runtime::timings() const {
  std::lock_guard lock(mutex_);
  return timings_;
}

void Runtime::publish_timings(GpuTimings timings) {
  std::lock_guard lock(mutex_);
  timings_ = std::move(timings);
}

void Runtime::request_fx_reload(std::string file) {
  std::lock_guard lock(mutex_);
  if (std::find(fx_reloads_.begin(), fx_reloads_.end(), file) == fx_reloads_.end()) {
    fx_reloads_.push_back(std::move(file));
  }
  ++fx_version_;  // wakes the present thread's sync
}

std::vector<std::string> Runtime::take_fx_reloads() {
  std::lock_guard lock(mutex_);
  return std::exchange(fx_reloads_, {});
}

std::shared_ptr<const fx::Catalog> Runtime::fx_catalog() const {
  std::lock_guard lock(mutex_);
  return catalog_;
}

void Runtime::rescan_shaders() {
  std::error_code ec;
  // Steam starts games in their install folder, where reshade-shaders lives.
  const std::filesystem::path game_dir = std::filesystem::current_path(ec);
  auto catalog = std::make_shared<const fx::Catalog>(
      fx::scan(fx::default_roots(ec ? std::filesystem::path() : game_dir)));
  log::info("fx: {} shader files found", catalog->files.size());
  std::lock_guard lock(mutex_);
  catalog_ = std::move(catalog);
  ++fx_version_;  // names may resolve differently now
}

std::shared_ptr<const fx::Status> Runtime::fx_status() const {
  std::lock_guard lock(mutex_);
  return fx_status_;
}

void Runtime::publish_fx_status(fx::Status status) {
  std::lock_guard lock(mutex_);
  status.generation = ++fx_status_generation_;
  fx_status_ = std::make_shared<const fx::Status>(std::move(status));
}

}  // namespace pupshade
