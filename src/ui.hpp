#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fx_catalog.hpp"
#include "gpu_timer.hpp"
#include "imgui.h"
#include "settings.hpp"
#include "shader_maker.hpp"

/// PupShade's menu: design tokens, custom widgets and the menu layout.
/// Look: frosted dark glass, macOS-style title bar, soft pink accent, paws.
namespace pupshade::ui {

/// Design tokens. Every colour and size in the menu comes from here; sizes
/// are at 1080p and multiplied by Theme::scale.
struct Theme {
  float scale = 1.0f;

  // Colour (straight alpha).
  ImVec4 glass{0.110f, 0.086f, 0.133f, 0.80f};      // window body
  ImVec4 popup{0.135f, 0.106f, 0.160f, 0.985f};     // dropdowns: near opaque, text behind must not show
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
  float window_width = 680.0f;
  float window_height = 600.0f;
  float sidebar_width = 172.0f;
  float row_height = 34.0f;
  float icon_size = 18.0f;

  float px(float value) const { return value * scale; }
  ImU32 u32(const ImVec4& colour) const { return ImGui::ColorConvertFloat4ToU32(colour); }
};

/// Applies the theme to ImGui's style. Call after the context is created.
void apply_style(const Theme& theme);

/// The menu's colour themes, in the order the picker shows them.
inline constexpr std::array<const char*, 4> kThemeNames{"pink", "midnight", "mint", "mono"};
/// Sets every colour of `theme` for `name` (one of kThemeNames; anything else is pink).
void set_palette(Theme& theme, std::string_view name);

/// The two keys the menu can rebind.
enum class Hotkey : uint8_t { None, Menu, Effects };

/// Sidebar sections.
enum class Tab : uint8_t { Effects, Create, Presets, Controls, Settings };

/// Everything the menu shows or edits.
/// The desktop's own arrow cursor, uploaded as a texture. Without one the
/// menu draws its built-in pink arrow.
struct CursorPicture {
  ImTextureRef texture;
  ImVec2 size;  // as drawn, in pixels
  ImVec2 hot;   // the tip, from the top left, as drawn
};

struct MenuModel {
  ImFont* regular = nullptr;
  ImFont* semibold = nullptr;
  /// Indexed by ImGuiMouseCursor; Arrow is the fallback for shapes not found.
  std::array<std::optional<CursorPicture>, ImGuiMouseCursor_COUNT> cursors;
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

  // ReShade FX, read only.
  bool fx_supported = true;                     // false on Vulkan 1.0 games
  std::shared_ptr<const fx::Status> fx_status;  // loaded effects, errors, uniforms
  std::vector<std::string> catalog;             // shader file names found on disk
  std::vector<std::string> shader_dirs;         // where shaders are looked for
  std::vector<std::string> presets;
  std::string fx_notice;  // preset saved / failed...
  /// GPU cost of the effects (read only; empty when the GPU can't measure it).
  GpuTimings timings;
  /// The game's depth buffer as the tracker sees it (read only).
  bool depth_available = false;  // false: depth tracking is off for this game
  int depth_width = 0;           // 0 until a depth buffer is found
  int depth_height = 0;

  // ReShade FX, edited in place. Set fx_changed when chain or values change.
  std::vector<settings::FxEntry> chain;
  settings::FxValues values;
  std::string preset;
  bool fx_changed = false;
  std::optional<std::string> load_preset;  // requests for the owner
  std::optional<std::string> save_preset;
  bool rescan_requested = false;

  // Shader maker (Create tab). The owner saves and reloads on the flags.
  maker::Recipe recipe;                     // the shader being made; empty name: none open
  std::vector<std::string> made;            // made shaders on disk, for Open
  std::array<char, 41> maker_name{};        // the New shader name field
  int maker_expanded = -1;                  // block row showing its settings
  bool maker_structure_changed = false;     // blocks added, removed, moved or switched: recompile
  bool maker_values_changed = false;        // only values moved: no recompile needed
  std::optional<std::string> maker_create;  // requests for the owner
  std::optional<std::string> maker_open;
  bool maker_close = false;
  std::string maker_confirm_delete;  // the list row asking "Delete?"
  std::optional<std::string> maker_delete;
  std::string maker_notice;
  /// The full-screen node editor for `recipe` (a graph while it is open).
  struct NodeCanvas {
    enum class Drag : uint8_t { None, Pan, Node, Wire, WireBack };  // WireBack: from an empty input
    bool open = false;
    bool fit = false;       // centre the nodes on the next frame
    ImVec2 pan{0, 0};       // screen position of the canvas origin
    int64_t selected = -1;  // node id
    Drag drag = Drag::None;
    uint32_t node = 0;  // the dragged node, or the far end of a dragged wire
    size_t port = 0;    // WireBack: the input the wire goes to
    ImVec2 grab{0, 0};
    bool moved = false;
  } nodes;

  // Menu state that lives across frames.
  Tab tab = Tab::Effects;
  int expanded = -1;  // chain row showing its settings
  std::array<char, 64> search{};
  std::array<char, 48> preset_name{};
  bool typing = false;  // out: a text field has the keyboard

  // Edited in place by the menu.
  bool effects = true;
  bool clarity = false;
  /// How the game stores depth; the owner applies changes.
  settings::DepthSettings depth;
  /// Boxes effects skip; the owner applies changes.
  settings::HudSettings hud;
  /// Colour theme name (kThemeNames); the owner applies a change.
  std::string theme = "pink";
  settings::StatusShow status_show = settings::StatusShow::OnToggle;
  settings::StatusPlace status_place = settings::StatusPlace::TopCenter;
  bool show_fps = false;
  /// Split-screen compare: the game's own picture left of the line.
  bool compare = false;
  float compare_split = 0.5f;
  bool compare_dragging = false;
  /// The full-screen box editor replaces the menu window while true.
  bool hud_editing = false;
  /// A box being drawn, moved or resized in the editor.
  struct HudDrag {
    enum class Mode : uint8_t { None, Move, Resize } mode = Mode::None;
    int box = -1;
    bool left = false;  // Resize: which edges follow the mouse
    bool top = false;
    ImVec2 start{};  // mouse at the start, 0..1
    settings::HudBox original;
  } hud_drag;
  float sharpen = 0.6f;
  float vibrance = 0.3f;
  bool close_requested = false;
  /// Set when a key chip is clicked: start listening for that key (None stops).
  std::optional<Hotkey> rebind_request;
};

/// Draws the menu window for this frame.
void draw_menu(const Theme& theme, MenuModel& model);
/// Draws a small pill at the top of the screen, faded by `alpha` (0 to 1).
void draw_toast(const Theme& theme, const MenuModel& model, const std::string& text, const std::string& hint,
                float alpha, settings::StatusPlace place, int fps);

/// A paw print: one pad and four toes, centred on `center`, `size` wide.
void draw_paw(ImDrawList* draw_list, ImVec2 center, float size, ImU32 colour);

}  // namespace pupshade::ui
