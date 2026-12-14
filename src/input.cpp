#include "input.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstdlib>

#include "log.hpp"
#include "settings.hpp"

namespace pupshade {

// Minimal libX11 surface, declared here so building needs no X11 headers.
struct X11Input::X11 {
  using Display = void;
  using Window = unsigned long;
  using KeySym = unsigned long;

  void* library = nullptr;
  Display* display = nullptr;
  int (*close_display)(Display*) = nullptr;
  int (*query_keymap)(Display*, char[32]) = nullptr;
  int (*query_pointer)(Display*, Window, Window*, Window*, int*, int*, int*, int*, unsigned*) = nullptr;
  int (*get_geometry)(Display*, Window, Window*, int*, int*, unsigned*, unsigned*, unsigned*,
                      unsigned*) = nullptr;
  int (*grab_keyboard)(Display*, Window, int, int, int, unsigned long) = nullptr;
  int (*grab_pointer)(Display*, Window, int, unsigned, int, int, Window, unsigned long,
                      unsigned long) = nullptr;
  int (*ungrab_keyboard)(Display*, unsigned long) = nullptr;
  int (*ungrab_pointer)(Display*, unsigned long) = nullptr;
  int (*flush)(Display*) = nullptr;
  unsigned long (*create_bitmap)(Display*, Window, const char*, unsigned, unsigned) = nullptr;
  unsigned long (*create_pixmap_cursor)(Display*, unsigned long, unsigned long, void*, void*, unsigned,
                                        unsigned) = nullptr;
  int (*free_pixmap)(Display*, unsigned long) = nullptr;
  int (*free_cursor)(Display*, unsigned long) = nullptr;
  KeySym (*to_keysym)(const char*) = nullptr;
  unsigned char (*to_keycode)(Display*, KeySym) = nullptr;
  KeySym (*keycode_to_keysym)(Display*, unsigned char, int, int) = nullptr;
  char* (*keysym_to_string)(KeySym) = nullptr;
  unsigned long blank_cursor = 0;

  /// The keycode for an X key name on this keyboard, or 0.
  unsigned char code_of(const char* name) const {
    const KeySym keysym = to_keysym(name);
    return keysym != 0 ? to_keycode(display, keysym) : 0;
  }

