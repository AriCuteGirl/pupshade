#include "input.hpp"

#include <dlfcn.h>

#include <cstdlib>

#include "log.hpp"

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

  ~X11() {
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

std::unique_ptr<X11Input> X11Input::open(std::string_view menu_key, std::string_view effects_key) {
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
  X11::KeySym (*to_keysym)(const char*) = nullptr;
  unsigned char (*to_keycode)(X11::Display*, X11::KeySym) = nullptr;
  void* lib = x11->library;
  const bool loaded =
      load_symbol(lib, "XOpenDisplay", open_display) && load_symbol(lib, "XStringToKeysym", to_keysym) &&
      load_symbol(lib, "XKeysymToKeycode", to_keycode) &&
      load_symbol(lib, "XCloseDisplay", x11->close_display) &&
      load_symbol(lib, "XQueryKeymap", x11->query_keymap) &&
      load_symbol(lib, "XQueryPointer", x11->query_pointer) &&
      load_symbol(lib, "XGetGeometry", x11->get_geometry) &&
      load_symbol(lib, "XGrabKeyboard", x11->grab_keyboard) &&
      load_symbol(lib, "XGrabPointer", x11->grab_pointer) &&
      load_symbol(lib, "XUngrabKeyboard", x11->ungrab_keyboard) &&
      load_symbol(lib, "XUngrabPointer", x11->ungrab_pointer) && load_symbol(lib, "XFlush", x11->flush);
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

  const std::string names[] = {std::string(menu_key),
                               std::string(effects_key),
                               "Up",
                               "Down",
                               "Left",
                               "Right",
                               "Return",
                               "space",
                               "Escape",
                               "Tab",
                               "Shift_L"};
  static_assert(std::size(names) == static_cast<size_t>(Key::Count));
  std::array<unsigned char, static_cast<size_t>(Key::Count)> keycodes{};
  for (size_t i = 0; i < keycodes.size(); ++i) {
    const X11::KeySym keysym = to_keysym(names[i].c_str());
    keycodes[i] = keysym != 0 ? to_keycode(x11->display, keysym) : 0;
    if (keycodes[i] == 0 && i <= static_cast<size_t>(Key::Effects)) {
      log::warn("unknown key '{}': use an X11 key name such as Home, End, F10 or Scroll_Lock", names[i]);
      return nullptr;
    }
  }
  log::info("press {} for the menu, {} to toggle effects", names[0], names[1]);
  return std::unique_ptr<X11Input>(new X11Input(std::move(x11), keycodes));
}

X11Input::X11Input(std::unique_ptr<X11> x11,
                   std::array<unsigned char, static_cast<size_t>(Key::Count)> keycodes)
    : x11_(std::move(x11)), keycodes_(keycodes) {}

X11Input::~X11Input() {
  if (grabbed_) grab(false);
}

void X11Input::set_window(unsigned long window) {
  if (window != window_) {
    if (grabbed_) grab(false);
    window_ = window;
  }
}

InputState X11Input::poll(bool with_pointer) {
  InputState state;
  char keymap[32] = {};
  x11_->query_keymap(x11_->display, keymap);
  for (size_t i = 0; i < keycodes_.size(); ++i) {
    const unsigned char code = keycodes_[i];
    state.keys[i] = code != 0 && (keymap[code / 8] & (1 << (code % 8))) != 0;
  }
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

bool X11Input::grab(bool on) {
  if (on == grabbed_) return true;
  if (!on) {
    x11_->ungrab_pointer(x11_->display, kCurrentTime);
    x11_->ungrab_keyboard(x11_->display, kCurrentTime);
    x11_->flush(x11_->display);
    grabbed_ = false;
    return true;
  }
  if (window_ == 0) return false;
  const int keyboard =
      x11_->grab_keyboard(x11_->display, window_, 0, kGrabModeAsync, kGrabModeAsync, kCurrentTime);
  const int pointer = x11_->grab_pointer(x11_->display, window_, 0, kPointerEvents, kGrabModeAsync,
                                         kGrabModeAsync, 0, 0, kCurrentTime);
  x11_->flush(x11_->display);
  grabbed_ = keyboard == kGrabSuccess || pointer == kGrabSuccess;
  if (keyboard != kGrabSuccess || pointer != kGrabSuccess) {
    log::debug("input grab: keyboard {}, pointer {} (0 = ok, 1 = held by the game)", keyboard, pointer);
  }
  return keyboard == kGrabSuccess && pointer == kGrabSuccess;
}

}  // namespace pupshade
