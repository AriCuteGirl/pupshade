#include "ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <format>

#include "imgui_internal.h"

namespace pupshade::ui {
namespace {

ImVec4 with_alpha(ImVec4 colour, float alpha) {
  colour.w *= alpha;
  return colour;
}

ImVec4 mix(const ImVec4& a, const ImVec4& b, float t) {
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

/// Eases a per-widget value towards `target` (0..1) for small transitions.
float animate(ImGuiID id, float target) {
  ImGuiStorage* storage = ImGui::GetStateStorage();
  float value = storage->GetFloat(id, target);
  const float step = std::min(1.0f, ImGui::GetIO().DeltaTime * 16.0f);
  value += (target - value) * step;
  if (std::fabs(target - value) < 0.002f) value = target;
  storage->SetFloat(id, value);
  return value;
}

void text_colored(const Theme& theme, const ImVec4& colour, ImFont* font, float size,
                  const std::string& text) {
  ImGui::PushFont(font, theme.px(size));
  ImGui::PushStyleColor(ImGuiCol_Text, colour);
  ImGui::TextUnformatted(text.c_str());
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

/// Right-aligns the next item of `width` on the current line.
void align_right(float width) {
  ImGui::SameLine();
  const float avail = ImGui::GetContentRegionAvail().x;
  if (avail > width) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - width);
}

/// macOS-style title bar: three dots (the first closes the menu), paw and
/// title centred, version on the right.
void title_bar(const Theme& theme, MenuModel& model) {
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const ImVec2 origin = ImGui::GetWindowPos();
  const float width = ImGui::GetWindowWidth();
  const float height = theme.px(theme.title_bar_height);
  const float mid_y = origin.y + height * 0.5f;

  draw->AddRectFilled(origin, {origin.x + width, origin.y + height}, theme.u32(theme.glass_highlight),
                      theme.px(theme.radius_window), ImDrawFlags_RoundTop);
  draw->AddLine({origin.x, origin.y + height}, {origin.x + width, origin.y + height},
                theme.u32(theme.divider));

  const float radius = theme.px(6.0f);
  const ImVec4 dots[] = {theme.dot_close, theme.dot_minimize, theme.dot_zoom};
  for (int i = 0; i < 3; ++i) {
    const ImVec2 center{origin.x + theme.px(20.0f) + theme.px(20.0f) * static_cast<float>(i), mid_y};
    draw->AddCircleFilled(center, radius, theme.u32(dots[i]));
  }

  // The red dot is a real close button.
  const ImVec2 close_center{origin.x + theme.px(20.0f), mid_y};
  ImGui::SetCursorScreenPos({close_center.x - radius - 2, close_center.y - radius - 2});
  if (ImGui::InvisibleButton("##close", {radius * 2 + 4, radius * 2 + 4})) {
    model.close_requested = true;
  }
  if (ImGui::IsItemHovered()) {
    const float r = radius * 0.45f;
    const ImU32 mark = theme.u32(with_alpha(theme.on_accent, 0.75f));
    draw->AddLine({close_center.x - r, close_center.y - r}, {close_center.x + r, close_center.y + r}, mark,
                  1.5f);
    draw->AddLine({close_center.x - r, close_center.y + r}, {close_center.x + r, close_center.y - r}, mark,
                  1.5f);
    ImGui::SetTooltip("Close menu (%s)", model.menu_key.c_str());
  }

  ImGui::PushFont(model.semibold, theme.px(theme.font_title));
  const char* title = "PupShade";
  const ImVec2 title_size = ImGui::CalcTextSize(title);
  const float paw = theme.px(15.0f);
  const float gap = theme.px(6.0f);
  const float start = origin.x + (width - (paw + gap + title_size.x)) * 0.5f;
  draw_paw(draw, {start + paw * 0.5f, mid_y}, paw, theme.u32(theme.accent));
  draw->AddText({start + paw + gap, mid_y - title_size.y * 0.5f}, theme.u32(theme.text), title);
  ImGui::PopFont();

  ImGui::PushFont(model.regular, theme.px(theme.font_small));
  const ImVec2 version_size = ImGui::CalcTextSize(model.version.c_str());
  draw->AddText({origin.x + width - theme.px(theme.space_l) - version_size.x, mid_y - version_size.y * 0.5f},
                theme.u32(theme.text_muted), model.version.c_str());
  ImGui::PopFont();

  ImGui::SetCursorScreenPos(
      {origin.x + theme.px(theme.space_l), origin.y + height + theme.px(theme.space_m)});
}

/// A switch whose knob carries a paw when on. Returns true when toggled.
bool paw_switch(const Theme& theme, const char* id, bool* value) {
  const float width = theme.px(46.0f);
  const float height = theme.px(26.0f);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const bool pressed = ImGui::InvisibleButton(id, {width, height});
  if (pressed) *value = !*value;
  const bool hovered = ImGui::IsItemHovered();

  const float t = animate(ImGui::GetItemID(), *value ? 1.0f : 0.0f);
  ImVec4 track = mix(theme.control_hover, theme.accent, t);
  if (hovered) track = mix(track, theme.accent_hover, *value ? 0.6f : 0.0f);
  if (hovered && !*value) track = with_alpha(theme.text, 0.22f);

  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(pos, {pos.x + width, pos.y + height}, theme.u32(track), height * 0.5f);
  const float knob_radius = height * 0.5f - theme.px(3.0f);
  const ImVec2 knob{pos.x + height * 0.5f + t * (width - height), pos.y + height * 0.5f};
  draw->AddCircleFilled({knob.x, knob.y + theme.px(1.0f)}, knob_radius,
                        theme.u32(with_alpha(theme.shadow, 0.6f)));
  draw->AddCircleFilled(knob, knob_radius, IM_COL32(255, 255, 255, 255));
  if (t > 0.01f) {
    draw_paw(draw, knob, knob_radius * 1.25f, theme.u32(with_alpha(theme.accent_active, t)));
  }
  return pressed;
}

/// Label on the left, value on the right, slider underneath.
bool slider_row(const Theme& theme, MenuModel& model, const char* label, const char* id, float* value,
                float min, float max) {
  ImGui::PushFont(model.regular, theme.px(theme.font_body));
  ImGui::TextUnformatted(label);
  const std::string shown = std::format("{:+.0f}%", *value * 100.0f);
  const std::string text = min >= 0.0f ? shown.substr(1) : shown;
  const float text_width = ImGui::CalcTextSize(text.c_str()).x;
  align_right(text_width);
  ImGui::PushStyleColor(ImGuiCol_Text, theme.text_muted);
  ImGui::TextUnformatted(text.c_str());
  ImGui::PopStyleColor();
  ImGui::PopFont();

  ImGui::SetNextItemWidth(-FLT_MIN);
  return ImGui::SliderFloat(id, value, min, max, "", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
}

/// A rounded, padded panel. Built on an auto-height child window so its
/// content region (wrapping, full-width sliders, right alignment) matches the
/// card's inner edges, and keyboard navigation flows straight through it.
class Card {
 public:
  Card(const Theme& theme, const char* id) : theme_(theme) {
    const float pad = theme.px(theme.space_m);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme.card);
    ImGui::PushStyleColor(ImGuiCol_Border, theme.divider);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme.px(theme.radius_card));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad, pad});
    ImGui::BeginChild(id, {0.0f, 0.0f},
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
    inner_width_ = ImGui::GetContentRegionAvail().x;
  }

