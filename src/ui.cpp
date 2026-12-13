#include "ui.hpp"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <format>
#include <span>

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

// ---------------------------------------------------------------------------
// Icons: one line-icon family, drawn with the same stroke, so they match the
// paw and the title-bar dots at any scale.

enum class Icon : uint8_t { Effects, Presets, Controls, Settings, Handle, Chevron, Plus, Close, Folder };

void draw_icon(const Theme& theme, ImDrawList* draw, Icon icon, ImVec2 c, float size, ImU32 colour,
               float turn = 0.0f) {
  const float s = size * 0.5f;
  const float stroke = std::max(1.0f, theme.px(1.6f));
  auto star = [&](ImVec2 at, float r) {
    const float k = r * 0.28f;
    const ImVec2 pts[] = {{at.x, at.y - r}, {at.x + k, at.y - k}, {at.x + r, at.y}, {at.x + k, at.y + k},
                          {at.x, at.y + r}, {at.x - k, at.y + k}, {at.x - r, at.y}, {at.x - k, at.y - k}};
    draw->AddConcavePolyFilled(pts, 8, colour);
  };
  switch (icon) {
    case Icon::Effects:  // sparkles
      star({c.x - s * 0.2f, c.y + s * 0.15f}, s * 0.8f);
      star({c.x + s * 0.62f, c.y - s * 0.55f}, s * 0.38f);
      break;
    case Icon::Presets: {  // a stack of cards
      for (int i = 2; i >= 0; --i) {
        const float o = s * 0.32f * static_cast<float>(i);
        const ImVec2 a{c.x - s * 0.85f + o, c.y - s * 0.55f - o * 0.6f + s * 0.4f};
        const ImVec2 b{c.x + s * 0.55f + o, c.y + s * 0.55f - o * 0.6f + s * 0.4f};
        draw->AddRect(a, b, colour, theme.px(2.5f), stroke * (i == 0 ? 1.0f : 0.8f));
      }
      break;
    }
    case Icon::Controls: {  // keyboard
      draw->AddRect({c.x - s, c.y - s * 0.62f}, {c.x + s, c.y + s * 0.62f}, colour, theme.px(3.0f), stroke);
      for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 4; ++col) {
          draw->AddCircleFilled({c.x - s * 0.6f + s * 0.4f * static_cast<float>(col),
                                 c.y - s * 0.25f + s * 0.3f * static_cast<float>(row)},
                                stroke * 0.6f, colour);
        }
      }
      draw->AddLine({c.x - s * 0.4f, c.y + s * 0.32f}, {c.x + s * 0.4f, c.y + s * 0.32f}, colour, stroke);
      break;
    }
    case Icon::Settings: {  // sliders
      const float knobs[] = {0.35f, -0.4f, 0.1f};
      for (int i = 0; i < 3; ++i) {
        const float y = c.y + s * (-0.6f + 0.6f * static_cast<float>(i));
        draw->AddLine({c.x - s, y}, {c.x + s, y}, colour, stroke);
        draw->AddCircleFilled({c.x + s * knobs[i], y}, s * 0.24f, colour);
      }
      break;
    }
    case Icon::Handle:  // drag grip, 2 x 3 dots
      for (int row = -1; row <= 1; ++row) {
        for (int col = -1; col <= 1; col += 2) {
          draw->AddCircleFilled(
              {c.x + s * 0.3f * static_cast<float>(col), c.y + s * 0.55f * static_cast<float>(row)},
              stroke * 0.75f, colour);
        }
      }
      break;
    case Icon::Chevron: {  // ">" turned by `turn` (0 right, 1 down)
      const float angle = turn * 1.5707963f;
      auto rot = [&](float x, float y) {
        return ImVec2{c.x + x * std::cos(angle) - y * std::sin(angle),
                      c.y + x * std::sin(angle) + y * std::cos(angle)};
      };
      const ImVec2 pts[] = {rot(-s * 0.22f, -s * 0.45f), rot(s * 0.25f, 0.0f), rot(-s * 0.22f, s * 0.45f)};
      draw->AddPolyline(pts, 3, colour, stroke);
      break;
    }
    case Icon::Plus:
      draw->AddLine({c.x - s * 0.6f, c.y}, {c.x + s * 0.6f, c.y}, colour, stroke);
      draw->AddLine({c.x, c.y - s * 0.6f}, {c.x, c.y + s * 0.6f}, colour, stroke);
      break;
    case Icon::Close:
      draw->AddLine({c.x - s * 0.45f, c.y - s * 0.45f}, {c.x + s * 0.45f, c.y + s * 0.45f}, colour, stroke);
      draw->AddLine({c.x - s * 0.45f, c.y + s * 0.45f}, {c.x + s * 0.45f, c.y - s * 0.45f}, colour, stroke);
      break;
    case Icon::Folder: {
      const ImVec2 pts[] = {{c.x - s, c.y - s * 0.6f},         {c.x - s * 0.3f, c.y - s * 0.6f},
                            {c.x - s * 0.1f, c.y - s * 0.35f}, {c.x + s, c.y - s * 0.35f},
                            {c.x + s, c.y + s * 0.65f},        {c.x - s, c.y + s * 0.65f}};
      draw->AddPolyline(pts, 6, colour, stroke, ImDrawFlags_Closed);
      break;
    }
  }
}

/// A small rounded label ("Needs depth", "Active").
void chip(const Theme& theme, const MenuModel& model, const std::string& text, const ImVec4& fill,
          const ImVec4& ink) {
  ImGui::PushFont(model.semibold, theme.px(theme.font_small - 1.0f));
  const ImVec2 size = ImGui::CalcTextSize(text.c_str());
  const ImVec2 pad{theme.px(7.0f), theme.px(2.0f)};
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy({size.x + pad.x * 2, size.y + pad.y * 2});
  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(pos, {pos.x + size.x + pad.x * 2, pos.y + size.y + pad.y * 2}, theme.u32(fill), 999.0f);
  draw->AddText({pos.x + pad.x, pos.y + pad.y}, theme.u32(ink), text.c_str());
  ImGui::PopFont();
}

/// A small X that removes something. Placed at `pos`, `size` big; true when clicked.
bool close_button(const Theme& theme, const char* id, ImVec2 pos, ImVec2 size) {
  const ImVec2 saved = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(pos);
  const bool pressed = ImGui::InvisibleButton(id, size);
  const bool hot = ImGui::IsItemHovered();
  if (hot) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetTooltip("Remove");
  }
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const ImVec2 c{pos.x + size.x * 0.5f, pos.y + size.y * 0.5f};
  const float r = theme.px(11.0f);
  if (hot) draw->AddCircleFilled(c, r, theme.u32(theme.control));
  if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
    draw->AddCircle(c, r, theme.u32(theme.accent), 0, theme.px(1.5f));
  draw_icon(theme, draw, Icon::Close, c, theme.px(12.0f),
            theme.u32(hot ? theme.accent : with_alpha(theme.text_muted, 0.8f)));
  ImGui::SetCursorScreenPos(saved);
  return pressed;
}

/// A dropdown over `items`; `value` holds the chosen index as a float, like uniforms do.
bool combo_field(const Theme& theme, std::span<const std::string> items, float& value) {
  const int selected = static_cast<int>(value);
  const std::string preview =
      selected >= 0 && selected < static_cast<int>(items.size()) ? items[selected] : std::to_string(selected);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme.px(6.0f), theme.px(6.0f)});
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {theme.px(4.0f), theme.px(2.0f)});
  const bool open = ImGui::BeginCombo("##v", preview.c_str(), ImGuiComboFlags_HeightLarge);
  ImGui::PopStyleVar(2);
  bool changed = false;
  if (open) {
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
      if (ImGui::Selectable(items[i].c_str(), i == selected, 0, {0, theme.px(24.0f)})) {
        value = static_cast<float>(i);
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// A text-only accent button ("Reset", "Remove", "Load").
bool link_button(const Theme& theme, const MenuModel& model, const char* label, bool danger = false) {
  ImGui::PushFont(model.semibold, theme.px(theme.font_small));
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme.control);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme.accent_soft);
  ImGui::PushStyleColor(ImGuiCol_Text, danger ? theme.text_muted : theme.accent);
  const bool pressed = ImGui::Button(label);
  if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  ImGui::PopStyleColor(4);
  ImGui::PopFont();
  return pressed;
}

/// A filled accent button for the main action of a card.
bool primary_button(const Theme& theme, const MenuModel& model, const char* label, bool enabled = true) {
  ImGui::BeginDisabled(!enabled);
  ImGui::PushFont(model.semibold, theme.px(theme.font_body));
  ImGui::PushStyleColor(ImGuiCol_Button, theme.accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme.accent_hover);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme.accent_active);
  ImGui::PushStyleColor(ImGuiCol_Text, theme.on_accent);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {theme.px(14.0f), theme.px(6.0f)});
  const bool pressed = ImGui::Button(label);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(4);
  ImGui::PopFont();
  ImGui::EndDisabled();
  return pressed;
}

/// Title and one muted line at the top of a tab.
void tab_header(const Theme& theme, const MenuModel& model, const char* title, const std::string& subtitle) {
  text_colored(theme, theme.text, model.semibold, theme.font_body + 3.0f, title);
  text_colored(theme, theme.text_muted, model.regular, theme.font_small, subtitle);
  ImGui::Dummy({0, theme.px(theme.space_s)});
}

/// A text field with the menu's look. Sets model.typing while it has the keyboard.
bool text_field(const Theme& theme, MenuModel& model, const char* id, const char* hint, char* buffer,
                size_t size, float width) {
  ImGui::PushFont(model.regular, theme.px(theme.font_body));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {theme.px(10.0f), theme.px(7.0f)});
  ImGui::SetNextItemWidth(width);
  const bool entered = ImGui::InputTextWithHint(id, hint, buffer, size, ImGuiInputTextFlags_EnterReturnsTrue);
  if (ImGui::IsItemActive()) model.typing = true;
  ImGui::PopStyleVar();
  ImGui::PopFont();
  return entered;
}

// ---------------------------------------------------------------------------
// Effects tab

const fx::FileStatus* status_of(const MenuModel& model, const std::string& file) {
  if (!model.fx_status) return nullptr;
  for (const fx::FileStatus& f : model.fx_status->files) {
    if (f.name == file) return &f;
  }
  return nullptr;
}

std::string file_stem(const std::string& name) {
  const size_t slash = name.find_last_of('/');
  std::string stem = slash == std::string::npos ? name : name.substr(slash + 1);
  if (const size_t dot = stem.rfind('.'); dot != std::string::npos) stem.resize(dot);
  return stem;
}

std::string entry_label(const settings::FxEntry& entry, const fx::FileStatus* file) {
  if (file != nullptr && file->loaded) {
    std::vector<const fx::TechniqueInfo*> visible;
    for (const auto& t : file->techniques) {
      if (!entry.technique.empty() ? t.name == entry.technique : !t.hidden) visible.push_back(&t);
    }
    if (visible.size() == 1) return visible[0]->label;
  }
  return entry.technique.empty() ? file_stem(entry.file) : entry.technique;
}

/// The values the shader uses now: the user's, or the default.
std::vector<float> current_values(const MenuModel& model, const std::string& file,
                                  const fx::FileStatus& status, size_t index) {
  if (const auto f = model.values.find(file); f != model.values.end()) {
    if (const auto v = f->second.find(status.uniforms[index].name); v != f->second.end()) {
      std::vector<float> values = status.defaults[index];
      std::copy_n(v->second.begin(), std::min(v->second.size(), values.size()), values.begin());
      return values;
    }
  }
  return status.defaults[index];
}

void store_values(MenuModel& model, const std::string& file, const fx::FileStatus& status, size_t index,
                  std::vector<float> values) {
  auto& uniforms = model.values[file];
  if (values == status.defaults[index]) {
    uniforms.erase(status.uniforms[index].name);  // defaults are not written to the file
  } else {
    uniforms[status.uniforms[index].name] = std::move(values);
  }
  if (uniforms.empty()) model.values.erase(file);
  model.fx_changed = true;
}

