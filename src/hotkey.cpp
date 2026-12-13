#include "hotkey.hpp"

#include <dlfcn.h>

#include <cstdlib>

#include "log.hpp"

namespace pupshade {

// Minimal libX11 surface, declared here so building needs no X11 headers.
struct Hotkey::X11 {
  using Display = void;
  using KeySym = unsigned long;
  using OpenDisplay = Display* (*)(const char*);
  using CloseDisplay = int (*)(Display*);
  using QueryKeymap = int (*)(Display*, char[32]);
  using StringToKeysym = KeySym (*)(const char*);
  using KeysymToKeycode = unsigned char (*)(Display*, KeySym);

  void* library = nullptr;
  Display* display = nullptr;
  CloseDisplay close_display = nullptr;
  QueryKeymap query_keymap = nullptr;

  ~X11() {
    if (display != nullptr) close_display(display);
    if (library != nullptr) dlclose(library);
  }
};

std::unique_ptr<Hotkey> Hotkey::open(std::string_view key_name) {
  const char* display_name = std::getenv("DISPLAY");
  if (display_name == nullptr || *display_name == '\0') {
    log::warn("no X display (DISPLAY unset, pure Wayland?): toggle key unavailable, effects stay on");
    return nullptr;
  }

  auto x11 = std::make_unique<X11>();
  x11->library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
  if (x11->library == nullptr) {
    log::warn("cannot load libX11 ({}): toggle key unavailable", dlerror());
    return nullptr;
  }
  auto open_display = reinterpret_cast<X11::OpenDisplay>(dlsym(x11->library, "XOpenDisplay"));
  auto to_keysym = reinterpret_cast<X11::StringToKeysym>(dlsym(x11->library, "XStringToKeysym"));
  auto to_keycode = reinterpret_cast<X11::KeysymToKeycode>(dlsym(x11->library, "XKeysymToKeycode"));
  x11->close_display = reinterpret_cast<X11::CloseDisplay>(dlsym(x11->library, "XCloseDisplay"));
  x11->query_keymap = reinterpret_cast<X11::QueryKeymap>(dlsym(x11->library, "XQueryKeymap"));
  if (!open_display || !to_keysym || !to_keycode || !x11->close_display || !x11->query_keymap) {
    log::warn("libX11 is missing expected functions: toggle key unavailable");
    return nullptr;
  }

  const std::string name(key_name);
  const X11::KeySym keysym = to_keysym(name.c_str());
  if (keysym == 0) {
    log::warn("unknown PUPSHADE_TOGGLE_KEY '{}': use an X11 key name such as Home, F10 or Scroll_Lock", name);
    return nullptr;
  }
  // Our own connection: we never touch the game's Display, so no locking with it.
  x11->display = open_display(display_name);
  if (x11->display == nullptr) {
    log::warn("cannot open X display '{}': toggle key unavailable", display_name);
    return nullptr;
  }
  const unsigned char keycode = to_keycode(x11->display, keysym);
  if (keycode == 0) {
    log::warn("key '{}' is not on this keyboard layout: toggle key unavailable", name);
    return nullptr;
  }
  log::info("press {} to toggle effects", name);
  return std::unique_ptr<Hotkey>(new Hotkey(std::move(x11), keycode));
}

Hotkey::Hotkey(std::unique_ptr<X11> x11, unsigned char keycode) : x11_(std::move(x11)), keycode_(keycode) {}

Hotkey::~Hotkey() = default;

bool Hotkey::poll_pressed() {
  using namespace std::chrono_literals;
  std::lock_guard lock(mutex_);
  const auto now = std::chrono::steady_clock::now();
  if (now < next_poll_) {
    return false;
  }
  // One X round trip per poll; 8 ms keeps it well under a frame at 120 Hz.
  next_poll_ = now + 8ms;
  char keys[32] = {};
  x11_->query_keymap(x11_->display, keys);
  const bool down = (keys[keycode_ / 8] & (1 << (keycode_ % 8))) != 0;
  return detector_.update(down);
}

}  // namespace pupshade