  ~Card() {
    ImGui::EndChild();
    ImGui::Dummy({0.0f, theme_.px(theme_.space_xs)});
  }

  Card(const Card&) = delete;
  Card& operator=(const Card&) = delete;

  /// Content width inside the card, for right-aligned items.
  float inner_width() const { return inner_width_; }

 private:
  const Theme& theme_;
  float inner_width_ = 0.0f;
};

/// Positions the next item so it ends at the card's inner right edge.
void card_right(const Card& card, float card_left, float item_width) {
  ImGui::SameLine(card_left + card.inner_width() - item_width);
}

void divider(const Theme& theme, float width) {
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy({width, theme.px(theme.space_s)});
  const float y = pos.y + theme.px(theme.space_s) * 0.5f;
  ImGui::GetWindowDrawList()->AddLine({pos.x, y}, {pos.x + width, y}, theme.u32(theme.divider));
}

void effects_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##effects_card");
  const float left = ImGui::GetCursorPosX();

  ImGui::BeginGroup();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Effects");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               std::format("Press {} to toggle in game", model.effects_key));
  ImGui::EndGroup();
  card_right(card, left, theme.px(46.0f));
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + theme.px(4.0f));
  paw_switch(theme, "##effects", &model.effects);

  ImGui::Dummy({0, theme.px(theme.space_xs)});
  divider(theme, card.inner_width());

  ImGui::BeginDisabled(!model.effects);
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Clarity");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               "Sharper detail, livelier muted colours");
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  slider_row(theme, model, "Sharpen", "##sharpen", &model.sharpen, 0.0f, 1.0f);
  slider_row(theme, model, "Vibrance", "##vibrance", &model.vibrance, -1.0f, 1.0f);

  ImGui::Dummy({0, theme.px(theme.space_xs)});
  ImGui::PushFont(model.regular, theme.px(theme.font_small));
  const char* reset = "Reset to defaults";
  const float reset_width = ImGui::CalcTextSize(reset).x + ImGui::GetStyle().FramePadding.x * 2;
  ImGui::SetCursorPosX(left + card.inner_width() - reset_width);
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_Text, theme.accent);
  if (ImGui::Button(reset)) {
    model.sharpen = model.default_sharpen;
    model.vibrance = model.default_vibrance;
  }
  ImGui::PopStyleColor(2);
  ImGui::PopFont();
  ImGui::EndDisabled();
}

