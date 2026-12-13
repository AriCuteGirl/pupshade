#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "imgui.h"

/// PupShade's menu: design tokens, custom widgets and the menu layout.
/// Look: frosted dark glass, macOS-style title bar, soft pink accent, paws.
namespace pupshade::ui {

/// Design tokens. Every colour and size in the menu comes from here; sizes
/// are at 1080p and multiplied by Theme::scale.
struct Theme {
  float scale = 1.0f;

  // Colour (straight alpha).
  ImVec4 glass{0.110f, 0.086f, 0.133f, 0.80f};      // window body
  ImVec4 glass_highlight{1.0f, 1.0f, 1.0f, 0.07f};  // top sheen
  ImVec4 card{1.0f, 1.0f, 1.0f, 0.045f};
  ImVec4 border{1.0f, 1.0f, 1.0f, 0.13f};
  ImVec4 divider{1.0f, 1.0f, 1.0f, 0.08f};
  ImVec4 shadow{0.0f, 0.0f, 0.0f, 0.38f};
  ImVec4 text{0.969f, 0.949f, 0.980f, 1.0f};           // #F7F2FA
  ImVec4 text_muted{0.725f, 0.686f, 0.769f, 1.0f};     // #B9AFC4
  ImVec4 accent{1.0f, 0.494f, 0.714f, 1.0f};           // #FF7EB6
  ImVec4 accent_hover{1.0f, 0.596f, 0.776f, 1.0f};     // #FF98C6
  ImVec4 accent_active{0.941f, 0.376f, 0.624f, 1.0f};  // #F0609F
  ImVec4 accent_soft{1.0f, 0.494f, 0.714f, 0.20f};
  ImVec4 on_accent{0.165f, 0.059f, 0.118f, 1.0f};  // #2A0F1E
  ImVec4 control{1.0f, 1.0f, 1.0f, 0.09f};
  ImVec4 control_hover{1.0f, 1.0f, 1.0f, 0.14f};
  ImVec4 dot_close{1.0f, 0.373f, 0.341f, 1.0f};  // title-bar dots
  ImVec4 dot_minimize{0.996f, 0.737f, 0.180f, 1.0f};
  ImVec4 dot_zoom{0.157f, 0.784f, 0.251f, 1.0f};

  // Type (px at 1080p).
  float font_body = 15.0f;
  float font_small = 13.0f;
  float font_title = 15.0f;
  float font_stat = 26.0f;

  // Shape and spacing (px at 1080p).
  float radius_window = 14.0f;
  float radius_card = 10.0f;
  float radius_control = 8.0f;
  float space_xs = 4.0f;
  float space_s = 8.0f;
  float space_m = 12.0f;
  float space_l = 16.0f;
  float title_bar_height = 38.0f;
  float window_width = 400.0f;

  float px(float value) const { return value * scale; }
  ImU32 u32(const ImVec4& colour) const { return ImGui::ColorConvertFloat4ToU32(colour); }
};

/// Applies the theme to ImGui's style. Call after the context is created.
void apply_style(const Theme& theme);

/// The two keys the menu can rebind.
enum class Hotkey : uint8_t { None, Menu, Effects };

/// Everything the menu shows or edits.
struct MenuModel {
  ImFont* regular = nullptr;
  ImFont* semibold = nullptr;
  std::string game;
  std::string engine;
  std::string version;
  unsigned width = 0;
  unsigned height = 0;
  float fps = 0.0f;
  float default_sharpen = 0.6f;
  float default_vibrance = 0.3f;
  std::string menu_key;  // labels, e.g. "Ctrl + F10"
  std::string effects_key;
  Hotkey listening = Hotkey::None;  // which key is waiting for a new press
  std::string controls_notice;      // why the last rebind was refused
  std::string settings_error;       // a problem reading or saving settings

  // Edited in place by the menu.
  bool effects = true;
  float sharpen = 0.6f;
  float vibrance = 0.3f;
  bool close_requested = false;
  /// Set when a key chip is clicked: start listening for that key (None stops).
  std::optional<Hotkey> rebind_request;
};

/// Draws the menu window for this frame.
void draw_menu(const Theme& theme, MenuModel& model);

/// A paw print: one pad and four toes, centred on `center`, `size` wide.
void draw_paw(ImDrawList* draw_list, ImVec2 center, float size, ImU32 colour);

}  // namespace pupshade::ui
