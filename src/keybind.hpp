#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

/// Hotkey bindings: an X11 key name plus optional modifiers, written as
/// "Home", "F10" or "Ctrl+Shift+F12". Pure logic; X11 resolves the names.
namespace pupshade::keybind {

/// Modifier bits. A binding matches only when exactly these are held.
enum Mod : uint8_t {
  kCtrl = 1u << 0,
  kShift = 1u << 1,
  kAlt = 1u << 2,
  kSuper = 1u << 3,
};

struct Binding {
  uint8_t mods = 0;
  /// X11 keysym name as XStringToKeysym takes it: "Home", "F10", "a".
  std::string key;

  bool operator==(const Binding&) const = default;
};

/// Parses "Ctrl+Alt+F10" (modifier names are case-insensitive, any order).
/// Returns nullopt for empty, malformed or modifier-only text.
std::optional<Binding> parse(std::string_view text);

/// The form `parse` reads back, as stored in settings files.
std::string to_string(const Binding& binding);

/// A short label for the menu: "Ctrl + Page Up", "A".
std::string label(const Binding& binding);

/// Escape always closes the menu (and cancels rebinding), so it cannot be bound alone.
bool is_reserved(const Binding& binding);

}  // namespace pupshade::keybind