/// One uniform: label (tooltip on hover), then the control the shader asked for.
void uniform_editor(const Theme& theme, MenuModel& model, const std::string& file,
                    const fx::FileStatus& status, size_t index) {
  const fx::UniformInfo& u = status.uniforms[index];
  std::vector<float> values = current_values(model, file, status, index);
  const int count = static_cast<int>(std::min<uint32_t>(u.count(), 4));
  ImGui::PushID(static_cast<int>(index));
  const bool integer = u.kind == fx::ValueKind::kInt || u.kind == fx::ValueKind::kUint;
  // A single slider shows its value beside the label, like Clarity, so the
  // grab never covers the number. Vectors (float2 and up) get drag fields
  // instead: side by side a slider's grab would sit on top of its number.
  const bool single_slider = count == 1 && u.ui == fx::UiType::kSlider && u.has_range &&
                             u.ui_min < u.ui_max && u.kind != fx::ValueKind::kBool && u.items.empty();
  const float row_left = ImGui::GetCursorPosX();
  const float row_width = ImGui::CalcItemWidth();
  text_colored(theme, theme.text, model.regular, theme.font_small,
               u.label + (u.units.empty() ? "" : " (" + u.units + ")"));
  if (!u.tooltip.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", u.tooltip.c_str());
  if (single_slider) {
    const std::string shown = integer ? std::format("{}", static_cast<int>(values[0]))
                                      : (u.ui_max - u.ui_min > 50.0f ? std::format("{:.1f}", values[0])
                                                                     : std::format("{:.3f}", values[0]));
    ImGui::PushFont(model.regular, theme.px(theme.font_small));
    const float w = ImGui::CalcTextSize(shown.c_str()).x;
    ImGui::SameLine(row_left + row_width - w);
    ImGui::PushStyleColor(ImGuiCol_Text, theme.text_muted);
    ImGui::TextUnformatted(shown.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  ImGui::SetNextItemWidth(-FLT_MIN);
  bool changed = false;
  if (u.cols > 1 || u.array_length > 1 || u.count() > 4) {
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 "Edit this one in the settings file");
  } else if (u.kind == fx::ValueKind::kBool || u.ui == fx::UiType::kCheckbox) {
    bool on = values[0] != 0.0f;
    if (ImGui::Checkbox("##v", &on)) {
      values[0] = on ? 1.0f : 0.0f;
      changed = true;
    }
  } else if ((u.ui == fx::UiType::kCombo || u.ui == fx::UiType::kList || u.ui == fx::UiType::kRadio) &&
             !u.items.empty()) {
    changed = combo_field(theme, u.items, values[0]);
  } else if (u.ui == fx::UiType::kColor && count >= 3) {
    const ImGuiColorEditFlags flags =
        ImGuiColorEditFlags_Float | ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_NoOptions;
    changed = count == 4 ? ImGui::ColorEdit4("##v", values.data(), flags)
                         : ImGui::ColorEdit3("##v", values.data(), flags);
  } else if (integer) {
    std::array<int, 4> ints{};
    for (int i = 0; i < count; ++i) ints[i] = static_cast<int>(values[i]);
    const int lo = static_cast<int>(u.ui_min);
    const int hi = static_cast<int>(u.ui_max);
    if (single_slider) {
      changed = ImGui::SliderScalarN("##v", ImGuiDataType_S32, ints.data(), count, &lo, &hi, "",
                                     ImGuiSliderFlags_AlwaysClamp);
    } else {
      const float speed = u.ui_step > 0.0f ? u.ui_step : 0.2f;
      changed = ImGui::DragScalarN("##v", ImGuiDataType_S32, ints.data(), count, speed,
                                   u.has_range ? &lo : nullptr, u.has_range ? &hi : nullptr, "%d",
                                   u.has_range ? ImGuiSliderFlags_AlwaysClamp : 0);
    }
    for (int i = 0; i < count; ++i) values[i] = static_cast<float>(ints[i]);
  } else {
    const float lo = u.ui_min;
    const float hi = u.ui_max;
    const char* format = (u.has_range && hi - lo > 50.0f) ? "%.1f" : "%.3f";
    if (single_slider) {
      changed = ImGui::SliderScalarN("##v", ImGuiDataType_Float, values.data(), count, &lo, &hi, "",
                                     ImGuiSliderFlags_AlwaysClamp);
    } else {
      const float speed =
          u.ui_step > 0.0f ? u.ui_step : (u.has_range && hi > lo ? (hi - lo) / 300.0f : 0.005f);
      changed = ImGui::DragScalarN("##v", ImGuiDataType_Float, values.data(), count, speed,
                                   u.has_range ? &lo : nullptr, u.has_range ? &hi : nullptr, format,
                                   u.has_range ? ImGuiSliderFlags_AlwaysClamp : 0);
    }
  }
  if (ImGui::IsItemActive() && ImGui::GetIO().WantTextInput) model.typing = true;
  if (changed) store_values(model, file, status, index, std::move(values));
  ImGui::PopID();
}

/// The expanded part of a chain row: the file's settings, grouped by category.
void effect_settings(const Theme& theme, MenuModel& model, const settings::FxEntry& entry,
                     const fx::FileStatus* file, float width) {
  ImGui::Indent(theme.px(26.0f));
  const float inner = width - theme.px(26.0f);
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
  if (file == nullptr || (!file->loaded && file->error.empty())) {
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 entry.enabled ? "Loading…" : "Turn it on to load its settings.");
  } else if (!file->error.empty()) {
    text_colored(theme, theme.accent_hover, model.regular, theme.font_small, file->error);
  } else {
    if (file->uses_depth) {
      text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                   "This shader reads the depth buffer, which PupShade doesn't provide yet; parts of it may "
                   "look flat.");
    }
    std::string category;
    bool any = false;
    for (size_t i = 0; i < file->uniforms.size(); ++i) {
      const fx::UniformInfo& u = file->uniforms[i];
      if (!u.editable()) continue;
      if (u.category != category) {
        category = u.category;
        if (!category.empty()) {
          ImGui::Dummy({0, theme.px(theme.space_xs)});
          text_colored(theme, theme.accent, model.semibold, theme.font_small, category);
        }
      }
      ImGui::PushItemWidth(inner);
      uniform_editor(theme, model, entry.file, *file, i);
      ImGui::PopItemWidth();
      any = true;
    }
    if (!any) text_colored(theme, theme.text_muted, model.regular, theme.font_small, "Nothing to adjust.");
  }
  ImGui::PopTextWrapPos();
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  ImGui::Unindent(theme.px(26.0f));
}

/// One effect in the chain: grip, name, tags, chevron, switch. Returns the
/// index to remove, if the user removed it.
bool chain_row(const Theme& theme, MenuModel& model, int index, float width) {
  settings::FxEntry& entry = model.chain[static_cast<size_t>(index)];
  const fx::FileStatus* file = status_of(model, entry.file);
  const bool expanded = model.expanded == index;
  ImGui::PushID(index);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const float h = theme.px(theme.row_height + 6.0f);
  const ImVec2 row_pos = ImGui::GetCursorScreenPos();

  // Grip: drag it onto another row to move this one there.
  const float grip_w = theme.px(18.0f);
  ImGui::InvisibleButton("##grip", {grip_w, h});
  const bool grip_hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
  if (grip_hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
    ImGui::SetDragDropPayload("PUP_FX_ROW", &index, sizeof(index));
    ImGui::EndDragDropSource();
  }
  draw_icon(theme, draw, Icon::Handle, {row_pos.x + grip_w * 0.5f, row_pos.y + h * 0.5f}, theme.px(14.0f),
            theme.u32(grip_hot ? theme.accent : with_alpha(theme.text_muted, 0.7f)));

  // Name area: click to expand.
  const float switch_w = theme.px(46.0f);
  ImGui::SameLine(0, theme.px(theme.space_xs));
  const ImVec2 name_pos = ImGui::GetCursorScreenPos();
  const float close_w = theme.px(28.0f);
  const float name_w = width - grip_w - switch_w - close_w - theme.px(theme.space_xs + theme.space_s);
  if (ImGui::InvisibleButton("##name", {name_w, h})) model.expanded = expanded ? -1 : index;
  const bool name_hot = ImGui::IsItemHovered();
  // The whole row takes a dropped row, so it doesn't matter where on it the
  // grip is let go. A line shows where the row will land.
  const ImRect row_rect{row_pos, {row_pos.x + width, row_pos.y + h}};
  if (ImGui::BeginDragDropTargetCustom(row_rect, ImGui::GetID("##row"))) {
    const ImGuiPayload* payload =
        ImGui::AcceptDragDropPayload("PUP_FX_ROW", ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
    const ImGuiPayload* hovering = ImGui::GetDragDropPayload();
    if (hovering != nullptr && hovering->IsDataType("PUP_FX_ROW")) {
      const int from = *static_cast<const int*>(hovering->Data);
      if (from != index) {
        const float y = from > index ? row_rect.Min.y : row_rect.Max.y;
        draw->AddLine({row_rect.Min.x, y}, {row_rect.Max.x, y}, theme.u32(theme.accent), theme.px(2.0f));
      }
    }
    if (payload != nullptr) {
      const int from = *static_cast<const int*>(payload->Data);
      if (from != index && from >= 0 && from < static_cast<int>(model.chain.size())) {
        settings::FxEntry moved = model.chain[static_cast<size_t>(from)];
        model.chain.erase(model.chain.begin() + from);
        model.chain.insert(model.chain.begin() + index, std::move(moved));
        model.expanded = -1;
        model.fx_changed = true;
        ImGui::EndDragDropTarget();
        ImGui::PopID();
        return false;  // the list changed under us; draw it again next frame
      }
    }
    ImGui::EndDragDropTarget();
  }
  if (name_hot) {
    draw->AddRectFilled({name_pos.x - theme.px(4.0f), name_pos.y + theme.px(2.0f)},
                        {name_pos.x + name_w, name_pos.y + h - theme.px(2.0f)}, theme.u32(theme.control),
                        theme.px(theme.radius_control));
  }
  const float t = animate(ImGui::GetID("##chev"), expanded ? 1.0f : 0.0f);
  draw_icon(theme, draw, Icon::Chevron, {name_pos.x + theme.px(8.0f), name_pos.y + h * 0.5f}, theme.px(12.0f),
            theme.u32(theme.text_muted), t);

  const std::string label = entry_label(entry, file);
  ImGui::PushFont(model.semibold, theme.px(theme.font_body));
  const ImVec4 ink = entry.enabled ? theme.text : theme.text_muted;
  const float text_x = name_pos.x + theme.px(22.0f);
  const float label_h = ImGui::GetFontSize();
  draw->AddText({text_x, name_pos.y + h * 0.5f - label_h + theme.px(1.0f)}, theme.u32(ink), label.c_str());
  const float label_w = ImGui::CalcTextSize(label.c_str()).x;
  ImGui::PopFont();
  ImGui::PushFont(model.regular, theme.px(theme.font_small - 1.0f));
  draw->AddText({text_x, name_pos.y + h * 0.5f + theme.px(1.0f)},
                theme.u32(with_alpha(theme.text_muted, 0.85f)), entry.file.c_str());
  ImGui::PopFont();

  // GPU cost at the right of the name area; pink when it is heavy.
  if (const auto cost = model.timings.per_effect.find(entry.file);
      entry.enabled && cost != model.timings.per_effect.end()) {
    const std::string text = std::format("{:.2f} ms", cost->second);
    ImGui::PushFont(model.regular, theme.px(theme.font_small));
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    draw->AddText({name_pos.x + name_w - size.x - theme.px(8.0f), name_pos.y + (h - size.y) * 0.5f},
                  theme.u32(cost->second >= 2.0f ? theme.accent_hover : theme.text_muted), text.c_str());
    ImGui::PopFont();
  }

  // Status tag after the name.
  std::string tag;
  ImVec4 tag_fill = theme.control;
  ImVec4 tag_ink = theme.text_muted;
  if (file != nullptr && !file->error.empty()) {
    tag = "Didn't load";
    tag_fill = theme.accent_soft;
    tag_ink = theme.accent_hover;
  } else if (entry.enabled && (file == nullptr || !file->loaded)) {
    tag = "Loading";
  } else if (file != nullptr && file->uses_depth && model.depth_width == 0) {
    tag = "No depth yet";  // see Settings > Depth
  }
  if (!tag.empty()) {
    const ImVec2 saved = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(
        {text_x + label_w + theme.px(8.0f), name_pos.y + h * 0.5f - label_h + theme.px(1.0f)});
    chip(theme, model, tag, tag_fill, tag_ink);
    ImGui::SetCursorScreenPos(saved);
  }

  ImGui::SetCursorScreenPos({row_pos.x + width - switch_w, row_pos.y + (h - theme.px(26.0f)) * 0.5f});
  bool enabled = entry.enabled;
  if (paw_switch(theme, "##on", &enabled)) {
    entry.enabled = enabled;
    model.fx_changed = true;
  }
  bool remove = false;
  const ImVec2 close_pos{row_pos.x + width - switch_w - theme.px(theme.space_s) - close_w, row_pos.y};
  if (close_button(theme, "##remove", close_pos, {close_w, h})) remove = true;
  ImGui::SetCursorScreenPos({row_pos.x, row_pos.y + h});
  ImGui::Dummy({0, 0});

  if (expanded) {
    effect_settings(theme, model, entry, file, width);
    if (file != nullptr && file->loaded && model.values.contains(entry.file)) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + theme.px(26.0f));
      if (link_button(theme, model, "Reset to defaults")) {
        model.values.erase(entry.file);
        model.fx_changed = true;
      }
    }
  }
  ImGui::PopID();
  return remove;
}

void chain_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##chain_card");
  const float width = card.inner_width();
  if (model.chain.empty()) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    text_colored(theme, theme.text, model.semibold, theme.font_body, "No shaders in your list yet");
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 "Pick one below. It loads in the background, and the game keeps running.");
    ImGui::PopTextWrapPos();
    return;
  }
  for (int i = 0; i < static_cast<int>(model.chain.size()); ++i) {
    if (i > 0) divider(theme, width);
    if (chain_row(theme, model, i, width)) {
      model.chain.erase(model.chain.begin() + i);
      model.expanded = -1;
      model.fx_changed = true;
      break;
    }
  }
  if (model.timings.total_ms > 0.0f && model.effects) {
    divider(theme, width);
    const std::string total =
        std::format("PupShade costs {:.2f} ms a frame on the GPU", model.timings.total_ms);
    ImGui::PushFont(model.regular, theme.px(theme.font_small));
    const float w = ImGui::CalcTextSize(total.c_str()).x;
    ImGui::PopFont();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + width - w);
    text_colored(theme, theme.text_muted, model.regular, theme.font_small, total);
  }
}

bool contains_text(const std::string& haystack, const char* needle) {
  if (needle[0] == '\0') return true;
  const std::string n(needle);
  return std::search(haystack.begin(), haystack.end(), n.begin(), n.end(), [](char a, char b) {
           return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
         }) != haystack.end();
}

/// One row of the Add shaders list: plus icon, name, muted detail. True when clicked.
bool add_row(const Theme& theme, const MenuModel& model, const std::string& title, const std::string& detail,
             float width) {
  ImGui::PushID(title.c_str());
  ImGui::PushID(detail.c_str());
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const float h = theme.px(theme.row_height);
  const bool pressed = ImGui::InvisibleButton("##add", {width, h});
  const bool hot = ImGui::IsItemHovered();
  ImDrawList* draw = ImGui::GetWindowDrawList();
  if (hot) {
    draw->AddRectFilled(pos, {pos.x + width, pos.y + h}, theme.u32(theme.control),
                        theme.px(theme.radius_control));
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  }
  if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) {
    draw->AddRect(pos, {pos.x + width, pos.y + h}, theme.u32(theme.accent), theme.px(theme.radius_control),
                  theme.px(1.5f));
  }
  draw_icon(theme, draw, Icon::Plus, {pos.x + theme.px(14.0f), pos.y + h * 0.5f}, theme.px(12.0f),
            theme.u32(hot ? theme.accent : theme.text_muted));
  ImGui::PushFont(model.regular, theme.px(theme.font_body));
  draw->AddText({pos.x + theme.px(30.0f), pos.y + (h - ImGui::GetFontSize()) * 0.5f}, theme.u32(theme.text),
                title.c_str());
  const float title_w = ImGui::CalcTextSize(title.c_str()).x;
  ImGui::PopFont();
  if (!detail.empty()) {
    ImGui::PushFont(model.regular, theme.px(theme.font_small));
    draw->AddText({pos.x + theme.px(38.0f) + title_w, pos.y + (h - ImGui::GetFontSize()) * 0.5f},
                  theme.u32(theme.text_muted), detail.c_str());
    ImGui::PopFont();
  }
  ImGui::PopID();
  ImGui::PopID();
  return pressed;
}