void stat(const Theme& theme, const MenuModel& model, const std::string& value, const char* label) {
  ImGui::BeginGroup();
  text_colored(theme, theme.text, model.semibold, theme.font_stat, value);
  text_colored(theme, theme.text_muted, model.regular, theme.font_small, label);
  ImGui::EndGroup();
}

void stats_card(const Theme& theme, const MenuModel& model) {
  Card card(theme, "##stats_card");
  const float left = ImGui::GetCursorPosX();
  const float column = card.inner_width() / 3.0f;
  const float frame_ms = model.fps > 0.0f ? 1000.0f / model.fps : 0.0f;

  stat(theme, model, model.fps > 0.0f ? std::format("{:.0f}", model.fps) : "–", "FPS");
  ImGui::SameLine(left + column);
  stat(theme, model, frame_ms > 0.0f ? std::format("{:.1f}", frame_ms) : "–", "Frame time, ms");
  ImGui::SameLine(left + column * 2);
  stat(theme, model, std::format("{}p", model.height),
       std::format("{} × {}", model.width, model.height).c_str());
}

/// A key cap that can be clicked to rebind it. While `listening` it pulses and
/// asks for a key. Returns true when clicked.
bool key_button(const Theme& theme, const MenuModel& model, const char* id, const std::string& key,
                bool listening, bool fixed) {
  const std::string text = listening ? "Press a key…" : key;
  ImGui::PushFont(model.semibold, theme.px(theme.font_small));
  const ImVec2 text_size = ImGui::CalcTextSize(text.c_str());
  const ImVec2 pad{theme.px(10.0f), theme.px(4.0f)};
  const ImVec2 size{std::max(text_size.x + pad.x * 2, theme.px(64.0f)), text_size.y + pad.y * 2};
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const bool clicked = fixed ? (ImGui::Dummy(size), false) : ImGui::InvisibleButton(id, size);
  const bool hovered = !fixed && ImGui::IsItemHovered();
  const bool held = !fixed && ImGui::IsItemActive();

  ImVec4 fill = theme.control;
  ImVec4 edge = theme.border;
  ImVec4 ink = fixed ? theme.text_muted : theme.text;
  if (listening) {
    // A slow breathing glow while waiting for the key.
    const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.0f);
    fill = with_alpha(theme.accent_soft, 0.7f + 0.3f * pulse);
    edge = with_alpha(theme.accent, 0.6f + 0.4f * pulse);
    ink = theme.accent_hover;
  } else if (held) {
    fill = theme.accent_soft;
    edge = theme.accent_active;
  } else if (hovered) {
    fill = theme.control_hover;
    edge = with_alpha(theme.accent, 0.7f);
  }
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const ImVec2 end{pos.x + size.x, pos.y + size.y};
  const float radius = theme.px(theme.radius_control);
  // A key-cap lip: a slightly darker band at the bottom.
  draw->AddRectFilled({pos.x, pos.y + theme.px(2.0f)}, {end.x, end.y + theme.px(2.0f)},
                      theme.u32(with_alpha(theme.shadow, 0.5f)), radius);
  draw->AddRectFilled(pos, end, theme.u32(fill), radius);
  draw->AddRect(pos, end, theme.u32(edge), radius, listening ? theme.px(1.5f) : 1.0f);
  draw->AddText({pos.x + (size.x - text_size.x) * 0.5f, pos.y + pad.y}, theme.u32(ink), text.c_str());
  if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) {
    const float inset = -theme.px(3.0f);
    draw->AddRect({pos.x + inset, pos.y + inset}, {end.x - inset, end.y - inset}, theme.u32(theme.accent),
                  radius - inset, theme.px(2.0f));
  }
  ImGui::PopFont();
  if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  return clicked;
}