  ~X11() {
    if (display != nullptr && blank_cursor != 0) free_cursor(display, blank_cursor);
    if (display != nullptr) close_display(display);
    if (library != nullptr) dlclose(library);
  }
};

namespace {

template <typename Fn>
bool load_symbol(void* library, const char* name, Fn& out) {
  out = reinterpret_cast<Fn>(dlsym(library, name));
  return out != nullptr;
}

// X protocol constants (X.h).
constexpr int kGrabModeAsync = 1;
constexpr int kGrabSuccess = 0;
constexpr unsigned long kCurrentTime = 0;
constexpr unsigned kButton1Mask = 1u << 8;
constexpr unsigned kButton3Mask = 1u << 10;
constexpr unsigned kPointerEvents = (1u << 2) | (1u << 3) | (1u << 6);  // press, release, motion

}  // namespace

std::unique_ptr<X11Input> X11Input::open(const keybind::Binding& menu_key,
                                         const keybind::Binding& effects_key) {
  const char* display_name = std::getenv("DISPLAY");
  if (display_name == nullptr || *display_name == '\0') {
    log::warn("no X display (DISPLAY unset, pure Wayland?): hotkeys and menu unavailable, effects stay on");
    return nullptr;
  }

  auto x11 = std::make_unique<X11>();
  x11->library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
  if (x11->library == nullptr) {
    log::warn("cannot load libX11 ({}): hotkeys and menu unavailable", dlerror());
    return nullptr;
  }
  X11::Display* (*open_display)(const char*) = nullptr;
  void* lib = x11->library;
  const bool loaded =
      load_symbol(lib, "XOpenDisplay", open_display) && load_symbol(lib, "XStringToKeysym", x11->to_keysym) &&
      load_symbol(lib, "XKeysymToKeycode", x11->to_keycode) &&
      load_symbol(lib, "XkbKeycodeToKeysym", x11->keycode_to_keysym) &&
      load_symbol(lib, "XKeysymToString", x11->keysym_to_string) &&
      load_symbol(lib, "XCloseDisplay", x11->close_display) &&
      load_symbol(lib, "XQueryKeymap", x11->query_keymap) &&
      load_symbol(lib, "XQueryPointer", x11->query_pointer) &&
      load_symbol(lib, "XGetGeometry", x11->get_geometry) &&
      load_symbol(lib, "XGrabKeyboard", x11->grab_keyboard) &&
      load_symbol(lib, "XGrabPointer", x11->grab_pointer) &&
      load_symbol(lib, "XUngrabKeyboard", x11->ungrab_keyboard) &&
      load_symbol(lib, "XUngrabPointer", x11->ungrab_pointer) && load_symbol(lib, "XFlush", x11->flush) &&
      load_symbol(lib, "XCreateBitmapFromData", x11->create_bitmap) &&
      load_symbol(lib, "XCreatePixmapCursor", x11->create_pixmap_cursor) &&
      load_symbol(lib, "XFreePixmap", x11->free_pixmap) && load_symbol(lib, "XFreeCursor", x11->free_cursor);
  if (!loaded) {
    log::warn("libX11 is missing expected functions: hotkeys and menu unavailable");
    return nullptr;
  }

  // Our own connection: we never touch the game's Display, so no locking with it.
  x11->display = open_display(display_name);
  if (x11->display == nullptr) {
    log::warn("cannot open X display '{}': hotkeys and menu unavailable", display_name);
    return nullptr;
  }

  // Navigation keys; the two hotkeys are filled in by set_binding below.
  constexpr const char* kNavigation[] = {"Up",    "Down",   "Left", "Right",   "Return",
                                         "space", "Escape", "Tab",  "Shift_L", "BackSpace"};
  static_assert(std::size(kNavigation) + 2 == static_cast<size_t>(Key::Count));
  Keycodes keycodes{};
  for (size_t i = 0; i < std::size(kNavigation); ++i) keycodes[i + 2] = x11->code_of(kNavigation[i]);

  auto input = std::unique_ptr<X11Input>(new X11Input(std::move(x11), keycodes));
  constexpr const char* kMods[kModKeys] = {"Control_L", "Control_R", "Shift_L", "Shift_R",
                                           "Alt_L",     "Alt_R",     "Super_L", "Super_R"};
  for (size_t i = 0; i < kModKeys; ++i) input->mod_keycodes_[i] = input->x11_->code_of(kMods[i]);

  const settings::Settings defaults;
  const std::pair<Key, const keybind::Binding*> hotkeys[] = {{Key::Menu, &menu_key},
                                                             {Key::Effects, &effects_key}};
  for (const auto& [key, binding] : hotkeys) {
    if (!input->set_binding(key, *binding)) {
      const keybind::Binding& fallback = key == Key::Menu ? defaults.menu_key : defaults.effects_key;
      log::warn("unknown key '{}': use an X11 key name such as Home, F10 or Scroll_Lock; using {}",
                keybind::to_string(*binding), keybind::to_string(fallback));
      input->set_binding(key, fallback);
    }
  }
  return input;
}

X11Input::X11Input(std::unique_ptr<X11> x11, Keycodes keycodes) : x11_(std::move(x11)), keycodes_(keycodes) {}

bool X11Input::set_binding(Key key, const keybind::Binding& binding) {
  const size_t index = static_cast<size_t>(key);
  if (index > static_cast<size_t>(Key::Effects)) return false;
  const unsigned char code = x11_->code_of(binding.key.c_str());
  if (code == 0) return false;
  keycodes_[index] = code;
  hotkey_mods_[index] = binding.mods;
  return true;
}

uint8_t X11Input::held_mods(const Keymap& keymap) const {
  constexpr uint8_t kBits[kModKeys] = {keybind::kCtrl, keybind::kCtrl, keybind::kShift, keybind::kShift,
                                       keybind::kAlt,  keybind::kAlt,  keybind::kSuper, keybind::kSuper};
  uint8_t mods = 0;
  for (size_t i = 0; i < kModKeys; ++i) {
    if (is_down(keymap, mod_keycodes_[i])) mods |= kBits[i];
  }
  return mods;
}

bool X11Input::is_mod_key(unsigned code) const {
  return std::ranges::find(mod_keycodes_, static_cast<unsigned char>(code)) != mod_keycodes_.end();
}

void X11Input::begin_capture() { x11_->query_keymap(x11_->display, capture_keymap_.data()); }

std::optional<keybind::Binding> X11Input::capture() {
  Keymap keymap{};
  x11_->query_keymap(x11_->display, keymap.data());
  std::optional<keybind::Binding> result;
  for (unsigned code = 8; code < 256 && !result; ++code) {  // X keycodes start at 8
    if (!is_down(keymap, code) || is_down(capture_keymap_, code) || is_mod_key(code)) continue;
    const X11::KeySym keysym = x11_->keycode_to_keysym(x11_->display, static_cast<unsigned char>(code), 0, 0);
    const char* name = keysym != 0 ? x11_->keysym_to_string(keysym) : nullptr;
    if (name == nullptr) continue;  // a key with no symbol in this layout
    result = keybind::Binding{held_mods(keymap), name};
  }
  // Released keys may be pressed again; keys still held must not repeat.
  capture_keymap_ = keymap;
  return result;
}

X11Input::~X11Input() { grab(false); }

void X11Input::set_window(unsigned long window) {
  if (window != window_) {
    grab(false);
    window_ = window;
  }
}

InputState X11Input::poll(bool with_pointer) {
  InputState state;
  Keymap keymap{};
  x11_->query_keymap(x11_->display, keymap.data());
  for (size_t i = 0; i < keycodes_.size(); ++i) state.keys[i] = is_down(keymap, keycodes_[i]);
  // Hotkeys match only with exactly their modifiers: Ctrl+Home is not Home.
  const uint8_t mods = held_mods(keymap);
  for (size_t i = 0; i < hotkey_mods_.size(); ++i) state.keys[i] = state.keys[i] && mods == hotkey_mods_[i];
  // Typed characters: keys that went down since the last poll, through the
  // keyboard layout (level 1 with Shift). Polling at frame rate keeps up with typing.
  const bool shift = (mods & keybind::kShift) != 0;
  const bool chord = (mods & ~keybind::kShift) != 0;  // Ctrl+C and friends type nothing
  for (unsigned code = 8; code < 256 && !chord; ++code) {
    if (!is_down(keymap, code) || is_down(previous_keymap_, code)) continue;
    const X11::KeySym keysym =
        x11_->keycode_to_keysym(x11_->display, static_cast<unsigned char>(code), 0, shift ? 1 : 0);
    if (keysym >= 0x20 && keysym <= 0x7e) state.text += static_cast<char>(keysym);
  }
  previous_keymap_ = keymap;
  if (!with_pointer || window_ == 0) {
    return state;
  }

  X11::Window root = 0;
  X11::Window child = 0;
  int root_x = 0, root_y = 0, x = 0, y = 0;
  unsigned mask = 0;
  int pos_x = 0, pos_y = 0;
  unsigned width = 0, height = 0, border = 0, depth = 0;
  // Both calls fail (return 0) if the window is gone or on another screen.
  if (x11_->query_pointer(x11_->display, window_, &root, &child, &root_x, &root_y, &x, &y, &mask) != 0 &&
      x11_->get_geometry(x11_->display, window_, &root, &pos_x, &pos_y, &width, &height, &border, &depth) !=
          0) {
    // gamescope without -w/-h gives the game a 1280x720 X screen but lets it
    // make a bigger window, then scales that window to the display. The X
    // pointer stops at the screen edge, so the screen, not the window, is the
    // span the pointer covers, and it maps onto the whole picture.
    int root_pos_x = 0, root_pos_y = 0;
    unsigned root_width = 0, root_height = 0, root_border = 0, root_depth = 0;
    X11::Window root_root = 0;
    if (x11_->get_geometry(x11_->display, root, &root_root, &root_pos_x, &root_pos_y, &root_width,
                           &root_height, &root_border, &root_depth) != 0 &&
        root_width > 0 && root_height > 0) {
      width = std::min(width, root_width);
      height = std::min(height, root_height);
    }
    state.window_width = static_cast<float>(width);
    state.window_height = static_cast<float>(height);
    state.has_pointer = x >= 0 && y >= 0 && x < static_cast<int>(width) && y < static_cast<int>(height);
    state.pointer_x = static_cast<float>(x);
    state.pointer_y = static_cast<float>(y);
    state.left_button = (mask & kButton1Mask) != 0;
    state.right_button = (mask & kButton3Mask) != 0;
  }
  return state;
}

namespace {

const char* grab_status_name(int status) {
  switch (status) {
    case 0:
      return "ok";
    case 1:
      return "held by another client (the game?)";
    case 2:
      return "invalid time";
    case 3:
      return "window not viewable";
    case 4:
      return "frozen";
    default:
      return "unknown";
  }
}

}  // namespace

unsigned long X11Input::blank_cursor() {
  if (x11_->blank_cursor == 0 && window_ != 0) {
    static constexpr char kEmpty[2] = {0, 0};
    // XColor is {unsigned long pixel; unsigned short r, g, b; char flags, pad}.
    struct Color {
      unsigned long pixel;
      unsigned short red, green, blue;
      char flags, pad;
    } black{};
    const unsigned long bitmap = x11_->create_bitmap(x11_->display, window_, kEmpty, 1, 1);
    if (bitmap != 0) {
      x11_->blank_cursor = x11_->create_pixmap_cursor(x11_->display, bitmap, bitmap, &black, &black, 0, 0);
      x11_->free_pixmap(x11_->display, bitmap);
    }
  }
  return x11_->blank_cursor;  // 0 (None) keeps the window's own cursor
}

bool X11Input::grab(bool on) {
  if (!on) {
    if (pointer_grabbed_) x11_->ungrab_pointer(x11_->display, kCurrentTime);
    if (keyboard_grabbed_) x11_->ungrab_keyboard(x11_->display, kCurrentTime);
    if (pointer_grabbed_ || keyboard_grabbed_) x11_->flush(x11_->display);
    pointer_grabbed_ = keyboard_grabbed_ = false;
    grab_warned_ = false;
    return true;
  }
  if (keyboard_grabbed_ && pointer_grabbed_) return true;
  if (window_ == 0) {
    if (!grab_warned_) log::warn("menu open but the game window is unknown; the game still sees input");
    grab_warned_ = true;
    return false;
  }
  const auto now = std::chrono::steady_clock::now();
  if (now < next_grab_try_) return false;
  next_grab_try_ = now + std::chrono::milliseconds(250);

  int keyboard = kGrabSuccess;
  int pointer = kGrabSuccess;
  if (!keyboard_grabbed_) {
    keyboard = x11_->grab_keyboard(x11_->display, window_, 0, kGrabModeAsync, kGrabModeAsync, kCurrentTime);
    keyboard_grabbed_ = keyboard == kGrabSuccess;
  }
  if (!pointer_grabbed_) {
    // While we hold the grab the X server shows the grab's cursor. A blank one
    // hides the game's cursor, which gamescope would otherwise keep drawing
    // under ours.
    pointer = x11_->grab_pointer(x11_->display, window_, 0, kPointerEvents, kGrabModeAsync, kGrabModeAsync, 0,
                                 blank_cursor(), kCurrentTime);
    pointer_grabbed_ = pointer == kGrabSuccess;
  }
  x11_->flush(x11_->display);
  if (keyboard_grabbed_ && pointer_grabbed_) {
    if (grab_warned_) log::info("menu now has keyboard and mouse");
    return true;
  }
  if (!grab_warned_) {
    log::warn("menu could not take input from the game (window 0x{:x}): keyboard {}, mouse {}; retrying",
              window_, grab_status_name(keyboard), grab_status_name(pointer));
    grab_warned_ = true;
  }
  return false;
}

}  // namespace pupshade