void add_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##add_card");
  const float width = card.inner_width();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Add shaders");
  if (model.catalog.empty()) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 "No shader files found. Put ReShade shader packs (the Shaders and Textures folders) in:");
    for (const std::string& dir : model.shader_dirs) {
      text_colored(theme, theme.text, model.regular, theme.font_small, "  " + dir);
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy({0, theme.px(theme.space_xs)});
    if (primary_button(theme, model, "Look again")) model.rescan_requested = true;
    if (!model.clarity) {
      ImGui::Dummy({0, theme.px(theme.space_xs)});
      if (add_row(theme, model, "Clarity", "Built in: sharpen + vibrance", width)) model.clarity = true;
    }
    return;
  }
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  text_field(theme, model, "##search", "Search shaders", model.search.data(), model.search.size(), width);
  ImGui::Dummy({0, theme.px(theme.space_xs)});

  int shown = 0;
  int hidden = 0;
  if (!model.clarity && contains_text("Clarity", model.search.data())) {
    ++shown;
    if (add_row(theme, model, "Clarity", "Built in: sharpen + vibrance", width)) model.clarity = true;
  }
  for (const std::string& name : model.catalog) {
    const bool listed = std::any_of(model.chain.begin(), model.chain.end(),
                                    [&](const settings::FxEntry& e) { return e.file == name; });
    if (listed || !contains_text(name, model.search.data())) continue;
    if (shown >= 40) {
      ++hidden;
      continue;
    }
    ++shown;
    const std::string stem = file_stem(name);
    if (add_row(theme, model, stem, name != stem + ".fx" ? name : std::string(), width)) {
      model.chain.push_back({name, "", true});
      model.fx_changed = true;
    }
  }
  if (shown == 0) {
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 model.search[0] ? "No shader matches that." : "Every shader is already in your list.");
  }
  if (hidden > 0) {
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 std::format("and {} more: search to narrow it down", hidden));
  }
}

void clarity_card(const Theme& theme, MenuModel& model) {
  if (!model.clarity) return;  // added from Add shaders, like any other effect
  Card card(theme, "##clarity_card");
  const float left = ImGui::GetCursorPosX();
  const ImVec2 top = ImGui::GetCursorScreenPos();
  const float close = theme.px(28.0f);
  if (close_button(theme, "##remove_clarity", {top.x + card.inner_width() - close, top.y - theme.px(4.0f)},
                   {close, close})) {
    model.clarity = false;
  }
  ImGui::SetCursorScreenPos(top);
  ImGui::BeginDisabled(!model.effects);
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Clarity");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               "Built in, always last: sharper detail, livelier muted colours");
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

void hud_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##hud_card");
  const float left = ImGui::GetCursorPosX();
  const float top = ImGui::GetCursorPosY();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Keep the HUD clean");
  ImGui::PushTextWrapPos(left + card.inner_width() - theme.px(60.0f));
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               "Draw boxes over health bars, maps and chat. Effects skip them, so text stays sharp.");
  ImGui::PopTextWrapPos();
  const float after_text = ImGui::GetCursorPosY();
  ImGui::SetCursorPos({left + card.inner_width() - theme.px(46.0f), top});
  paw_switch(theme, "##hud_enabled", &model.hud.enabled);
  ImGui::SetCursorPosY(std::max(after_text, top + theme.px(26.0f)));
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  if (primary_button(theme, model, model.hud.boxes.empty() ? "Draw boxes" : "Edit boxes")) {
    model.hud_editing = true;
    model.hud.enabled = true;
  }
  if (!model.hud.boxes.empty()) {
    ImGui::SameLine(0, theme.px(theme.space_s));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + theme.px(3.0f));
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 std::format("{} box{}", model.hud.boxes.size(), model.hud.boxes.size() == 1 ? "" : "es"));
  }
}

void effects_tab(const Theme& theme, MenuModel& model) {
  const bool loading = model.fx_status && model.fx_status->loading;
  tab_header(theme, model, "Effects",
             loading ? "Compiling shaders… the game keeps running meanwhile."
                     : "Drawn top to bottom. Drag the grip to reorder.");
  if (!model.fx_supported) {
    notice_banner(theme, model,
                  "This game runs on Vulkan 1.0, so ReShade shaders can't run here. Clarity still works.");
  }
  if (!model.effects) {
    notice_banner(
        theme, model,
        std::format("Effects are off. Press {} or flip the switch on the left.", model.effects_key));
  }
  chain_card(theme, model);
  clarity_card(theme, model);
  hud_card(theme, model);
  add_card(theme, model);
}

// ---------------------------------------------------------------------------
// Compare: a draggable line over the game; the shader draws the line itself,
// this adds the grip and the labels while the menu is open.

void compare_overlay(const Theme& theme, MenuModel& model) {
  const ImGuiIO& io = ImGui::GetIO();
  const ImVec2 display = io.DisplaySize;
  ImGui::SetNextWindowPos({0, 0});
  ImGui::SetNextWindowSize(display);
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                                      ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav |
                                      ImGuiWindowFlags_NoFocusOnAppearing;
  ImGui::Begin("##compare", nullptr, kFlags);
  const float x = model.compare_split * display.x;
  const ImVec2 grip{x, display.y * 0.5f};
  const float radius = theme.px(18.0f);
  const bool near = ImGui::IsWindowHovered() && std::abs(io.MousePos.x - x) <= radius;
  if (near && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) model.compare_dragging = true;
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) model.compare_dragging = false;
  if (model.compare_dragging) model.compare_split = std::clamp(io.MousePos.x / display.x, 0.02f, 0.98f);
  if (near || model.compare_dragging) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

  ImDrawList* draw = ImGui::GetWindowDrawList();
  const bool hot = near || model.compare_dragging;
  draw->AddCircleFilled({grip.x, grip.y + theme.px(2.0f)}, radius, theme.u32(with_alpha(theme.shadow, 0.5f)));
  draw->AddCircleFilled(grip, radius, theme.u32(hot ? theme.accent : theme.popup));
  draw->AddCircle(grip, radius, IM_COL32(255, 255, 255, 230), 0, theme.px(2.0f));
  const ImU32 ink = hot ? theme.u32(theme.on_accent) : theme.u32(theme.text);
  draw_icon(theme, draw, Icon::Chevron, {grip.x - theme.px(6.5f), grip.y}, theme.px(15.0f), ink, 2.0f);
  draw_icon(theme, draw, Icon::Chevron, {grip.x + theme.px(6.5f), grip.y}, theme.px(15.0f), ink);

  // Which side is which, near the bottom so the menu window never covers them.
  ImGui::PushFont(model.semibold, theme.px(theme.font_small));
  const float label_y = display.y - theme.px(56.0f);
  const float gap = theme.px(12.0f);
  const ImVec2 pad{theme.px(10.0f), theme.px(4.0f)};
  for (const bool right : {false, true}) {
    const char* text = right ? "Effects" : "Original";
    const ImVec2 size = ImGui::CalcTextSize(text);
    const float w = size.x + pad.x * 2;
    const float left = right ? x + gap : x - gap - w;
    draw->AddRectFilled({left, label_y}, {left + w, label_y + size.y + pad.y * 2},
                        theme.u32(right ? theme.accent : theme.popup), 999.0f);
    draw->AddText({left + pad.x, label_y + pad.y}, right ? theme.u32(theme.on_accent) : theme.u32(theme.text),
                  text);
  }
  ImGui::PopFont();
  ImGui::End();
}

// ---------------------------------------------------------------------------
// HUD box editor: full screen, over the game, instead of the menu window.

/// Where the mouse is over a box (screen pixels in, which part out).
enum class BoxPart : uint8_t { None, Inside, Corner, Close };

struct BoxHit {
  BoxPart part = BoxPart::None;
  int box = -1;
  bool left = false;
  bool top = false;
};

ImVec2 to_screen(const settings::HudBox& b, bool right, bool bottom, ImVec2 display) {
  return {(right ? b.right : b.left) * display.x, (bottom ? b.bottom : b.top) * display.y};
}

ImVec2 close_centre(const Theme& theme, const settings::HudBox& b, ImVec2 display) {
  const ImVec2 corner = to_screen(b, true, true, display);
  const ImVec2 origin = to_screen(b, false, false, display);
  // Inside the top-right corner, clear of the corner handle.
  return {std::max(origin.x + theme.px(12.0f), corner.x - theme.px(26.0f)), origin.y + theme.px(14.0f)};
}

BoxHit hit_test(const Theme& theme, const MenuModel& model, ImVec2 mouse, ImVec2 display) {
  const float grab = theme.px(10.0f);
  for (int i = static_cast<int>(model.hud.boxes.size()) - 1; i >= 0; --i) {
    const settings::HudBox& b = model.hud.boxes[static_cast<size_t>(i)];
    const ImVec2 c = close_centre(theme, b, display);
    if (std::hypot(mouse.x - c.x, mouse.y - c.y) <= theme.px(11.0f)) return {BoxPart::Close, i};
    for (const bool left : {true, false}) {
      for (const bool top : {true, false}) {
        const ImVec2 p = to_screen(b, !left, !top, display);
        if (std::abs(mouse.x - p.x) <= grab && std::abs(mouse.y - p.y) <= grab) {
          return {BoxPart::Corner, i, left, top};
        }
      }
    }
    const ImVec2 a = to_screen(b, false, false, display);
    const ImVec2 z = to_screen(b, true, true, display);
    if (mouse.x >= a.x && mouse.x < z.x && mouse.y >= a.y && mouse.y < z.y) return {BoxPart::Inside, i};
  }
  return {};
}

void drag_box(MenuModel& model, ImVec2 mouse01) {
  MenuModel::HudDrag& drag = model.hud_drag;
  if (drag.box < 0 || drag.box >= static_cast<int>(model.hud.boxes.size())) return;
  settings::HudBox& b = model.hud.boxes[static_cast<size_t>(drag.box)];
  const settings::HudBox& o = drag.original;
  if (drag.mode == MenuModel::HudDrag::Mode::Move) {
    // The whole box follows the mouse, stopping at the screen's edges.
    const float w = o.right - o.left;
    const float h = o.bottom - o.top;
    const float x = std::clamp(o.left + mouse01.x - drag.start.x, 0.0f, 1.0f - w);
    const float y = std::clamp(o.top + mouse01.y - drag.start.y, 0.0f, 1.0f - h);
    b = {x, y, x + w, y + h};
  } else {
    b = o;
    (drag.left ? b.left : b.right) = std::clamp(mouse01.x, 0.0f, 1.0f);
    (drag.top ? b.top : b.bottom) = std::clamp(mouse01.y, 0.0f, 1.0f);
  }
}

void finish_drag(MenuModel& model, ImVec2 display) {
  MenuModel::HudDrag& drag = model.hud_drag;
  if (drag.box >= 0 && drag.box < static_cast<int>(model.hud.boxes.size())) {
    settings::HudBox& b = model.hud.boxes[static_cast<size_t>(drag.box)];
    // A click without a drag (or a sliver) makes no box.
    const bool tiny =
        (std::abs(b.right - b.left) * display.x < 6.0f || std::abs(b.bottom - b.top) * display.y < 6.0f);
    if (tiny || !settings::normalize(b)) model.hud.boxes.erase(model.hud.boxes.begin() + drag.box);
  }
  drag = {};
}

void draw_box(const Theme& theme, ImDrawList* draw, const settings::HudBox& b, int index, ImVec2 display,
              const BoxHit& hot, bool active) {
  const ImVec2 a = to_screen(b, false, false, display);
  const ImVec2 z = to_screen(b, true, true, display);
  const bool hovered = hot.box == index || active;
  draw->AddRectFilled(a, z, theme.u32(with_alpha(theme.accent, hovered ? 0.24f : 0.16f)), theme.px(6.0f));
  draw->AddRect(a, z, theme.u32(theme.accent), theme.px(6.0f), theme.px(hovered ? 2.5f : 2.0f));
  // Number tag in the top-left corner.
  const std::string label = std::to_string(index + 1);
  const ImVec2 tag{a.x + theme.px(6.0f), a.y + theme.px(6.0f)};
  const float tag_size = theme.px(20.0f);
  draw->AddRectFilled(tag, {tag.x + tag_size, tag.y + tag_size}, theme.u32(theme.accent), theme.px(5.0f));
  const ImVec2 text = ImGui::CalcTextSize(label.c_str());
  draw->AddText({tag.x + (tag_size - text.x) * 0.5f, tag.y + (tag_size - text.y) * 0.5f},
                theme.u32(theme.on_accent), label.c_str());
  // Corner handles: white dots with a pink ring.
  for (const bool right : {false, true}) {
    for (const bool bottom : {false, true}) {
      const ImVec2 p = to_screen(b, right, bottom, display);
      const bool grabbed =
          hot.part == BoxPart::Corner && hot.box == index && hot.left == !right && hot.top == !bottom;
      const float r = theme.px(grabbed ? 7.0f : 5.0f);
      draw->AddCircleFilled(p, r, IM_COL32(255, 255, 255, 255));
      draw->AddCircle(p, r, theme.u32(theme.accent_active), 0, theme.px(2.0f));
    }
  }
  // Remove button.
  const ImVec2 c = close_centre(theme, b, display);
  const bool close_hot = hot.part == BoxPart::Close && hot.box == index;
  draw->AddCircleFilled(c, theme.px(11.0f), theme.u32(close_hot ? theme.accent : theme.popup));
  draw_icon(theme, draw, Icon::Close, c, theme.px(10.0f),
            close_hot ? theme.u32(theme.on_accent) : theme.u32(theme.text));
}