/// One "action ........ [key]" line of the Controls card.
void control_row(const Theme& theme, MenuModel& model, const Card& card, float left, const char* action,
                 const char* id, const std::string& key, Hotkey hotkey) {
  const bool fixed = hotkey == Hotkey::None;
  const bool listening = !fixed && model.listening == hotkey;
  const float row_height = theme.px(26.0f);
  const float y = ImGui::GetCursorPosY();
  ImGui::SetCursorPosY(y + (row_height - theme.px(theme.font_body)) * 0.5f - theme.px(1.0f));
  text_colored(theme, fixed ? theme.text_muted : theme.text, model.regular, theme.font_body, action);

  ImGui::PushFont(model.semibold, theme.px(theme.font_small));
  const std::string shown = listening ? "Press a key…" : key;
  const float width = std::max(ImGui::CalcTextSize(shown.c_str()).x + theme.px(20.0f), theme.px(64.0f));
  ImGui::PopFont();
  card_right(card, left, width);
  ImGui::SetCursorPosY(y);
  if (key_button(theme, model, id, key, listening, fixed)) {
    model.rebind_request = listening ? Hotkey::None : hotkey;
  }
  ImGui::SetCursorPosY(y + row_height);
  ImGui::Dummy({0, theme.px(theme.space_s)});  // ImGui wants an item after moving the cursor
}

void controls_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##controls_card");
  const float left = ImGui::GetCursorPosX();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Controls");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               model.listening != Hotkey::None ? "Press the new key or combo. Esc cancels."
                                               : "Click a key to change it. Saved for this game.");
  ImGui::Dummy({0, theme.px(theme.space_s)});
  control_row(theme, model, card, left, "Open menu", "##bind_menu", model.menu_key, Hotkey::Menu);
  control_row(theme, model, card, left, "Effects on / off", "##bind_effects", model.effects_key,
              Hotkey::Effects);
  control_row(theme, model, card, left, "Close menu", "##bind_close", "Esc", Hotkey::None);
  if (!model.controls_notice.empty()) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + card.inner_width());
    text_colored(theme, theme.accent_hover, model.regular, theme.font_small, model.controls_notice);
    ImGui::PopTextWrapPos();
  }
}

/// A soft pink banner for problems the player should know about.
void notice_banner(const Theme& theme, const MenuModel& model, const std::string& message) {
  const float width = ImGui::GetContentRegionAvail().x;
  const ImVec2 pad{theme.px(theme.space_m), theme.px(theme.space_s)};
  ImGui::PushFont(model.regular, theme.px(theme.font_small));
  const float wrap = width - pad.x * 2;
  const ImVec2 text_size = ImGui::CalcTextSize(message.c_str(), nullptr, false, wrap);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 end{pos.x + width, pos.y + text_size.y + pad.y * 2};
  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(pos, end, theme.u32(theme.accent_soft), theme.px(theme.radius_card));
  draw->AddRect(pos, end, theme.u32(with_alpha(theme.accent, 0.45f)), theme.px(theme.radius_card));
  draw->AddText(nullptr, 0.0f, {pos.x + pad.x, pos.y + pad.y}, theme.u32(theme.text), message.c_str(),
                nullptr, wrap);
  ImGui::Dummy({width, end.y - pos.y + theme.px(theme.space_xs)});
  ImGui::PopFont();
}

}  // namespace

void draw_paw(ImDrawList* draw_list, ImVec2 center, float size, ImU32 colour) {
  // Proportions of a paw print, in units of `size`.
  draw_list->AddEllipseFilled({center.x, center.y + size * 0.16f}, {size * 0.30f, size * 0.24f}, colour);
  const ImVec2 toes[] = {{-0.36f, -0.08f}, {-0.14f, -0.32f}, {0.14f, -0.32f}, {0.36f, -0.08f}};
  for (const ImVec2& toe : toes) {
    draw_list->AddCircleFilled({center.x + toe.x * size, center.y + toe.y * size}, size * 0.13f, colour);
  }
}

