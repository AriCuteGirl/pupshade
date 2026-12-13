#include "keybind.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace pupshade::keybind {
namespace {

struct ModName {
  Mod mod;
  std::string_view name;   // canonical, as written to files
  std::string_view alias;  // also accepted when parsing
};

constexpr std::array kMods = {
    ModName{kCtrl, "Ctrl", "Control"},
    ModName{kShift, "Shift", "Shift"},
    ModName{kAlt, "Alt", "Meta"},
    ModName{kSuper, "Super", "Win"},
};

bool iequals(std::string_view a, std::string_view b) {
  return std::ranges::equal(a, b, [](char x, char y) {
    return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
  });
}

// Keysym names are ASCII letters, digits and underscores (XStringToKeysym also
// takes "0x..." and "U+..." forms, which this covers too, minus the '+').
bool valid_key_name(std::string_view name) {
  return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
  });
}

std::string_view trim(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) text.remove_prefix(1);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) text.remove_suffix(1);
  return text;
}

}  // namespace

std::optional<Binding> parse(std::string_view text) {
  Binding binding;
  while (true) {
    const size_t plus = text.find('+');
    const std::string_view part = trim(text.substr(0, plus));
    if (plus == std::string_view::npos) {
      if (!valid_key_name(part)) return std::nullopt;
      for (const ModName& mod : kMods) {
        if (iequals(part, mod.name) || iequals(part, mod.alias)) return std::nullopt;  // modifier only
      }
      binding.key = std::string(part);
      return binding;
    }
    const auto mod = std::ranges::find_if(
        kMods, [&](const ModName& m) { return iequals(part, m.name) || iequals(part, m.alias); });
    if (mod == kMods.end() || (binding.mods & mod->mod) != 0) return std::nullopt;
    binding.mods |= mod->mod;
    text.remove_prefix(plus + 1);
  }
}

std::string to_string(const Binding& binding) {
  std::string text;
  for (const ModName& mod : kMods) {
    if ((binding.mods & mod.mod) != 0) {
      text += mod.name;
      text += '+';
    }
  }
  return text + binding.key;
}

std::string label(const Binding& binding) {
  static constexpr std::array<std::pair<std::string_view, std::string_view>, 8> kPretty = {{
      {"Prior", "Page Up"},
      {"Next", "Page Down"},
      {"Return", "Enter"},
      {"space", "Space"},
      {"Escape", "Esc"},
      {"Scroll_Lock", "Scroll Lock"},
      {"Pause", "Pause"},
      {"Print", "Print Screen"},
  }};
  std::string key = binding.key;
  if (const auto it =
          std::ranges::find(kPretty, std::string_view(key), &decltype(kPretty)::value_type::first);
      it != kPretty.end()) {
    key = it->second;
  } else if (key.size() == 1) {
    key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
  } else if (key.starts_with("KP_")) {
    key = "Num " + key.substr(3);
  }
  std::string text;
  for (const ModName& mod : kMods) {
    if ((binding.mods & mod.mod) != 0) {
      text += mod.name;
      text += " + ";
    }
  }
  return text + key;
}

bool is_reserved(const Binding& binding) { return binding.mods == 0 && binding.key == "Escape"; }

}  // namespace pupshade::keybind