void hud_toolbar(const Theme& theme, MenuModel& model, ImVec2 display) {
  const float pad = theme.px(theme.space_m);
  ImGui::SetNextWindowPos({display.x * 0.5f, theme.px(28.0f)}, ImGuiCond_Always, {0.5f, 0.0f});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad + theme.px(4.0f), pad});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.px(theme.radius_window));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, theme.popup);
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove;
  if (ImGui::Begin("##hud_toolbar", nullptr, kFlags)) {
    const size_t count = model.hud.boxes.size();
    const bool full = count >= settings::kMaxHudBoxes;
    ImGui::BeginGroup();
    text_colored(theme, theme.text, model.semibold, theme.font_body, "Keep the HUD clean");
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 full ? std::format("All {} boxes used. Drag one to move it, a corner to resize.", count)
                      : "Drag over a HUD part to box it. Drag a box to move it, a corner to resize.");
    ImGui::EndGroup();
    ImGui::SameLine(0, theme.px(theme.space_l) * 2.0f);
    const float y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + theme.px(8.0f));
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 std::format("{} / {}", count, settings::kMaxHudBoxes));
    ImGui::SameLine(0, theme.px(theme.space_m));
    ImGui::SetCursorPosY(y + theme.px(4.0f));
    ImGui::BeginDisabled(count == 0);
    if (link_button(theme, model, "Clear all", true)) model.hud.boxes.clear();
    ImGui::EndDisabled();
    ImGui::SameLine(0, theme.px(theme.space_s));
    ImGui::SetCursorPosY(y + theme.px(1.0f));
    if (primary_button(theme, model, "Done")) {
      model.hud_editing = false;
      model.hud_drag = {};
    }
  }
  ImGui::End();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar(2);
}

void hud_editor(const Theme& theme, MenuModel& model) {
  const ImGuiIO& io = ImGui::GetIO();
  const ImVec2 display = io.DisplaySize;
  ImGui::SetNextWindowPos({0, 0});
  ImGui::SetNextWindowSize(display);
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                                      ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav;
  ImGui::Begin("##hud_editor", nullptr, kFlags);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  // A faint veil says "editing", without hiding how the effects look.
  draw->AddRectFilled({0, 0}, display, theme.u32(with_alpha(theme.shadow, 0.12f)));

  const ImVec2 mouse = io.MousePos;
  const ImVec2 mouse01{mouse.x / std::max(display.x, 1.0f), mouse.y / std::max(display.y, 1.0f)};
  const bool over_editor = ImGui::IsWindowHovered();
  MenuModel::HudDrag& drag = model.hud_drag;
  const BoxHit hot = over_editor && drag.mode == MenuModel::HudDrag::Mode::None
                         ? hit_test(theme, model, mouse, display)
                         : BoxHit{};

  if (over_editor && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    if (hot.part == BoxPart::Close) {
      model.hud.boxes.erase(model.hud.boxes.begin() + hot.box);
    } else if (hot.part == BoxPart::Corner || hot.part == BoxPart::Inside) {
      drag = {hot.part == BoxPart::Corner ? MenuModel::HudDrag::Mode::Resize : MenuModel::HudDrag::Mode::Move,
              hot.box,
              hot.left,
              hot.top,
              mouse01,
              model.hud.boxes[static_cast<size_t>(hot.box)]};
    } else if (model.hud.boxes.size() < settings::kMaxHudBoxes) {
      // A new box grows from the click towards the mouse.
      model.hud.boxes.push_back({mouse01.x, mouse01.y, mouse01.x, mouse01.y});
      drag = {MenuModel::HudDrag::Mode::Resize,
              static_cast<int>(model.hud.boxes.size()) - 1,
              false,
              false,
              mouse01,
              model.hud.boxes.back()};
    }
  }
  if (drag.mode != MenuModel::HudDrag::Mode::None) {
    drag_box(model, mouse01);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) finish_drag(model, display);
  }

  for (int i = 0; i < static_cast<int>(model.hud.boxes.size()); ++i) {
    settings::HudBox shown = model.hud.boxes[static_cast<size_t>(i)];
    settings::normalize(shown);  // drawn the right way round while a corner crosses over
    draw_box(theme, draw, shown, i, display, hot, drag.box == i);
  }

  const bool dragging = drag.mode != MenuModel::HudDrag::Mode::None;
  if (hot.part == BoxPart::Close) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  } else if (hot.part == BoxPart::Inside || (dragging && drag.mode == MenuModel::HudDrag::Mode::Move)) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  } else if (hot.part == BoxPart::Corner || dragging) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  }
  ImGui::End();
  hud_toolbar(theme, model, display);
}

// ---------------------------------------------------------------------------
// Create tab: the shader maker

/// One parameter of a block: label and value on a line, the control below.
bool maker_param(const Theme& theme, MenuModel& model, const maker::ParamDef& param,
                 std::vector<float>& value) {
  ImGui::PushID(param.key);
  const float left = ImGui::GetCursorPosX();
  const float width = ImGui::GetContentRegionAvail().x;
  bool changed = false;
  if (param.kind == maker::ParamKind::Colour) {
    const float y = ImGui::GetCursorPosY();
    text_colored(theme, theme.text, model.regular, theme.font_small, param.label);
    ImGui::SameLine(left + width - theme.px(40.0f));
    ImGui::SetCursorPosY(y - theme.px(2.0f));
    changed = ImGui::ColorEdit3("##c", value.data(),
                                ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel |
                                    ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoOptions);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  } else if (param.kind == maker::ParamKind::Choice) {
    text_colored(theme, theme.text, model.regular, theme.font_small, param.label);
    std::vector<std::string> items;
    for (std::string_view rest = param.items != nullptr ? param.items : ""; !rest.empty();) {
      const size_t bar = rest.find('|');
      items.emplace_back(rest.substr(0, bar));
      rest = bar == std::string_view::npos ? std::string_view() : rest.substr(bar + 1);
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    changed = combo_field(theme, items, value[0]);
  } else {
    text_colored(theme, theme.text, model.regular, theme.font_small, param.label);
    const std::string shown = param.step >= 1.0f
                                  ? std::format("{:.0f}", value[0])
                                  : (param.max - param.min > 10.0f ? std::format("{:.1f}", value[0])
                                                                   : std::format("{:.2f}", value[0]));
    ImGui::PushFont(model.regular, theme.px(theme.font_small));
    ImGui::SameLine(left + width - ImGui::CalcTextSize(shown.c_str()).x);
    ImGui::PushStyleColor(ImGuiCol_Text, theme.text_muted);
    ImGui::TextUnformatted(shown.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::SetNextItemWidth(-FLT_MIN);
    changed = ImGui::SliderFloat("##v", &value[0], param.min, param.max, "",
                                 ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    if (changed && param.step > 0.0f) value[0] = std::round(value[0] / param.step) * param.step;
  }
  ImGui::PopID();
  return changed;
}

/// A block in the stack: grip, name, switch, X; expands to its parameters.
/// Returns true when the block should be removed.
bool maker_row(const Theme& theme, MenuModel& model, int index, float width) {
  maker::Block& block = model.recipe.blocks[static_cast<size_t>(index)];
  const maker::BlockDef* def = maker::find_block(block.type);
  if (def == nullptr) return true;
  const bool expanded = model.maker_expanded == index;
  ImGui::PushID(static_cast<int>(block.id));
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const float h = theme.px(theme.row_height + 6.0f);
  const ImVec2 row_pos = ImGui::GetCursorScreenPos();

  const float grip_w = theme.px(18.0f);
  ImGui::InvisibleButton("##grip", {grip_w, h});
  const bool grip_hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
  if (grip_hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
    ImGui::SetDragDropPayload("PUP_MAKER_ROW", &index, sizeof(index));
    ImGui::EndDragDropSource();
  }
  draw_icon(theme, draw, Icon::Handle, {row_pos.x + grip_w * 0.5f, row_pos.y + h * 0.5f}, theme.px(14.0f),
            theme.u32(grip_hot ? theme.accent : with_alpha(theme.text_muted, 0.7f)));

  const float switch_w = theme.px(46.0f);
  const float close_w = theme.px(28.0f);
  ImGui::SameLine(0, theme.px(theme.space_xs));
  const ImVec2 name_pos = ImGui::GetCursorScreenPos();
  const float name_w = width - grip_w - switch_w - close_w - theme.px(theme.space_xs + theme.space_s);
  if (ImGui::InvisibleButton("##name", {name_w, h})) model.maker_expanded = expanded ? -1 : index;
  const bool name_hot = ImGui::IsItemHovered();
  const ImRect row_rect{row_pos, {row_pos.x + width, row_pos.y + h}};
  if (ImGui::BeginDragDropTargetCustom(row_rect, ImGui::GetID("##row"))) {
    const ImGuiPayload* hovering = ImGui::GetDragDropPayload();
    if (hovering != nullptr && hovering->IsDataType("PUP_MAKER_ROW")) {
      const int from = *static_cast<const int*>(hovering->Data);
      if (from != index) {
        const float y = from > index ? row_rect.Min.y : row_rect.Max.y;
        draw->AddLine({row_rect.Min.x, y}, {row_rect.Max.x, y}, theme.u32(theme.accent), theme.px(2.0f));
      }
    }
    if (const ImGuiPayload* payload =
            ImGui::AcceptDragDropPayload("PUP_MAKER_ROW", ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
      const int from = *static_cast<const int*>(payload->Data);
      if (from != index && from >= 0 && from < static_cast<int>(model.recipe.blocks.size())) {
        maker::Block moved = model.recipe.blocks[static_cast<size_t>(from)];
        model.recipe.blocks.erase(model.recipe.blocks.begin() + from);
        model.recipe.blocks.insert(model.recipe.blocks.begin() + index, std::move(moved));
        model.maker_expanded = -1;
        model.maker_structure_changed = true;
        ImGui::EndDragDropTarget();
        ImGui::PopID();
        return false;  // the list changed under us
      }
    }
    ImGui::EndDragDropTarget();
  }
  if (name_hot) {
    draw->AddRectFilled({name_pos.x - theme.px(4.0f), name_pos.y + theme.px(2.0f)},
                        {name_pos.x + name_w, name_pos.y + h - theme.px(2.0f)}, theme.u32(theme.control),
                        theme.px(theme.radius_control));
  }
  const float t = animate(ImGui::GetID("##chev"), expanded ? 1.0f : 0.0f);
  draw_icon(theme, draw, Icon::Chevron, {name_pos.x + theme.px(8.0f), name_pos.y + h * 0.5f}, theme.px(12.0f),
            theme.u32(theme.text_muted), t);
  const float text_x = name_pos.x + theme.px(22.0f);
  ImGui::PushFont(model.semibold, theme.px(theme.font_body));
  const float label_h = ImGui::GetFontSize();
  draw->AddText({text_x, name_pos.y + h * 0.5f - label_h + theme.px(1.0f)},
                theme.u32(block.enabled ? theme.text : theme.text_muted), def->name);
  ImGui::PopFont();
  ImGui::PushFont(model.regular, theme.px(theme.font_small - 1.0f));
  draw->PushClipRect(name_pos, {name_pos.x + name_w - theme.px(4.0f), name_pos.y + h}, true);
  draw->AddText({text_x, name_pos.y + h * 0.5f + theme.px(1.0f)},
                theme.u32(with_alpha(theme.text_muted, 0.85f)), def->description);
  draw->PopClipRect();
  ImGui::PopFont();

  ImGui::SameLine(0, theme.px(theme.space_xs));
  const ImVec2 close_pos = ImGui::GetCursorScreenPos();
  const bool remove =
      close_button(theme, "##remove", {close_pos.x, close_pos.y + (h - close_w) * 0.5f}, {close_w, close_w});
  ImGui::Dummy({close_w, h});
  ImGui::SameLine(0, theme.px(theme.space_s));
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (h - theme.px(26.0f)) * 0.5f);
  if (paw_switch(theme, "##on", &block.enabled)) model.maker_structure_changed = true;

  if (expanded) {
    ImGui::Indent(grip_w + theme.px(theme.space_s));
    ImGui::PushItemWidth(-FLT_MIN);
    for (size_t p = 0; p < def->params.size() && p < block.values.size(); ++p) {
      if (maker_param(theme, model, def->params[p], block.values[p])) model.maker_values_changed = true;
      ImGui::Dummy({0, theme.px(2.0f)});
    }
    ImGui::PopItemWidth();
    ImGui::Unindent(grip_w + theme.px(theme.space_s));
    ImGui::Dummy({0, theme.px(theme.space_xs)});
  }
  ImGui::PopID();
  return remove;
}

void maker_add_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##maker_add");
  const float width = card.inner_width();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Add a block");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               "Blocks run top to bottom. Click one to add it to the end.");
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  struct Group {
    maker::BlockKind kind;
    const char* title;
  };
  constexpr Group kGroups[] = {{maker::BlockKind::Colour, "Colour and light"},
                               {maker::BlockKind::Sample, "Detail and lens"},
                               {maker::BlockKind::Depth, "Depth (needs the game's depth buffer)"}};
  const float gap = theme.px(theme.space_s);
  const float tile_w = (width - gap) * 0.5f;
  const float tile_h = theme.px(48.0f);
  for (const Group& group : kGroups) {
    ImGui::Dummy({0, theme.px(2.0f)});
    text_colored(theme, theme.text_muted, model.semibold, theme.font_small, group.title);
    int column = 0;
    const float left = ImGui::GetCursorPosX();
    for (const maker::BlockDef& def : maker::blocks()) {
      if (def.kind != group.kind || !maker::fits_list(def)) continue;
      if (column == 1) ImGui::SameLine(left + tile_w + gap);
      const ImVec2 pos = ImGui::GetCursorScreenPos();
      ImGui::PushID(def.type);
      if (ImGui::InvisibleButton("##tile", {tile_w, tile_h})) {
        if (std::optional<maker::Block> block = maker::make_block(model.recipe, def.type)) {
          model.recipe.blocks.push_back(std::move(*block));
          model.maker_expanded = static_cast<int>(model.recipe.blocks.size()) - 1;
          model.maker_structure_changed = true;
        }
      }
      const bool hot = ImGui::IsItemHovered();
      if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      ImDrawList* draw = ImGui::GetWindowDrawList();
      draw->AddRectFilled(pos, {pos.x + tile_w, pos.y + tile_h},
                          theme.u32(hot ? theme.control_hover : theme.control),
                          theme.px(theme.radius_control));
      if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) {
        draw->AddRect(pos, {pos.x + tile_w, pos.y + tile_h}, theme.u32(theme.accent),
                      theme.px(theme.radius_control), theme.px(1.5f));
      }
      draw_icon(theme, draw, Icon::Plus, {pos.x + theme.px(16.0f), pos.y + tile_h * 0.5f}, theme.px(12.0f),
                theme.u32(hot ? theme.accent : theme.text_muted));
      const float text_x = pos.x + theme.px(30.0f);
      ImGui::PushFont(model.semibold, theme.px(theme.font_small + 1.0f));
      draw->AddText({text_x, pos.y + theme.px(7.0f)}, theme.u32(theme.text), def.name);
      ImGui::PopFont();
      ImGui::PushFont(model.regular, theme.px(theme.font_small - 1.0f));
      draw->PushClipRect(pos, {pos.x + tile_w - theme.px(6.0f), pos.y + tile_h}, true);
      draw->AddText({text_x, pos.y + theme.px(26.0f)}, theme.u32(theme.text_muted), def.description);
      draw->PopClipRect();
      ImGui::PopFont();
      if (hot) ImGui::SetTooltip("%s", def.description);
      ImGui::PopID();
      column = 1 - column;
    }
    ImGui::Dummy({0, theme.px(theme.space_xs)});
  }
}

// ---------------------------------------------------------------------------
// Node editor: the made shader as a graph, full screen over the live game.

constexpr float kNodeWidth = 184.0f;
constexpr float kNodeHeader = 34.0f;
constexpr float kNodeRow = 24.0f;
constexpr float kPortRadius = 6.0f;
constexpr float kNodePanelWidth = 300.0f;

const char* node_title(const maker::Block& node) {
  if (node.type == maker::kGameType) return "Game";
  if (node.type == maker::kOutputType) return "Screen";
  const maker::BlockDef* def = maker::find_block(node.type);
  return def != nullptr ? def->name : node.type.c_str();
}

std::vector<const char*> node_input_names(const maker::Block& node) {
  if (node.type == maker::kOutputType) return {"Picture"};
  std::vector<const char*> names;
  if (const maker::BlockDef* def = maker::find_block(node.type)) {
    for (const maker::Port& port : def->inputs) names.push_back(port.name);
  }
  return names;
}

maker::Block* find_node(maker::Recipe& graph, int64_t id) {
  for (maker::Block& block : graph.blocks) {
    if (block.id == id) return &block;
  }
  return nullptr;
}

/// Where the editor draws a node, in screen pixels.
struct NodeBox {
  ImVec2 min;
  ImVec2 max;
};

NodeBox node_box(const Theme& theme, const MenuModel& model, const maker::Block& node) {
  const size_t rows = maker::input_kinds(node).size();
  const ImVec2 min{model.nodes.pan.x + theme.px(node.pos[0]), model.nodes.pan.y + theme.px(node.pos[1])};
  const float height = kNodeHeader + static_cast<float>(rows) * kNodeRow + (rows > 0 ? 8.0f : 6.0f);
  return {min, {min.x + theme.px(kNodeWidth), min.y + theme.px(height)}};
}

ImVec2 input_port(const Theme& theme, const NodeBox& box, size_t port) {
  return {box.min.x, box.min.y + theme.px(kNodeHeader + kNodeRow * (static_cast<float>(port) + 0.5f))};
}

ImVec2 output_port(const Theme& theme, const NodeBox& box) {
  return {box.max.x, box.min.y + theme.px(kNodeHeader * 0.5f)};
}

ImVec4 port_colour(const Theme& theme, maker::PortKind kind) {
  return kind == maker::PortKind::Picture ? theme.accent : theme.text_muted;
}

struct NodeHit {
  enum class Part : uint8_t { None, Body, Close, Input, Output };
  Part part = Part::None;
  uint32_t node = 0;
  size_t port = 0;
};

/// What is under the mouse: ports win over bodies, nodes drawn on top win.
NodeHit node_hit(const Theme& theme, const MenuModel& model, ImVec2 mouse) {
  const float reach = theme.px(kPortRadius + 5.0f);
  const auto near = [&](ImVec2 p) {
    return (mouse.x - p.x) * (mouse.x - p.x) + (mouse.y - p.y) * (mouse.y - p.y) <= reach * reach;
  };
  const std::vector<maker::Block>& blocks = model.recipe.blocks;
  // Hit order is draw order reversed: the selected node is drawn last.
  std::vector<const maker::Block*> order;
  for (const maker::Block& b : blocks) {
    if (b.id != model.nodes.selected) order.push_back(&b);
  }
  for (const maker::Block& b : blocks) {
    if (b.id == model.nodes.selected) order.push_back(&b);
  }
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    const maker::Block& node = **it;
    const NodeBox box = node_box(theme, model, node);
    for (size_t p = 0; p < maker::input_kinds(node).size(); ++p) {
      if (near(input_port(theme, box, p))) return {NodeHit::Part::Input, node.id, p};
    }
    if (maker::output_kind(node) && near(output_port(theme, box))) return {NodeHit::Part::Output, node.id, 0};
    if (mouse.x < box.min.x || mouse.y < box.min.y || mouse.x > box.max.x || mouse.y > box.max.y) continue;
    const bool close = !maker::is_io(node.type) && mouse.y < box.min.y + theme.px(kNodeHeader) &&
                       mouse.x > box.max.x - theme.px(30.0f);
    return {close ? NodeHit::Part::Close : NodeHit::Part::Body, node.id, 0};
  }
  return {};
}