void apply_style(const Theme& theme) {
  ImGuiStyle style;
  style.WindowPadding = {theme.space_l, 0.0f};
  style.WindowRounding = theme.radius_window;
  style.WindowBorderSize = 1.0f;
  style.FramePadding = {theme.space_s, 3.0f};
  style.FrameRounding = theme.radius_control;
  style.ItemSpacing = {theme.space_s, theme.space_s};
  style.ItemInnerSpacing = {theme.space_xs, theme.space_xs};
  style.GrabMinSize = 16.0f;
  style.GrabRounding = 999.0f;
  style.PopupRounding = theme.radius_control;
  style.PopupBorderSize = 1.0f;
  style.DisabledAlpha = 0.45f;
  style.MouseCursorScale = 1.0f;
  style.ScaleAllSizes(theme.scale);

  ImVec4* c = style.Colors;
  c[ImGuiCol_Text] = theme.text;
  c[ImGuiCol_TextDisabled] = theme.text_muted;
  c[ImGuiCol_WindowBg] = theme.glass;
  c[ImGuiCol_PopupBg] = with_alpha(theme.glass, 1.15f);
  c[ImGuiCol_Border] = theme.border;
  c[ImGuiCol_FrameBg] = theme.control;
  c[ImGuiCol_FrameBgHovered] = theme.control_hover;
  c[ImGuiCol_FrameBgActive] = theme.control_hover;
  c[ImGuiCol_SliderGrab] = theme.accent;
  c[ImGuiCol_SliderGrabActive] = theme.accent_active;
  c[ImGuiCol_CheckMark] = theme.accent;
  c[ImGuiCol_Button] = theme.control;
  c[ImGuiCol_ButtonHovered] = theme.control_hover;
  c[ImGuiCol_ButtonActive] = theme.accent_soft;
  c[ImGuiCol_Header] = theme.accent_soft;
  c[ImGuiCol_HeaderHovered] = theme.accent_soft;
  c[ImGuiCol_HeaderActive] = theme.accent_soft;
  c[ImGuiCol_Separator] = theme.divider;
  c[ImGuiCol_TextSelectedBg] = theme.accent_soft;
  c[ImGuiCol_NavCursor] = theme.accent;
  ImGui::GetStyle() = style;
}

namespace {

/// Our own pointer: games hide the system cursor, and ImGui's built-in one is
/// a tiny bitmap. A soft-shadowed pink arrow with a white rim, scaled with the
/// menu.
void draw_cursor(const Theme& theme) {
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  if (!ImGui::IsMousePosValid(&mouse)) return;
  // Arrow outline in units of 1px at scale 1, tip at the origin.
  static constexpr ImVec2 kArrow[] = {{0, 0},      {0, 17},    {4.5f, 13}, {7.5f, 19.5f},
                                      {10.5f, 18}, {7.5f, 12}, {13, 12}};
  ImVec2 points[std::size(kArrow)];
  ImVec2 shadow[std::size(kArrow)];
  for (size_t i = 0; i < std::size(kArrow); ++i) {
    points[i] = {mouse.x + theme.px(kArrow[i].x * 1.25f), mouse.y + theme.px(kArrow[i].y * 1.25f)};
    shadow[i] = {points[i].x + theme.px(1.0f), points[i].y + theme.px(2.0f)};
  }
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  const int count = static_cast<int>(std::size(kArrow));
  // Concave outline, so the filled variant that handles it.
  draw->AddConcavePolyFilled(shadow, count, theme.u32(with_alpha(theme.shadow, 0.45f)));
  // Pink body, crisp white rim: readable on dark and bright scenes alike.
  draw->AddConcavePolyFilled(points, count, theme.u32(theme.accent));
  draw->AddPolyline(points, count, IM_COL32(255, 255, 255, 235), theme.px(1.25f), ImDrawFlags_Closed);
}

}  // namespace

void draw_menu(const Theme& theme, MenuModel& model) {
  const float width = theme.px(theme.window_width);
  ImGui::SetNextWindowPos({theme.px(32.0f), theme.px(32.0f)}, ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints({width, 0.0f}, {width, FLT_MAX});
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse;
  ImGui::PushFont(model.regular, theme.px(theme.font_body));
  if (ImGui::Begin("PupShade", nullptr, kFlags)) {
    title_bar(theme, model);
    if (!model.game.empty()) {
      const std::string subtitle = model.engine.empty() ? model.game : model.game + "  ·  " + model.engine;
      text_colored(theme, theme.text_muted, model.regular, theme.font_small, subtitle);
      ImGui::Dummy({0, theme.px(theme.space_xs)});
    }
    if (!model.settings_error.empty()) {
      notice_banner(theme, model, model.settings_error);
    }
    effects_card(theme, model);
    controls_card(theme, model);
    stats_card(theme, model);

    // Soft drop shadow behind the window.
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    ImDrawList* background = ImGui::GetBackgroundDrawList();
    for (int i = 1; i <= 6; ++i) {
      const float spread = theme.px(3.0f) * static_cast<float>(i);
      const ImVec4 colour = with_alpha(theme.shadow, 0.22f / static_cast<float>(i));
      background->AddRectFilled({pos.x - spread, pos.y - spread + theme.px(6.0f)},
                                {pos.x + size.x + spread, pos.y + size.y + spread + theme.px(6.0f)},
                                theme.u32(colour), theme.px(theme.radius_window) + spread);
    }
  }
  ImGui::End();
  ImGui::PopFont();
  draw_cursor(theme);
}

}  // namespace pupshade::ui