void draw_wire(ImDrawList* draw, ImVec2 from, ImVec2 to, ImU32 colour, float thickness) {
  const float bend = std::max(std::abs(to.x - from.x) * 0.5f, 40.0f);
  draw->AddBezierCubic(from, {from.x + bend, from.y}, {to.x - bend, to.y}, to, colour, thickness);
}

/// Removes a node. Whatever it fed now reads the node's own first input of the
/// same kind, so deleting a block from the middle of a chain keeps the chain.
void delete_node(MenuModel& model, uint32_t id) {
  maker::Recipe& graph = model.recipe;
  const maker::Block* node = find_node(graph, id);
  if (node == nullptr || maker::is_io(node->type)) return;
  int32_t bridge = maker::kUnlinked;
  const std::optional<maker::PortKind> out = maker::output_kind(*node);
  const std::vector<maker::PortKind> kinds = maker::input_kinds(*node);
  for (size_t p = 0; p < kinds.size() && p < node->inputs.size(); ++p) {
    if (kinds[p] == out) {
      bridge = node->inputs[p];
      break;
    }
  }
  std::erase_if(graph.blocks, [&](const maker::Block& b) { return b.id == id; });
  for (maker::Block& b : graph.blocks) {
    for (int32_t& input : b.inputs) {
      if (input == static_cast<int32_t>(id)) input = bridge;
    }
  }
  if (model.nodes.selected == id) model.nodes.selected = -1;
  model.maker_structure_changed = true;
}

/// Adds a node. With a node selected, the new one follows it: a picture block
/// is spliced in after it (the pictures it fed now come from the new node), a
/// mask reads it. A Mix spliced in starts as "before over after": Base is the
/// selected node's own input and Top the selected node, so nothing changes until
/// a mask is wired in.
void add_node(const Theme& theme, MenuModel& model, const maker::BlockDef& def, ImVec2 display) {
  maker::Recipe& graph = model.recipe;
  std::optional<maker::Block> block = maker::make_block(graph, def.type);
  if (!block) return;
  const float s = std::max(theme.px(1.0f), 0.01f);
  block->pos = {(display.x * 0.4f - model.nodes.pan.x) / s, (display.y * 0.5f - model.nodes.pan.y) / s};
  maker::Block* selected = find_node(graph, model.nodes.selected);
  if (selected == nullptr) {
    // Nothing selected: follow the end of the line, the node the screen shows.
    for (const maker::Block& b : graph.blocks) {
      if (b.type != maker::kOutputType) continue;
      selected = b.inputs.empty() ? nullptr : find_node(graph, b.inputs[0]);
      if (selected == nullptr) {
        for (maker::Block& game : graph.blocks) {
          if (game.type == maker::kGameType) selected = &game;
        }
      }
    }
  }
  const std::optional<maker::PortKind> selected_out =
      selected != nullptr ? maker::output_kind(*selected) : std::nullopt;
  if (selected_out && !def.inputs.empty() && def.inputs[0].kind == *selected_out) {
    const uint32_t from = selected->id;
    const std::array<float, 2> at = selected->pos;
    const int32_t before = selected->inputs.empty() ? maker::kUnlinked : selected->inputs[0];
    if (def.output == *selected_out) {
      for (maker::Block& b : graph.blocks) {
        // Only the picture line moves over; masks reading the selected node keep reading it.
        const bool on_line = b.type == maker::kOutputType || maker::output_kind(b) == def.output;
        const std::vector<maker::PortKind> kinds = maker::input_kinds(b);
        for (size_t p = 0; on_line && p < b.inputs.size() && p < kinds.size(); ++p) {
          if (b.inputs[p] == static_cast<int32_t>(from) && kinds[p] == def.output) {
            b.inputs[p] = static_cast<int32_t>(block->id);
          }
        }
        if (b.pos[0] > at[0] && std::abs(b.pos[1] - at[1]) < 60.0f) b.pos[0] += 230.0f;  // make room
      }
      block->pos = {at[0] + 230.0f, at[1]};
    } else {
      block->pos = {at[0] + 115.0f, at[1] + 150.0f};
    }
    block->inputs[0] = static_cast<int32_t>(from);
    if (def.type == std::string_view("mix")) {
      block->inputs[0] = maker::is_io(selected->type) ? maker::kUnlinked : before;
      block->inputs[1] = static_cast<int32_t>(from);
    }
  } else if (selected != nullptr) {
    block->pos = {selected->pos[0], selected->pos[1] + 150.0f};  // nothing to wire: park it below
  }
  model.nodes.selected = block->id;
  graph.blocks.push_back(std::move(*block));
  model.maker_structure_changed = true;
}

/// Pans so every node sits in the middle of the free space left of the side panel.
void fit_nodes(const Theme& theme, MenuModel& model, ImVec2 display) {
  if (model.recipe.blocks.empty()) return;
  ImVec2 lo{FLT_MAX, FLT_MAX};
  ImVec2 hi{-FLT_MAX, -FLT_MAX};
  model.nodes.pan = {0, 0};
  for (const maker::Block& node : model.recipe.blocks) {
    const NodeBox box = node_box(theme, model, node);
    lo = {std::min(lo.x, box.min.x), std::min(lo.y, box.min.y)};
    hi = {std::max(hi.x, box.max.x), std::max(hi.y, box.max.y)};
  }
  const float free_width = display.x - theme.px(kNodePanelWidth + 48.0f);
  model.nodes.pan = {free_width * 0.5f - (lo.x + hi.x) * 0.5f, display.y * 0.5f - (lo.y + hi.y) * 0.5f};
}

void draw_node(const Theme& theme, const MenuModel& model, ImDrawList* draw, const maker::Block& node,
               const NodeHit& hot, bool wiring, const std::optional<uint32_t>& wire_from) {
  const NodeBox box = node_box(theme, model, node);
  const bool selected = node.id == model.nodes.selected;
  const float r = theme.px(theme.radius_card);
  draw->AddRectFilled({box.min.x + theme.px(2.0f), box.min.y + theme.px(4.0f)},
                      {box.max.x + theme.px(2.0f), box.max.y + theme.px(6.0f)}, theme.u32(theme.shadow), r);
  draw->AddRectFilled(box.min, box.max, theme.u32(theme.popup), r);
  // Header: accent-tinted for the game and the screen, so the ends of the line stand out.
  const ImVec2 header_max{box.max.x, box.min.y + theme.px(kNodeHeader)};
  const bool io = maker::is_io(node.type);
  draw->AddRectFilled(box.min, header_max, theme.u32(io ? theme.accent_soft : theme.card), r,
                      ImDrawFlags_RoundTop);
  draw->AddRect(box.min, box.max,
                theme.u32(selected                                                   ? theme.accent
                          : (hot.node == node.id && hot.part != NodeHit::Part::None) ? theme.control_hover
                                                                                     : theme.border),
                r, theme.px(selected ? 2.0f : 1.0f));
  const ImVec4 title_colour = node.enabled ? theme.text : theme.text_muted;
  draw->AddText(
      model.semibold, theme.px(theme.font_body),
      {box.min.x + theme.px(12.0f), box.min.y + theme.px((kNodeHeader - theme.font_body) * 0.5f - 1.0f)},
      theme.u32(title_colour), node_title(node));
  if (!node.enabled) {
    const float w = ImGui::CalcTextSize("Off").x;
    draw->AddText(
        model.regular, theme.px(theme.font_small),
        {header_max.x - theme.px(36.0f) - w, box.min.y + theme.px((kNodeHeader - theme.font_small) * 0.5f)},
        theme.u32(theme.text_muted), "Off");
  }
  if (!io) {
    const bool close_hot = hot.node == node.id && hot.part == NodeHit::Part::Close;
    draw_icon(theme, draw, Icon::Close,
              {header_max.x - theme.px(16.0f), box.min.y + theme.px(kNodeHeader * 0.5f)}, theme.px(9.0f),
              theme.u32(close_hot ? theme.accent : theme.text_muted));
  }
  // Ports. While wiring, inputs that would take the wire get a ring.
  const std::vector<maker::PortKind> kinds = maker::input_kinds(node);
  const std::vector<const char*> names = node_input_names(node);
  for (size_t p = 0; p < kinds.size(); ++p) {
    const ImVec2 at = input_port(theme, box, p);
    const bool linked = p < node.inputs.size() && node.inputs[p] != maker::kUnlinked;
    const bool takes = wiring && wire_from && maker::can_link(model.recipe, *wire_from, node.id, p);
    const ImU32 colour = theme.u32(port_colour(theme, kinds[p]));
    if (takes) draw->AddCircle(at, theme.px(kPortRadius + 4.0f), colour, 0, theme.px(1.5f));
    if (linked) {
      draw->AddCircleFilled(at, theme.px(kPortRadius), colour);
    } else {
      draw->AddCircleFilled(at, theme.px(kPortRadius), theme.u32(theme.popup));
      draw->AddCircle(at, theme.px(kPortRadius - 1.0f), colour, 0, theme.px(2.0f));
    }
    const std::string label = p < names.size() ? names[p] : "";
    const std::string hint = linked                                 ? label
                             : kinds[p] == maker::PortKind::Picture ? label + "  (game)"
                                                                    : label + "  (all)";
    draw->AddText(model.regular, theme.px(theme.font_small),
                  {at.x + theme.px(14.0f), at.y - theme.px(theme.font_small * 0.5f + 1.0f)},
                  theme.u32(linked ? theme.text : theme.text_muted), hint.c_str());
  }
  if (const std::optional<maker::PortKind> out = maker::output_kind(node)) {
    const ImVec2 at = output_port(theme, box);
    draw->AddCircleFilled(at, theme.px(kPortRadius + 2.0f), theme.u32(theme.popup));
    draw->AddCircleFilled(at, theme.px(kPortRadius), theme.u32(port_colour(theme, *out)));
  }
}

void node_toolbar(const Theme& theme, MenuModel& model, ImVec2 display) {
  const float pad = theme.px(theme.space_m);
  ImGui::SetNextWindowPos({(display.x - theme.px(kNodePanelWidth + 48.0f)) * 0.5f, theme.px(24.0f)},
                          ImGuiCond_Always, {0.5f, 0.0f});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad + theme.px(4.0f), pad});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.px(theme.radius_window));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, theme.popup);
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove;
  if (ImGui::Begin("##node_toolbar", nullptr, kFlags)) {
    ImGui::BeginGroup();
    text_colored(theme, theme.text, model.semibold, theme.font_body, model.recipe.name);
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 "Drag from a dot to wire it. Drag empty space to look around.");
    ImGui::EndGroup();
    ImGui::SameLine(0, theme.px(theme.space_l) * 2.0f);
    const float y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + theme.px(4.0f));
    if (link_button(theme, model, "Fit")) model.nodes.fit = true;
    ImGui::SameLine(0, theme.px(theme.space_xs));
    ImGui::SetCursorPosY(y + theme.px(4.0f));
    if (link_button(theme, model, "Add node")) ImGui::OpenPopup("##add_node");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme.px(8.0f), theme.px(8.0f)});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {theme.px(4.0f), theme.px(2.0f)});
    if (ImGui::BeginPopup("##add_node")) {
      struct Group {
        const char* title;
        bool (*holds)(const maker::BlockDef&);
      };
      constexpr Group kGroups[] = {
          {"Colour and light",
           [](const maker::BlockDef& d) {
             return maker::fits_list(d) && d.kind == maker::BlockKind::Colour;
           }},
          {"Detail and lens",
           [](const maker::BlockDef& d) {
             return maker::fits_list(d) && d.kind == maker::BlockKind::Sample;
           }},
          {"Depth",
           [](const maker::BlockDef& d) { return maker::fits_list(d) && d.kind == maker::BlockKind::Depth; }},
          {"Mix and masks", [](const maker::BlockDef& d) { return !maker::fits_list(d); }},
      };
      for (const Group& group : kGroups) {
        if (&group != kGroups) ImGui::Dummy({0, theme.px(6.0f)});
        text_colored(theme, theme.text_muted, model.semibold, theme.font_small, group.title);
        ImGui::Dummy({0, theme.px(2.0f)});
        for (const maker::BlockDef& def : maker::blocks()) {
          if (!group.holds(def)) continue;
          if (ImGui::Selectable(def.name, false, 0, {theme.px(220.0f), theme.px(24.0f)})) {
            add_node(theme, model, def, display);
          }
          if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", def.description);
        }
      }
      ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::SameLine(0, theme.px(theme.space_s));
    ImGui::SetCursorPosY(y + theme.px(1.0f));
    if (primary_button(theme, model, "Done")) model.nodes.open = false;
  }
  ImGui::End();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar(2);
}

/// The selected node's settings, on the right.
void node_panel(const Theme& theme, MenuModel& model, ImVec2 display) {
  maker::Block* node = find_node(model.recipe, model.nodes.selected);
  if (node == nullptr) return;
  const float pad = theme.px(theme.space_l);
  ImGui::SetNextWindowPos({display.x - theme.px(24.0f), theme.px(24.0f)}, ImGuiCond_Always, {1.0f, 0.0f});
  ImGui::SetNextWindowSizeConstraints({theme.px(kNodePanelWidth), 0},
                                      {theme.px(kNodePanelWidth), display.y - theme.px(48.0f)});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad, pad});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.px(theme.radius_window));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, theme.popup);
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove;
  if (ImGui::Begin("##node_panel", nullptr, kFlags)) {
    ImGui::PushID(static_cast<int>(node->id));
    const float width = ImGui::GetContentRegionAvail().x;
    const float left = ImGui::GetCursorPosX();
    const maker::BlockDef* def = maker::find_block(node->type);
    text_colored(theme, theme.text, model.semibold, theme.font_body, node_title(*node));
    ImGui::PushTextWrapPos(left + width);
    const char* about = def != nullptr                   ? def->description
                        : node->type == maker::kGameType ? "The game's picture, before this shader."
                                                         : "What you see. Wire the end of your line here.";
    text_colored(theme, theme.text_muted, model.regular, theme.font_small, about);
    ImGui::PopTextWrapPos();
    if (def != nullptr) {
      ImGui::Dummy({0, theme.px(theme.space_xs)});
      const float y = ImGui::GetCursorPosY();
      ImGui::SetCursorPosY(y + theme.px(4.0f));
      text_colored(theme, theme.text, model.regular, theme.font_small, "On");
      ImGui::SameLine(left + width - theme.px(46.0f));
      ImGui::SetCursorPosY(y);
      if (paw_switch(theme, "##on", &node->enabled)) model.maker_structure_changed = true;
      for (size_t p = 0; p < def->params.size() && p < node->values.size(); ++p) {
        ImGui::Dummy({0, theme.px(2.0f)});
        if (maker_param(theme, model, def->params[p], node->values[p])) model.maker_values_changed = true;
      }
      ImGui::Dummy({0, theme.px(theme.space_s)});
      if (link_button(theme, model, "Delete node", true)) delete_node(model, node->id);
    }
    ImGui::PopID();
  }
  ImGui::End();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar(2);
}

void node_editor(const Theme& theme, MenuModel& model) {
  const ImGuiIO& io = ImGui::GetIO();
  const ImVec2 display = io.DisplaySize;
  MenuModel::NodeCanvas& canvas = model.nodes;
  if (canvas.fit) {
    fit_nodes(theme, model, display);
    canvas.fit = false;
  }
  ImGui::SetNextWindowPos({0, 0});
  ImGui::SetNextWindowSize(display);
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                                      ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav;
  ImGui::Begin("##node_editor", nullptr, kFlags);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  // Dim the game enough to read the nodes, not so much that the effect can't be judged.
  draw->AddRectFilled({0, 0}, display, theme.u32(with_alpha(theme.shadow, 0.45f)));
  const float grid = theme.px(28.0f);
  for (float x = std::fmod(canvas.pan.x, grid); x < display.x; x += grid) {
    for (float y = std::fmod(canvas.pan.y, grid); y < display.y; y += grid) {
      draw->AddRectFilled({x, y}, {x + theme.px(1.5f), y + theme.px(1.5f)}, theme.u32(theme.divider));
    }
  }

  const ImVec2 mouse = io.MousePos;
  const bool over = ImGui::IsWindowHovered();
  const NodeHit hot =
      over && canvas.drag == MenuModel::NodeCanvas::Drag::None ? node_hit(theme, model, mouse) : NodeHit{};
  using Drag = MenuModel::NodeCanvas::Drag;
  if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    maker::Block* node = find_node(model.recipe, hot.node);
    switch (hot.part) {
      case NodeHit::Part::Output:
        canvas.drag = Drag::Wire;
        canvas.node = hot.node;
        break;
      case NodeHit::Part::Input:
        // Grabbing a wired input picks the wire up from that end.
        if (node != nullptr && hot.port < node->inputs.size() && node->inputs[hot.port] != maker::kUnlinked) {
          canvas.drag = Drag::Wire;
          canvas.node = static_cast<uint32_t>(node->inputs[hot.port]);
          node->inputs[hot.port] = maker::kUnlinked;
          model.maker_structure_changed = true;
        } else if (node != nullptr) {
          // An empty input: draw the wire backwards, to whatever should feed it.
          canvas.drag = Drag::WireBack;
          canvas.node = hot.node;
          canvas.port = hot.port;
        }
        break;
      case NodeHit::Part::Close:
        delete_node(model, hot.node);
        break;
      case NodeHit::Part::Body:
        canvas.selected = hot.node;
        canvas.drag = Drag::Node;
        canvas.node = hot.node;
        canvas.grab = {mouse.x - (canvas.pan.x + theme.px(node->pos[0])),
                       mouse.y - (canvas.pan.y + theme.px(node->pos[1]))};
        canvas.moved = false;
        break;
      case NodeHit::Part::None:
        canvas.selected = -1;
        canvas.drag = Drag::Pan;
        canvas.grab = {mouse.x - canvas.pan.x, mouse.y - canvas.pan.y};
        break;
    }
  }
  const bool released = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
  if (canvas.drag == Drag::Pan) {
    canvas.pan = {mouse.x - canvas.grab.x, mouse.y - canvas.grab.y};
  } else if (canvas.drag == Drag::Node) {
    if (maker::Block* node = find_node(model.recipe, canvas.node)) {
      const float s = std::max(theme.px(1.0f), 0.01f);
      const std::array<float, 2> pos{(mouse.x - canvas.grab.x - canvas.pan.x) / s,
                                     (mouse.y - canvas.grab.y - canvas.pan.y) / s};
      canvas.moved = canvas.moved || pos != node->pos;
      node->pos = pos;
    }
    if (released && canvas.moved) model.maker_values_changed = true;  // saved with the next write
  } else if (canvas.drag == Drag::Wire && released) {
    // Dropped on an input, or anywhere on a node: its first free input that fits, else any that fits.
    const NodeHit target = node_hit(theme, model, mouse);
    maker::Block* node = target.part == NodeHit::Part::None ? nullptr : find_node(model.recipe, target.node);
    std::optional<size_t> port;
    if (node != nullptr && target.part == NodeHit::Part::Input) {
      if (maker::can_link(model.recipe, canvas.node, node->id, target.port)) port = target.port;
    } else if (node != nullptr) {
      for (size_t p = 0; p < node->inputs.size(); ++p) {
        if (!maker::can_link(model.recipe, canvas.node, node->id, p)) continue;
        if (!port || (node->inputs[p] == maker::kUnlinked && node->inputs[*port] != maker::kUnlinked))
          port = p;
      }
    }
    if (port) {
      node->inputs[*port] = static_cast<int32_t>(canvas.node);
      model.maker_structure_changed = true;
    }
  } else if (canvas.drag == Drag::WireBack && released) {
    const NodeHit source = node_hit(theme, model, mouse);
    maker::Block* node = find_node(model.recipe, canvas.node);
    if (source.part != NodeHit::Part::None && node != nullptr && canvas.port < node->inputs.size() &&
        maker::can_link(model.recipe, source.node, canvas.node, canvas.port)) {
      node->inputs[canvas.port] = static_cast<int32_t>(source.node);
      model.maker_structure_changed = true;
    }
  }
  if (released) canvas.drag = Drag::None;

  // Wires under nodes.
  for (const maker::Block& node : model.recipe.blocks) {
    const std::vector<maker::PortKind> kinds = maker::input_kinds(node);
    const NodeBox box = node_box(theme, model, node);
    for (size_t p = 0; p < kinds.size() && p < node.inputs.size(); ++p) {
      const maker::Block* from = find_node(model.recipe, node.inputs[p]);
      if (from == nullptr || maker::output_kind(*from) != kinds[p]) continue;
      const ImVec4 colour = with_alpha(port_colour(theme, kinds[p]), node.enabled ? 0.9f : 0.45f);
      draw_wire(draw, output_port(theme, node_box(theme, model, *from)), input_port(theme, box, p),
                theme.u32(colour), theme.px(2.5f));
    }
  }
  const bool wiring = canvas.drag == Drag::Wire;
  const std::optional<uint32_t> wire_from = wiring ? std::optional(canvas.node) : std::nullopt;
  const maker::Block* selected = nullptr;
  for (const maker::Block& node : model.recipe.blocks) {
    if (node.id == canvas.selected) {
      selected = &node;
      continue;
    }
    draw_node(theme, model, draw, node, hot, wiring, wire_from);
  }
  if (selected != nullptr) draw_node(theme, model, draw, *selected, hot, wiring, wire_from);
  if (canvas.drag == Drag::WireBack) {
    if (const maker::Block* to = find_node(model.recipe, canvas.node)) {
      const std::vector<maker::PortKind> kinds = maker::input_kinds(*to);
      if (canvas.port < kinds.size()) {
        draw_wire(draw, mouse, input_port(theme, node_box(theme, model, *to), canvas.port),
                  theme.u32(port_colour(theme, kinds[canvas.port])), theme.px(2.5f));
      }
    }
  }
  if (wiring) {
    if (const maker::Block* from = find_node(model.recipe, canvas.node)) {
      const ImVec4 colour = port_colour(theme, maker::output_kind(*from).value_or(maker::PortKind::Picture));
      draw_wire(draw, output_port(theme, node_box(theme, model, *from)), mouse, theme.u32(colour),
                theme.px(2.5f));
    }
  }

  if (hot.part == NodeHit::Part::Close || hot.part == NodeHit::Part::Input ||
      hot.part == NodeHit::Part::Output) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  } else if (hot.part == NodeHit::Part::Body || canvas.drag == Drag::Node || canvas.drag == Drag::Pan) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  }
  ImGui::End();
  node_toolbar(theme, model, display);
  node_panel(theme, model, display);
}

void create_tab(const Theme& theme, MenuModel& model) {
  if (model.recipe.name.empty()) {
    tab_header(theme, model, "Create", "Stack ready-made blocks into your own shader. No code needed.");
    {
      Card card(theme, "##maker_new");
      const float width = card.inner_width();
      text_colored(theme, theme.text, model.semibold, theme.font_body, "New shader");
      text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                   "It's saved as a normal .fx file in My Shaders, so you can share it.");
      ImGui::Dummy({0, theme.px(theme.space_xs)});
      ImGui::PushFont(model.semibold, theme.px(theme.font_body));
      const float button_w = ImGui::CalcTextSize("Create").x + theme.px(28.0f);
      ImGui::PopFont();
      const bool entered =
          text_field(theme, model, "##maker_name", "Name, e.g. Rainy night", model.maker_name.data(),
                     model.maker_name.size(), width - button_w - theme.px(theme.space_s));
      ImGui::SameLine(0, theme.px(theme.space_s));
      const bool has_name = !maker::clean_name(model.maker_name.data()).empty();
      if ((primary_button(theme, model, "Create", has_name) || (entered && has_name))) {
        model.maker_create = std::string(model.maker_name.data());
      }
    }
    Card card(theme, "##maker_list");
    const float width = card.inner_width();
    const float left = ImGui::GetCursorPosX();
    text_colored(theme, theme.text, model.semibold, theme.font_body, "Your shaders");
    if (model.made.empty()) {
      text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                   "None yet. Name one above to start.");
    }
    for (const std::string& name : model.made) {
      ImGui::PushID(name.c_str());
      const float y = ImGui::GetCursorPosY();
      const float h = theme.px(theme.row_height);
      const bool confirming = model.maker_confirm_delete == name;
      ImGui::SetCursorPosY(y + (h - theme.px(theme.font_body)) * 0.5f - theme.px(1.0f));
      text_colored(theme, theme.text, model.regular, theme.font_body,
                   confirming ? "Delete " + name + "?" : name);
      // Links sit at the right edge, laid out right to left.
      const char* first = confirming ? "Keep" : "Edit";
      ImGui::PushFont(model.semibold, theme.px(theme.font_small));
      const float pad = ImGui::GetStyle().FramePadding.x * 2;
      const float first_w = ImGui::CalcTextSize(first).x + pad;
      const float second_w = ImGui::CalcTextSize("Delete").x + pad;
      ImGui::PopFont();
      const float link_y = y + (h - theme.px(theme.font_small) - ImGui::GetStyle().FramePadding.y * 2) * 0.5f;
      ImGui::SameLine(left + width - first_w - second_w - theme.px(theme.space_xs));
      ImGui::SetCursorPosY(link_y);
      if (confirming) {
        if (link_button(theme, model, "Delete")) {
          model.maker_delete = name;
          model.maker_confirm_delete.clear();
        }
      } else if (link_button(theme, model, "Delete", true)) {
        model.maker_confirm_delete = name;
      }
      ImGui::SameLine(left + width - first_w);
      ImGui::SetCursorPosY(link_y);
      if (link_button(theme, model, first)) {
        if (confirming) {
          model.maker_confirm_delete.clear();
        } else {
          model.maker_open = name;
        }
      }
      ImGui::SetCursorPosY(y + h);
      ImGui::Dummy({0, 0});
      ImGui::PopID();
    }
    if (!model.maker_notice.empty()) {
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
      text_colored(theme, theme.accent_hover, model.regular, theme.font_small, model.maker_notice);
      ImGui::PopTextWrapPos();
    }
    return;
  }

  tab_header(theme, model, model.recipe.name.c_str(),
             "Changes show in game as you make them. It's also in your Effects list.");
  // Back from the node editor: a graph that is still one straight line is a list again.
  if (model.recipe.graph) {
    if (std::optional<maker::Recipe> list = maker::to_list(model.recipe)) model.recipe = std::move(*list);
  }
  const auto open_nodes = [&model] {
    model.recipe = maker::to_graph(model.recipe);
    model.nodes = {};
    model.nodes.open = true;
    model.nodes.fit = true;
    model.maker_structure_changed = true;
  };
  {
    Card card(theme, "##maker_blocks");
    const float width = card.inner_width();
    const float left = ImGui::GetCursorPosX();
    text_colored(theme, theme.text, model.semibold, theme.font_body, "Blocks");
    ImGui::PushFont(model.semibold, theme.px(theme.font_small));
    const float pad = ImGui::GetStyle().FramePadding.x * 2;
    const float done_w = ImGui::CalcTextSize("Done").x + pad;
    const float nodes_w = ImGui::CalcTextSize("Node editor").x + pad;
    ImGui::PopFont();
    if (!model.recipe.graph) {
      ImGui::SameLine(left + width - done_w - nodes_w - theme.px(theme.space_xs));
      if (link_button(theme, model, "Node editor")) open_nodes();
    }
    ImGui::SameLine(left + width - done_w);
    if (link_button(theme, model, "Done")) model.maker_close = true;
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 std::format("My Shaders/{}.fx", model.recipe.name));
    ImGui::Dummy({0, theme.px(theme.space_xs)});
    if (model.recipe.graph) {
      // Branches and masks have no list form.
      ImGui::PushTextWrapPos(left + width);
      text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                   "This one has branches or masks, so it's edited as nodes.");
      ImGui::PopTextWrapPos();
      ImGui::Dummy({0, theme.px(theme.space_xs)});
      if (primary_button(theme, model, "Open the node editor")) open_nodes();
      return;
    }
    if (model.recipe.blocks.empty()) {
      text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                   "Empty for now: add a block below. Try Tint, then Vignette.");
    }
    for (int i = 0; i < static_cast<int>(model.recipe.blocks.size()); ++i) {
      if (i > 0) divider(theme, width);
      if (maker_row(theme, model, i, width)) {
        model.recipe.blocks.erase(model.recipe.blocks.begin() + i);
        model.maker_expanded = -1;
        model.maker_structure_changed = true;
        break;
      }
    }
    if (!model.maker_notice.empty()) {
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
      text_colored(theme, theme.accent_hover, model.regular, theme.font_small, model.maker_notice);
      ImGui::PopTextWrapPos();
    }
  }
  maker_add_card(theme, model);
}

// ---------------------------------------------------------------------------
// Presets tab

void presets_tab(const Theme& theme, MenuModel& model) {
  tab_header(theme, model, "Presets", "A preset is your shader list with all its settings.");
  {
    Card card(theme, "##save_card");
    const float width = card.inner_width();
    text_colored(theme, theme.text, model.semibold, theme.font_body, "Save this look");
    ImGui::Dummy({0, theme.px(theme.space_xs)});
    ImGui::PushFont(model.semibold, theme.px(theme.font_body));
    const float button_w = ImGui::CalcTextSize("Save").x + theme.px(28.0f);
    ImGui::PopFont();
    const bool entered =
        text_field(theme, model, "##preset_name", "Name, e.g. Cozy evening", model.preset_name.data(),
                   model.preset_name.size(), width - button_w - theme.px(theme.space_s));
    ImGui::SameLine(0, theme.px(theme.space_s));
    const bool has_name = model.preset_name[0] != '\0';
    if ((primary_button(theme, model, "Save", has_name) || (entered && has_name))) {
      model.save_preset = std::string(model.preset_name.data());
    }
    if (!model.fx_notice.empty()) {
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
      text_colored(theme, theme.accent_hover, model.regular, theme.font_small, model.fx_notice);
      ImGui::PopTextWrapPos();
    }
  }
  Card card(theme, "##presets_card");
  const float width = card.inner_width();
  const float left = ImGui::GetCursorPosX();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Your presets");
  if (model.presets.empty()) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    text_colored(theme, theme.text_muted, model.regular, theme.font_small,
                 "None yet. Save one above; they live in ~/.config/pupshade/presets and work in every game.");
    ImGui::PopTextWrapPos();
    return;
  }
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  for (const std::string& name : model.presets) {
    ImGui::PushID(name.c_str());
    const float y = ImGui::GetCursorPosY();
    const float h = theme.px(theme.row_height);
    ImGui::SetCursorPosY(y + (h - theme.px(theme.font_body)) * 0.5f - theme.px(1.0f));
    text_colored(theme, theme.text, model.regular, theme.font_body, name);
    if (name == model.preset) {
      ImGui::SameLine(0, theme.px(theme.space_s));
      chip(theme, model, "Active", theme.accent_soft, theme.accent_hover);
    }
    ImGui::PushFont(model.semibold, theme.px(theme.font_small));
    const float load_w = ImGui::CalcTextSize("Load").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::PopFont();
    ImGui::SameLine(left + width - load_w);
    ImGui::SetCursorPosY(y + (h - theme.px(theme.font_small) - ImGui::GetStyle().FramePadding.y * 2) * 0.5f);
    if (link_button(theme, model, "Load")) model.load_preset = name;
    ImGui::SetCursorPosY(y + h);
    ImGui::Dummy({0, 0});
    ImGui::PopID();
  }
}

// ---------------------------------------------------------------------------
// Settings tab

/// A label with a switch at the card's right edge.
bool switch_row(const Theme& theme, const MenuModel& model, const Card& card, float left, const char* label,
                const char* id, bool* value) {
  const float row_height = theme.px(26.0f);
  const float y = ImGui::GetCursorPosY();
  ImGui::SetCursorPosY(y + (row_height - theme.px(theme.font_body)) * 0.5f - theme.px(1.0f));
  text_colored(theme, theme.text, model.regular, theme.font_body, label);
  card_right(card, left, theme.px(46.0f));
  ImGui::SetCursorPosY(y);
  const bool toggled = paw_switch(theme, id, value);
  ImGui::SetCursorPosY(y + row_height);
  ImGui::Dummy({0, theme.px(theme.space_xs)});  // ImGui wants an item after moving the cursor
  return toggled;
}

/// The "Effects on/off" pill shown in game: when, and where.
void status_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##status_card");
  text_colored(theme, theme.text, model.semibold, theme.font_body, "On-screen status");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               "A small pill in game that says whether effects are on. Shared by every game.");
  ImGui::Dummy({0, theme.px(theme.space_s)});
  static const std::vector<std::string> kShow{"When I press the effects key", "Always", "Never"};
  static const std::vector<std::string> kPlace{"Top left",    "Top center",    "Top right",
                                               "Bottom left", "Bottom center", "Bottom right"};
  const float half = (card.inner_width() - theme.px(theme.space_s)) * 0.5f;
  const float left = ImGui::GetCursorPosX();
  const float y = ImGui::GetCursorPosY();
  text_colored(theme, theme.text, model.regular, theme.font_small, "Show");
  ImGui::SetNextItemWidth(half);
  ImGui::PushID("show");
  float show = static_cast<float>(model.status_show);
  if (combo_field(theme, kShow, show)) model.status_show = static_cast<settings::StatusShow>(show);
  ImGui::PopID();
  ImGui::SetCursorPos({left + half + theme.px(theme.space_s), y});
  ImGui::BeginGroup();
  ImGui::BeginDisabled(model.status_show == settings::StatusShow::Never && !model.show_fps);
  text_colored(theme, theme.text, model.regular, theme.font_small, "Position");
  ImGui::SetNextItemWidth(half);
  ImGui::PushID("place");
  float place = static_cast<float>(model.status_place);
  if (combo_field(theme, kPlace, place)) model.status_place = static_cast<settings::StatusPlace>(place);
  ImGui::PopID();
  ImGui::EndDisabled();
  ImGui::EndGroup();
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  switch_row(theme, model, card, left, "Show FPS", "##status_fps", &model.show_fps);
}

void theme_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##theme_card");
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Menu colours");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small, "Shared by every game.");
  ImGui::Dummy({0, theme.px(theme.space_s)});
  constexpr const char* kLabels[] = {"Pink", "Midnight", "Mint", "Mono"};
  const float column = card.inner_width() / static_cast<float>(kThemeNames.size());
  const float left = ImGui::GetCursorPosX();
  const float swatch = theme.px(34.0f);
  for (size_t i = 0; i < kThemeNames.size(); ++i) {
    if (i > 0) ImGui::SameLine(left + column * static_cast<float>(i));
    Theme sample;
    set_palette(sample, kThemeNames[i]);
    const bool selected = model.theme == kThemeNames[i];
    ImGui::PushID(static_cast<int>(i));
    ImGui::BeginGroup();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##swatch", {column - theme.px(theme.space_s), swatch + theme.px(26.0f)})) {
      model.theme = kThemeNames[i];
    }
    const bool hot = ImGui::IsItemHovered();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // A little window: the theme's glass with its accent as a pill.
    const ImVec2 c{pos.x + swatch * 0.5f + theme.px(2.0f), pos.y + swatch * 0.5f + theme.px(2.0f)};
    ImVec4 glass = sample.glass;
    glass.w = 1.0f;
    draw->AddCircleFilled(c, swatch * 0.5f, theme.u32(glass));
    draw->AddCircleFilled(c, swatch * 0.26f, theme.u32(sample.accent));
    if (selected || hot) {
      draw->AddCircle(c, swatch * 0.5f + theme.px(3.0f),
                      theme.u32(selected ? theme.accent : theme.control_hover), 0, theme.px(2.0f));
    }
    ImGui::PushFont(selected ? model.semibold : model.regular, theme.px(theme.font_small));
    draw->AddText({pos.x, pos.y + swatch + theme.px(8.0f)},
                  theme.u32(selected ? theme.text : theme.text_muted), kLabels[i]);
    ImGui::PopFont();
    ImGui::EndGroup();
    ImGui::PopID();
  }
}

void depth_card(const Theme& theme, MenuModel& model) {
  Card card(theme, "##depth_card");
  const float left = ImGui::GetCursorPosX();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Depth");
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + card.inner_width());
  const bool restart = model.depth.enabled != model.depth_available;
  const std::string status =
      restart                  ? (model.depth.enabled ? "Restart the game to start reading its depth."
                                                      : "Restart the game to stop reading its depth.")
      : !model.depth_available ? "Off. Fog in Horror, Depth View and depth masks need it."
      : model.depth_width > 0
          ? std::format("Using the game's {} × {} depth buffer.", model.depth_width, model.depth_height)
          : "No depth buffer found yet. It shows up once the game draws 3D.";
  text_colored(theme, theme.text_muted, model.regular, theme.font_small, status);
  ImGui::Dummy({0, theme.px(theme.space_s)});
  switch_row(theme, model, card, left, "Read the game's depth", "##depth_enabled", &model.depth.enabled);
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               "Watches every draw, which can cost frames in some games. Takes effect after a restart.");
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  ImGui::BeginDisabled(!model.depth_available);
  switch_row(theme, model, card, left, "Reversed", "##depth_reversed", &model.depth.reversed);
  switch_row(theme, model, card, left, "Upside down", "##depth_upside_down", &model.depth.upside_down);
  switch_row(theme, model, card, left, "Logarithmic", "##depth_log", &model.depth.logarithmic);
  ImGui::EndDisabled();
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               "Fog, outlines or blur in the wrong places? Add Depth View and flip these until near "
               "things are dark and far things bright. Shaders reload when you change one.");
  ImGui::PopTextWrapPos();
}

void settings_tab(const Theme& theme, MenuModel& model) {
  tab_header(theme, model, "Settings", "Performance, depth and where PupShade looks for shaders.");
  stats_card(theme, model);
  theme_card(theme, model);
  status_card(theme, model);
  depth_card(theme, model);
  Card card(theme, "##folders_card");
  const float width = card.inner_width();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Shader folders");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small,
               std::format("{} shader files found, first folder wins", model.catalog.size()));
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
  for (const std::string& dir : model.shader_dirs) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    draw_icon(theme, ImGui::GetWindowDrawList(), Icon::Folder,
              {pos.x + theme.px(8.0f), pos.y + theme.px(theme.font_small) * 0.6f}, theme.px(12.0f),
              theme.u32(theme.text_muted));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + theme.px(22.0f));
    text_colored(theme, theme.text, model.regular, theme.font_small, dir);
  }
  ImGui::PopTextWrapPos();
  ImGui::Dummy({0, theme.px(theme.space_xs)});
  if (primary_button(theme, model, "Look for new shaders")) model.rescan_requested = true;
}

// ---------------------------------------------------------------------------
// Sidebar

void sidebar(const Theme& theme, MenuModel& model, float height) {
  ImGui::BeginChild("##sidebar", {theme.px(theme.sidebar_width), height}, ImGuiChildFlags_NavFlattened,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
  struct Item {
    Tab tab;
    Icon icon;
    const char* label;
  };
  static constexpr Item kItems[] = {{Tab::Effects, Icon::Effects, "Effects"},
                                    {Tab::Create, Icon::Plus, "Create"},
                                    {Tab::Presets, Icon::Presets, "Presets"},
                                    {Tab::Controls, Icon::Controls, "Controls"},
                                    {Tab::Settings, Icon::Settings, "Settings"}};
  const float width = ImGui::GetContentRegionAvail().x;
  ImDrawList* draw = ImGui::GetWindowDrawList();
  for (const Item& item : kItems) {
    const bool selected = model.tab == item.tab;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float h = theme.px(theme.row_height);
    if (ImGui::InvisibleButton(item.label, {width, h})) model.tab = item.tab;
    const bool hot = ImGui::IsItemHovered();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const float t = animate(ImGui::GetItemID(), selected ? 1.0f : 0.0f);
    if (t > 0.01f || hot) {
      const ImVec4 fill = mix(theme.control, theme.accent_soft, t);
      draw->AddRectFilled(pos, {pos.x + width, pos.y + h},
                          theme.u32(with_alpha(fill, std::max(t, hot ? 1.0f : 0.0f))),
                          theme.px(theme.radius_control));
    }
    if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) {
      draw->AddRect(pos, {pos.x + width, pos.y + h}, theme.u32(theme.accent), theme.px(theme.radius_control),
                    theme.px(1.5f));
    }
    const ImVec4 ink = mix(theme.text_muted, theme.accent, t);
    draw_icon(theme, draw, item.icon, {pos.x + theme.px(20.0f), pos.y + h * 0.5f}, theme.px(theme.icon_size),
              theme.u32(ink));
    ImGui::PushFont(selected ? model.semibold : model.regular, theme.px(theme.font_body));
    draw->AddText({pos.x + theme.px(40.0f), pos.y + (h - ImGui::GetFontSize()) * 0.5f},
                  theme.u32(selected ? theme.text : mix(theme.text_muted, theme.text, 0.5f)), item.label);
    ImGui::PopFont();
    ImGui::Dummy({0, theme.px(2.0f)});
  }

  // The master switch and compare, on every tab.
  const float footer = theme.px(124.0f);
  ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), height - footer));
  divider(theme, width);
  const float compare_y = ImGui::GetCursorPosY();
  ImGui::SetCursorPosY(compare_y + theme.px(4.0f));
  ImGui::BeginGroup();
  text_colored(theme, model.effects ? theme.text : theme.text_muted, model.semibold, theme.font_body,
               "Compare");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small, "Split view in menu");
  ImGui::EndGroup();
  ImGui::SameLine(width - theme.px(46.0f));
  ImGui::SetCursorPosY(compare_y + theme.px(8.0f));
  ImGui::BeginDisabled(!model.effects);
  paw_switch(theme, "##compare", &model.compare);
  ImGui::EndDisabled();
  ImGui::SetCursorPosY(compare_y + theme.px(46.0f));
  const float y = ImGui::GetCursorPosY();
  ImGui::SetCursorPosY(y + theme.px(4.0f));
  ImGui::BeginGroup();
  text_colored(theme, theme.text, model.semibold, theme.font_body, "Effects");
  text_colored(theme, theme.text_muted, model.regular, theme.font_small, model.effects_key);
  ImGui::EndGroup();
  ImGui::SameLine(width - theme.px(46.0f));
  ImGui::SetCursorPosY(y + theme.px(8.0f));
  paw_switch(theme, "##effects", &model.effects);
  ImGui::EndChild();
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

namespace {

ImVec4 hex(uint32_t rgb, float alpha = 1.0f) {
  return {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
          static_cast<float>(rgb & 0xFF) / 255.0f, alpha};
}

/// The colours that change between themes; the rest (cards, dividers,
/// shadows, title-bar dots) are white/black tints that suit all of them.
struct Palette {
  ImVec4 glass;
  ImVec4 popup;
  ImVec4 text;
  ImVec4 text_muted;
  uint32_t accent;
  uint32_t accent_hover;
  uint32_t accent_active;
  uint32_t on_accent;
};

Palette palette_for(std::string_view name) {
  if (name == "midnight") {  // deep indigo glass, periwinkle accent
    return {{0.071f, 0.078f, 0.149f, 0.82f},
            {0.090f, 0.098f, 0.180f, 0.985f},
            hex(0xEEF0FF),
            hex(0xA9AECF),
            0x8B9CFF,
            0xA6B3FF,
            0x7183F0,
            0x0E1233};
  }
  if (name == "mint") {  // green-black glass, fresh mint accent
    return {{0.063f, 0.106f, 0.098f, 0.80f},
            {0.078f, 0.129f, 0.118f, 0.985f},
            hex(0xEFFAF6),
            hex(0xA7C4BB),
            0x6EE7B7,
            0x8CF0C8,
            0x4FD39F,
            0x06281C};
  }
  if (name == "mono") {  // neutral graphite, silver accent (white knobs stay visible)
    return {{0.086f, 0.086f, 0.094f, 0.82f},
            {0.106f, 0.106f, 0.114f, 0.985f},
            hex(0xF4F4F5),
            hex(0xA1A1AA),
            0xBDBDC4,
            0xD4D4D8,
            0xA6A6AE,
            0x18181B};
  }
  const Theme pink;  // the defaults are the pink theme
  return {pink.glass, pink.popup, pink.text, pink.text_muted, 0xFF7EB6, 0xFF98C6, 0xF0609F, 0x2A0F1E};
}

}  // namespace

void set_palette(Theme& theme, std::string_view name) {
  const Palette p = palette_for(name);
  theme.glass = p.glass;
  theme.popup = p.popup;
  theme.text = p.text;
  theme.text_muted = p.text_muted;
  theme.accent = hex(p.accent);
  theme.accent_hover = hex(p.accent_hover);
  theme.accent_active = hex(p.accent_active);
  theme.accent_soft = hex(p.accent, 0.20f);
  theme.on_accent = hex(p.on_accent);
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
  c[ImGuiCol_PopupBg] = theme.popup;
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
void draw_cursor(const Theme& theme, const MenuModel& model) {
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  if (!ImGui::IsMousePosValid(&mouse)) return;
  // The desktop's own cursors, so the menu feels like the rest of the system.
  const ImGuiMouseCursor shape = ImGui::GetMouseCursor();
  const bool known =
      shape >= 0 && shape < ImGuiMouseCursor_COUNT && model.cursors[static_cast<size_t>(shape)];
  const auto& picture =
      known ? model.cursors[static_cast<size_t>(shape)] : model.cursors[ImGuiMouseCursor_Arrow];
  if (picture) {
    const ImVec2 top_left{std::round(mouse.x - picture->hot.x), std::round(mouse.y - picture->hot.y)};
    ImGui::GetForegroundDrawList()->AddImage(picture->texture, top_left,
                                             {top_left.x + picture->size.x, top_left.y + picture->size.y});
    return;
  }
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

void draw_toast(const Theme& theme, const MenuModel& model, const std::string& text, const std::string& hint,
                float alpha, settings::StatusPlace place, int fps) {
  alpha = std::clamp(alpha, 0.0f, 1.0f);
  if (alpha <= 0.0f || (text.empty() && fps <= 0)) return;
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  const ImVec2 display = ImGui::GetIO().DisplaySize;
  const float body = theme.px(theme.font_body);
  const float small = theme.px(theme.font_small);
  const auto measure = [](ImFont* font, float size, const std::string& s) {
    return s.empty() ? ImVec2{0, 0} : font->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str());
  };
  const std::string fps_number = fps > 0 ? std::to_string(fps) : "";
  const ImVec2 text_size = measure(model.semibold, body, text);
  const ImVec2 hint_size = measure(model.regular, small, hint);
  const ImVec2 number_size = measure(model.semibold, body, fps_number);
  const ImVec2 unit_size = measure(model.regular, small, fps > 0 ? std::string("FPS") : "");
  const float dot = theme.px(8.0f);
  const float pad_x = theme.px(16.0f);
  const float gap = theme.px(10.0f);
  const float unit_gap = theme.px(4.0f);
  const float divider = theme.px(14.0f);  // space taken by the line between the two parts
  const float height = theme.px(40.0f);
  float width = pad_x * 2;
  if (!text.empty()) width += dot + gap + text_size.x + (hint.empty() ? 0.0f : gap + hint_size.x);
  if (fps > 0) width += (text.empty() ? 0.0f : divider * 2) + number_size.x + unit_gap + unit_size.x;
  // Slides in a little from the nearest screen edge as it fades in.
  using P = settings::StatusPlace;
  const bool bottom = place == P::BottomLeft || place == P::BottomCenter || place == P::BottomRight;
  const float margin = theme.px(28.0f);
  const float slide = (1.0f - alpha) * theme.px(8.0f);
  const float y = bottom ? display.y - margin - height + slide : margin - slide;
  const float left = place == P::TopLeft || place == P::BottomLeft     ? margin
                     : place == P::TopRight || place == P::BottomRight ? display.x - margin - width
                                                                       : (display.x - width) * 0.5f;
  const ImVec2 min{std::floor(left), std::floor(y)};
  const ImVec2 max{min.x + width, min.y + height};
  const auto faded = [&](ImVec4 c) { return theme.u32(with_alpha(c, c.w * alpha)); };
  draw->AddRectFilled({min.x, min.y + theme.px(3.0f)}, {max.x, max.y + theme.px(5.0f)}, faded(theme.shadow),
                      height * 0.5f);
  draw->AddRectFilled(min, max, faded(theme.popup), height * 0.5f);
  draw->AddRect(min, max, faded(theme.border), height * 0.5f, theme.px(1.0f));
  const float mid = min.y + height * 0.5f;
  float x = min.x + pad_x;
  if (!text.empty()) {
    const bool on = text.ends_with("on");
    draw->AddCircleFilled({x + dot * 0.5f, mid}, dot * 0.5f, faded(on ? theme.accent : theme.text_muted));
    x += dot + gap;
    draw->AddText(model.semibold, body, {x, mid - text_size.y * 0.5f}, faded(theme.text), text.c_str());
    x += text_size.x;
    if (!hint.empty()) {
      x += gap;
      draw->AddText(model.regular, small, {x, mid - hint_size.y * 0.5f}, faded(theme.text_muted),
                    hint.c_str());
      x += hint_size.x;
    }
  }
  if (fps > 0) {
    if (!text.empty()) {
      x += divider;
      draw->AddLine({x, mid - theme.px(9.0f)}, {x, mid + theme.px(9.0f)}, faded(theme.divider),
                    theme.px(1.0f));
      x += divider;
    }
    draw->AddText(model.semibold, body, {x, mid - number_size.y * 0.5f}, faded(theme.text),
                  fps_number.c_str());
    x += number_size.x + unit_gap;
    draw->AddText(model.regular, small, {x, mid - unit_size.y * 0.5f}, faded(theme.text_muted), "FPS");
  }
}

void draw_menu(const Theme& theme, MenuModel& model) {
  const float width = theme.px(theme.window_width);
  const float max_height = ImGui::GetIO().DisplaySize.y - theme.px(64.0f);
  const float height = std::max(theme.px(320.0f), std::min(theme.px(theme.window_height), max_height));
  ImGui::SetNextWindowPos({theme.px(32.0f), theme.px(32.0f)}, ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize({width, height}, ImGuiCond_Always);
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollWithMouse;
  model.typing = false;
  ImGui::PushFont(model.regular, theme.px(theme.font_body));
  if (model.hud_editing || (model.nodes.open && !model.recipe.name.empty())) {
    if (model.hud_editing) {
      hud_editor(theme, model);
    } else {
      node_editor(theme, model);
    }
    ImGui::PopFont();
    draw_cursor(theme, model);
    return;
  }
  if (model.compare && model.effects) compare_overlay(theme, model);
  if (ImGui::Begin("PupShade", nullptr, kFlags)) {
    title_bar(theme, model);
    const float body = height - ImGui::GetCursorPosY() - theme.px(theme.space_m);
    sidebar(theme, model, body);
    ImGui::SameLine(0, theme.px(theme.space_l));
    // The vertical hairline between sidebar and content.
    const ImVec2 line = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine({line.x - theme.px(theme.space_l) * 0.5f, line.y},
                                        {line.x - theme.px(theme.space_l) * 0.5f, line.y + body},
                                        theme.u32(theme.divider));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, theme.px(6.0f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, with_alpha(theme.text, 0.18f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, with_alpha(theme.accent, 0.6f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, theme.accent);
    ImGui::BeginChild("##content", {0.0f, body}, ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    if (!model.game.empty()) {
      const std::string subtitle = model.engine.empty() ? model.game : model.game + "  ·  " + model.engine;
      text_colored(theme, theme.text_muted, model.regular, theme.font_small, subtitle);
      ImGui::Dummy({0, theme.px(theme.space_xs)});
    }
    if (!model.settings_error.empty()) notice_banner(theme, model, model.settings_error);
    switch (model.tab) {
      case Tab::Effects:
        effects_tab(theme, model);
        break;
      case Tab::Create:
        create_tab(theme, model);
        break;
      case Tab::Presets:
        presets_tab(theme, model);
        break;
      case Tab::Controls:
        tab_header(theme, model, "Controls", "Keys work in game and in the menu.");
        controls_card(theme, model);
        break;
      case Tab::Settings:
        settings_tab(theme, model);
        break;
    }
    ImGui::Dummy({0, theme.px(theme.space_m)});
    ImGui::EndChild();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();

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
  draw_cursor(theme, model);
}

}  // namespace pupshade::ui
