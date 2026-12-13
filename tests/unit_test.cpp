// Fast tests for the layer's pure logic: no Vulkan, no X11.

#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string_view>
#include <vector>

#include "anticheat.hpp"
#include "config.hpp"
#include "cursor_theme.hpp"
#include "fx_catalog.hpp"
#include "fx_compiler.hpp"
#include "fx_uniforms.hpp"
#include "input.hpp"
#include "keybind.hpp"
#include "log.hpp"
#include "process.hpp"
#include "settings.hpp"
#include "shader_maker.hpp"

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

void test_log_levels() {
  using pupshade::log::Level;
  using pupshade::log::parse_level;
  expect(parse_level("error") == Level::Error, "error parses");
  expect(parse_level("warn") == Level::Warn, "warn parses");
  expect(parse_level("info") == Level::Info, "info parses");
  expect(parse_level("debug") == Level::Debug, "debug parses");
  expect(!parse_level("DEBUG").has_value(), "levels are case-sensitive");
  expect(!parse_level("").has_value(), "empty level is rejected");
}

void test_base_name() {
  using pupshade::process::base_name;
  expect(base_name("/usr/bin/gamescope") == "gamescope", "unix path");
  expect(base_name("Z:\\Games\\DyingLight\\DyingLightGame.exe") == "DyingLightGame.exe", "windows path");
  expect(base_name("s\\share\\wine/../xalia/xalia.exe") == "xalia.exe", "mixed separators");
  expect(base_name("plain") == "plain", "no separator");
  expect(base_name("dir/") == "", "trailing slash");
}

void test_helpers() {
  using pupshade::process::Identity;
  using pupshade::process::is_helper;
  using pupshade::process::label;
  expect(is_helper(Identity{"gamescope", "gamescope", "gamescope"}), "gamescope is a helper");
  expect(is_helper(Identity{"xalia.exe", "", "wine64-preloader"}), "xalia is a helper");
  expect(is_helper(Identity{"", "Explorer.EXE", ""}), "helper match ignores case");
  expect(!is_helper(Identity{"DyingLightGame.exe", "DyingLightGame.", "wine64-preloader"}), "game is not");
  expect(!is_helper(Identity{"", "", ""}), "unknown is not a helper");
  expect(label(Identity{"", "DyingLightGame.", "wine64-preloader"}) == "DyingLightGame.", "label falls back");
}

void test_parse_clamped() {
  using pupshade::parse_clamped;
  expect(parse_clamped("0.5", 0, 1) == 0.5f, "plain value");
  expect(parse_clamped("7", 0, 1) == 1.0f, "clamped high");
  expect(parse_clamped("-3", -1, 1) == -1.0f, "clamped low");
  expect(!parse_clamped("abc", 0, 1).has_value(), "rejects text");
  expect(!parse_clamped("0.5x", 0, 1).has_value(), "rejects trailing junk");
  expect(!parse_clamped("", 0, 1).has_value(), "rejects empty");
  expect(!parse_clamped("nan", 0, 1).has_value(), "rejects nan");
}

void test_press_detector() {
  pupshade::PressDetector detector;
  expect(!detector.update(false), "idle");
  expect(detector.update(true), "press fires");
  expect(!detector.update(true), "held does not repeat");
  expect(!detector.update(false), "release does not fire");
  expect(detector.update(true), "second press fires");
}

void test_keybind() {
  using pupshade::keybind::Binding;
  using pupshade::keybind::label;
  using pupshade::keybind::parse;
  using pupshade::keybind::to_string;
  namespace kb = pupshade::keybind;
  expect(parse("Home") == Binding{0, "Home"}, "plain key");
  expect(parse("ctrl+F10") == Binding{kb::kCtrl, "F10"}, "modifier is case-insensitive");
  expect(parse(" Shift + Alt + a ") == Binding{kb::kShift | kb::kAlt, "a"}, "spaces and two modifiers");
  expect(parse("Control+Win+x") == Binding{kb::kCtrl | kb::kSuper, "x"}, "modifier aliases");
  expect(!parse("").has_value(), "empty");
  expect(!parse("Ctrl+").has_value(), "modifier with no key");
  expect(!parse("Ctrl").has_value(), "modifier alone");
  expect(!parse("Ctrl+Ctrl+a").has_value(), "repeated modifier");
  expect(!parse("Hyper+a").has_value(), "unknown modifier");
  expect(!parse("a\"b").has_value(), "quote in key name");
  expect(!parse("a b").has_value(), "space in key name");
  expect(to_string(Binding{kb::kAlt | kb::kCtrl, "F1"}) == "Ctrl+Alt+F1", "canonical modifier order");
  expect(parse(to_string(Binding{kb::kSuper | kb::kShift, "Prior"})) ==
             Binding{kb::kSuper | kb::kShift, "Prior"},
         "round trip");
  expect(label(Binding{kb::kCtrl, "Prior"}) == "Ctrl + Page Up", "label prettifies");
  expect(label(Binding{0, "a"}) == "A", "label capitalises letters");
  expect(kb::is_reserved(Binding{0, "Escape"}), "Escape is reserved");
  expect(!kb::is_reserved(Binding{kb::kCtrl, "Escape"}), "Ctrl+Escape is not");
}

void test_settings_parse() {
  using pupshade::settings::parse;
  using pupshade::settings::Settings;
  const Settings base;
  auto parsed = parse(
      "[clarity]\nsharpen = 0.25\nvibrance = -2\n[keys]\nmenu = \"Ctrl+F10\"\n"
      "[effects]\nenabled = false\n",
      base);
  expect(parsed.error.empty(), "valid file has no error");
  expect(parsed.settings.sharpen == 0.25f, "sharpen read");
  expect(parsed.settings.vibrance == -1.0f, "vibrance clamped");
  expect(parsed.settings.menu_key.key == "F10" && parsed.settings.menu_key.mods != 0, "menu key read");
  expect(parsed.settings.effects_key == base.effects_key, "missing key keeps base");
  expect(!parsed.settings.effects, "effects read");

  expect(!base.clarity, "clarity is off by default");
  parsed = parse("[clarity]\nenabled = true\n", base);
  expect(parsed.error.empty() && parsed.settings.clarity, "clarity enabled read");
  parsed = parse("[clarity]\nsharpen = 1\n", base);
  expect(parsed.error.empty() && parsed.settings.sharpen == 1.0f, "integer accepted as number");

  parsed = parse("[clarity]\nsharpen = \"lots\"\nvibrance = 0.5\n", base);
  expect(parsed.error.starts_with("line 2:"), "bad value reports its line");
  expect(parsed.settings.sharpen == base.sharpen, "bad value keeps base");
  expect(parsed.settings.vibrance == 0.5f, "good values beside a bad one still apply");

  parsed = parse("[clarity\nsharpen = 0.1\n", base);
  expect(!parsed.error.empty() && parsed.settings == base, "syntax error rejects the whole file");

  parsed = parse("[keys]\nmenu = \"Escape\"\n", base);
  expect(!parsed.error.empty() && parsed.settings.menu_key == base.menu_key, "Escape refused");

  parsed = parse("[keys]\nmenu = \"Delete\"\n", base);
  expect(!parsed.error.empty() && parsed.settings.menu_key == base.menu_key, "duplicate hotkey refused");

  parsed = parse("[clarity]\nsharpness = 1\n[extra]\n", base);
  expect(parsed.error.empty() && parsed.unknown.size() == 2, "unknown keys reported, not fatal");
  expect(base.depth.reversed && !base.depth.upside_down, "depth defaults match ReShade.fxh");
  expect(!base.depth.enabled, "depth tracking is opt-in");
  expect(parse("[depth]\nenabled = true\n", base).settings.depth.enabled,
         "depth tracking can be switched on");
  parsed =
      parse("[hud]\nboxes = [[0.9, 0.9, 0.1, 0.8], [0.5, 0.5, 0.5, 0.6], [2, -1, 0.5, 0.5], \"x\"]\n", base);
  expect(parsed.settings.hud.boxes.size() == 2 && !parsed.error.empty(),
         "hud boxes read, flat or bad ones refused");
  expect(parsed.settings.hud.boxes[0] == pupshade::settings::HudBox{0.1f, 0.8f, 0.9f, 0.9f},
         "hud box edges ordered");
  expect(parsed.settings.hud.boxes[1] == pupshade::settings::HudBox{0.5f, 0.0f, 1.0f, 0.5f},
         "hud box clamped");
  parsed = parse("[depth]\nreversed = false\nfar_plane = 0\n", base);
  expect(parsed.error.empty() && !parsed.settings.depth.reversed && parsed.settings.depth.far_plane == 1.0f,
         "depth read; far_plane clamped to its range");

  Settings custom;
  custom.effects = false;
  custom.sharpen = 0.125f;
  custom.vibrance = -0.5f;
  custom.menu_key = {pupshade::keybind::kCtrl | pupshade::keybind::kShift, "F12"};
  custom.effects_key = {0, "Scroll_Lock"};
  custom.depth = {false, true, true, 250.5f};
  custom.hud = {false, {{0.0f, 0.75f, 0.25f, 1.0f}, {0.5f, 0.0f, 1.0f, 0.125f}}};
  parsed = parse(pupshade::settings::serialize(custom, "game.exe"), base);
  expect(parsed.error.empty() && parsed.settings == custom, "serialize round trips");
}

void test_settings_file() {
  namespace fs = std::filesystem;
  using pupshade::settings::File;
  using pupshade::settings::Settings;
  const fs::path dir = fs::temp_directory_path() / ("pupshade-unit-" + std::to_string(::getpid()));
  fs::remove_all(dir);
  File file(dir / "games" / "game.toml");

  // Stored, not literal: on i386 a float literal keeps x87 extended precision.
  const float saved_sharpen = 0.9f;
  const float edited_sharpen = 0.2f;
  Settings settings;
  expect(file.load(settings).empty() && settings == Settings{}, "missing file is fine");
  settings.sharpen = saved_sharpen;
  expect(file.save(settings, "game.exe").empty(), "save creates the directory");
  expect(!file.changed_on_disk(), "own save is not an outside change");

  Settings loaded;
  expect(file.load(loaded).empty() && loaded.sharpen == saved_sharpen, "load reads the save");

  std::ofstream(file.path()) << "[clarity]\nsharpen = 0.2  # edited by hand, longer than before\n";
  expect(file.changed_on_disk(), "outside edit is noticed");
  expect(file.load(loaded).empty() && loaded.sharpen == edited_sharpen, "outside edit is read");

  std::ofstream(file.path()) << std::string(1100 * 1024, '#');
  expect(!file.load(loaded).empty(), "oversized file refused");

  expect(pupshade::settings::game_file_name("DyingLightGame.exe") == "dyinglightgame.exe.toml", "file name");
  expect(pupshade::settings::game_file_name("../x") == "game.._x.toml", "no hidden or parent names");
  expect(pupshade::settings::game_file_name("") == "game.toml", "empty name");
  fs::remove_all(dir);
}

pupshade::fx::CompileOptions fx_options() {
  pupshade::fx::CompileOptions options;
  options.width = 1920;
  options.height = 1080;
  options.application = "DyingLightGame";
  return options;
}

void test_fx_two_pass() {
  namespace fx = pupshade::fx;
  const fx::CompileResult result = fx::compile(PUPSHADE_TEST_FX_DIR "/two_pass.fx", fx_options());
  expect(result.effect.has_value(), "two_pass.fx compiles");
  if (!result.effect) {
    std::fprintf(stderr, "%s", result.errors.c_str());
    return;
  }
  const fx::CompiledEffect& effect = *result.effect;
  expect(!effect.uses_depth, "two_pass.fx does not use depth");
  expect(effect.module.techniques.size() == 1, "one technique");
  expect(effect.module.techniques[0].passes.size() == 2, "two passes");
  expect(effect.module.techniques[0].passes[0].render_target_names[0] == "V__HalfTex",
         "pass 1 renders to HalfTex");
  expect(effect.module.uniforms.size() == 3, "three uniforms");
  bool found_half = false;
  for (const reshadefx::texture& texture : effect.module.textures) {
    if (texture.unique_name == "V__HalfTex") found_half = texture.width == 960 && texture.height == 540;
  }
  expect(found_half, "BUFFER_WIDTH/HEIGHT reach texture sizes");
  for (const auto& [entry_point, type] : effect.module.entry_points) {
    const fx::Shader* shader = effect.find_shader(entry_point);
    expect(shader != nullptr && !shader->spirv.empty() && shader->spirv[0] == 0x07230203,
           "every entry point has SPIR-V");
  }
}

void test_fx_depth_and_errors() {
  namespace fx = pupshade::fx;
  const fx::CompileResult depth = fx::compile(PUPSHADE_TEST_FX_DIR "/depth.fx", fx_options());
  expect(depth.effect && depth.effect->uses_depth, "depth.fx is flagged as needing depth");

  const fx::CompileResult broken = fx::compile(PUPSHADE_TEST_FX_DIR "/broken.fx", fx_options());
  expect(!broken.effect, "broken.fx fails");
  expect(broken.errors.find("undefined_thing") != std::string::npos, "error names the bad identifier");

  const fx::CompileResult missing = fx::compile(PUPSHADE_TEST_FX_DIR "/nope.fx", fx_options());
  expect(!missing.effect && !missing.errors.empty(), "missing file reports an error");

  const fx::CompileResult bom = fx::compile_source(
      "\xEF\xBB\xBF#include \"common.fxh\"\n"
      "float4 P(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return 1; }\n"
      "technique T { pass { VertexShader = PostProcessVS; PixelShader = P; } }\n",
      PUPSHADE_TEST_FX_DIR "/inline.fx", fx_options());
  expect(bom.effect.has_value(), "a UTF-8 byte order mark is skipped");

  fx::CompileOptions with_macro = fx_options();
  with_macro.macros = {{"FORCE_FAIL", "1"}};
  const fx::CompileResult macro =
      fx::compile_source("#if FORCE_FAIL\n#error \"user macro\"\n#endif\n", "inline.fx", with_macro);
  expect(!macro.effect && macro.errors.find("user macro") != std::string::npos,
         "user macros reach the source");
}

void test_fx_uniforms() {
  namespace fx = pupshade::fx;
  const fx::CompileResult result = fx::compile(PUPSHADE_TEST_FX_DIR "/uniforms.fx", fx_options());
  expect(result.effect.has_value(), "uniforms.fx compiles");
  if (!result.effect) {
    std::fprintf(stderr, "%s", result.errors.c_str());
    return;
  }
  fx::Uniforms u(result.effect->module);
  const int mode = u.find("Mode");
  const int enabled = u.find("Enabled");
  const int offset = u.find("Offset");
  const int weights = u.find("Weights");
  const int mat = u.find("Mat");
  const int frames = u.find("Frames");
  const int wiggle = u.find("Wiggle");
  const int hidden = u.find("Hidden");
  expect(mode >= 0 && enabled >= 0 && offset >= 0 && weights >= 0 && mat >= 0 && frames >= 0 && wiggle >= 0 &&
             hidden >= 0,
         "all uniforms are listed");
  if (failures > 0) return;
  const auto& infos = u.infos();
  expect(
      infos[mode].ui == fx::UiType::kCombo && infos[mode].items.size() == 3 && infos[mode].items[2] == "Hard",
      "combo items are split");
  expect(u.get(mode) == std::vector<float>{2.0f}, "int default");
  expect(infos[enabled].ui == fx::UiType::kCheckbox && infos[enabled].label == "Enable",
         "bool is a checkbox");
  expect(u.get(enabled) == std::vector<float>{1.0f}, "bool default");
  const float quarter = 0.25f;
  expect(infos[offset].ui_step == 0.01f || infos[offset].ui_step > 0.0f, "ui_step read");
  expect(u.get(offset).size() == 2 && u.get(offset)[0] == quarter, "vector default");
  expect(u.get(weights) == std::vector<float>{1.0f, 2.0f, 3.0f}, "array default survives 16-byte stride");
  expect(u.get(mat).size() == 9 && u.get(mat)[4] == 5.0f && u.get(mat)[8] == 9.0f, "matrix default");
  expect(!infos[frames].editable() && !infos[hidden].editable() && infos[offset].editable(),
         "editable flags");

  const float new_offset[] = {0.75f, 0.5f};
  u.set(offset, new_offset);
  expect(u.get(offset)[0] == new_offset[0] && !u.is_default(offset), "set changes value");
  const float bad[] = {NAN, 0.0f};
  u.set(offset, bad);
  expect(u.get(offset)[0] == new_offset[0], "non-finite values are ignored");
  u.reset(offset);
  expect(u.is_default(offset), "reset restores the default");
  const float rounded[] = {1.6f};
  u.set(mode, rounded);
  expect(u.get(mode)[0] == 2.0f, "ints round");

  fx::FrameInfo frame;
  frame.frame_count = 41;
  frame.frame_time_ms = 100.0f;
  u.update_sources(frame);
  expect(u.get(frames)[0] == 41.0f, "framecount source");
  const float wiggle_value = u.get(wiggle)[0];
  const float expected_wiggle = 0.2f;
  expect(std::fabs(wiggle_value - expected_wiggle) < 1e-4f, "pingpong advances by step * time");
  expect(u.data().size() % 16 == 0 && !u.data().empty(), "block is 16-byte sized");
}

void test_fx_settings() {
  using pupshade::settings::FxEntry;
  using pupshade::settings::parse;
  using pupshade::settings::Settings;
  const Settings base;
  auto parsed = parse(
      "[fx]\n"
      "preset = \"Cozy\"\n"
      "chain = [ { file = \"SweetFX/Vibrance.fx\", technique = \"\" },\n"
      "          { file = \"SMAA.fx\", technique = \"SMAA\", enabled = false } ]\n"
      "[fx.values.\"SweetFX/Vibrance.fx\"]\n"
      "Vibrance = 0.25\n"
      "VibranceRGBBalance = [1, 0.5, 2]\n"
      "Enabled = true\n",
      base);
  expect(parsed.error.empty(), "fx table parses");
  const auto& fx = parsed.settings.fx;
  expect(fx.preset == "Cozy", "preset name read");
  expect(fx.chain && fx.chain->size() == 2 && (*fx.chain)[1] == FxEntry{"SMAA.fx", "SMAA", false},
         "chain read");
  const auto& values = fx.values.at("SweetFX/Vibrance.fx");
  expect(values.at("Vibrance") == std::vector<float>{0.25f}, "scalar value");
  expect(values.at("VibranceRGBBalance") == std::vector<float>{1.0f, 0.5f, 2.0f}, "list value");
  expect(values.at("Enabled") == std::vector<float>{1.0f}, "bool value");

  Settings with_fx = parsed.settings;
  with_fx.fx.values["Odd \"name\".fx"]["X"] = {-1.5f};
  auto round = parse(pupshade::settings::serialize(with_fx, "game.exe"), base);
  expect(round.error.empty() && round.settings == with_fx, "fx settings round trip, with quotes in names");

  auto layered = parse("[fx.values.\"SweetFX/Vibrance.fx\"]\nVibrance = 0.5\n", parsed.settings);
  expect(layered.settings.fx.chain == fx.chain, "a file without chain keeps the earlier chain");
  expect(layered.settings.fx.values.at("SweetFX/Vibrance.fx").at("Vibrance") == std::vector<float>{0.5f} &&
             layered.settings.fx.values.at("SweetFX/Vibrance.fx").count("Enabled") == 1,
         "values merge key by key");

  auto bad =
      parse("[fx]\nchain = [ { technique = \"x\" } ]\n[fx.values.\"a.fx\"]\nY = \"no\"\nZ = nan\n", base);
  expect(!bad.error.empty() && bad.settings.fx.chain && bad.settings.fx.chain->empty(),
         "entry without file refused");
  expect(bad.settings.fx.values["a.fx"].empty(), "text and NaN values refused");

  expect(!pupshade::settings::preset_path("../../etc").has_value() ||
             pupshade::settings::preset_path("../../etc")->filename() == "etc.toml",
         "preset names cannot leave the presets folder");
  expect(!pupshade::settings::preset_path("///").has_value(), "empty preset name refused");
}

void test_fx_presets_and_catalog() {
  namespace fs = std::filesystem;
  namespace st = pupshade::settings;
  const fs::path dir = fs::temp_directory_path() / ("pupshade-fx-" + std::to_string(::getpid()));
  fs::remove_all(dir);
  const char* old_config = std::getenv("XDG_CONFIG_HOME");
  const char* old_data = std::getenv("XDG_DATA_HOME");
  const std::string saved_config = old_config ? old_config : "";
  const std::string saved_data = old_data ? old_data : "";
  setenv("XDG_CONFIG_HOME", (dir / "config").c_str(), 1);
  setenv("XDG_DATA_HOME", (dir / "data").c_str(), 1);

  st::FxSettings fx;
  fx.chain = std::vector<st::FxEntry>{{"Vibrance.fx", "", true}};
  fx.values["Vibrance.fx"]["Vibrance"] = {0.5f};
  expect(st::save_preset("Cozy evening", fx).empty(), "preset saves");
  expect(st::list_presets() == std::vector<std::string>{"Cozy evening"}, "preset listed");
  st::FxSettings loaded;
  expect(st::load_preset("Cozy evening", loaded).empty(), "preset loads");
  expect(loaded.chain == fx.chain && loaded.values == fx.values && loaded.preset == "Cozy evening",
         "preset round trips and names itself");
  expect(!st::load_preset("missing", loaded).empty(), "missing preset reports an error");

  // Shader folders: game pack first, then the user's own; names are relative.
  const fs::path game = dir / "game";
  fs::create_directories(game / "reshade-shaders" / "Shaders" / "SweetFX");
  fs::create_directories(game / "reshade-shaders" / "Textures");
  fs::create_directories(dir / "data" / "pupshade" / "shaders");
  std::ofstream(game / "reshade-shaders" / "Shaders" / "SweetFX" / "Vibrance.fx") << "\n";
  std::ofstream(game / "reshade-shaders" / "Shaders" / "ReShade.fxh") << "\n";
  std::ofstream(dir / "data" / "pupshade" / "shaders" / "Mine.FX") << "\n";
  std::ofstream(dir / "data" / "pupshade" / "shaders" / "sweetfx_vibrance.txt") << "\n";
  const pupshade::fx::Catalog catalog = pupshade::fx::scan(pupshade::fx::default_roots(game));
  expect(catalog.files.size() == 2 && catalog.files[0].name == "Mine.FX" &&
             catalog.files[1].name == "SweetFX/Vibrance.fx",
         "catalog lists .fx files by relative name, sorted");
  expect(catalog.resolve("sweetfx/vibrance.fx").has_value(), "names resolve case-insensitively");
  expect(!catalog.resolve("Nope.fx").has_value(), "unknown name does not resolve");
  expect(catalog.include_dirs.size() == 3, "every shader folder is an include path");
  expect(!catalog.texture_dirs.empty() && catalog.texture_dirs[0] == game / "reshade-shaders" / "Textures",
         "texture folders come first");

  setenv("XDG_CONFIG_HOME", saved_config.c_str(), 1);
  setenv("XDG_DATA_HOME", saved_data.c_str(), 1);
  if (!old_config) unsetenv("XDG_CONFIG_HOME");
  if (!old_data) unsetenv("XDG_DATA_HOME");
  fs::remove_all(dir);
}

/// A tiny Xcursor file: one `side`x`side` picture per size in `sizes`, each
/// pixel half-transparent red (premultiplied 0x80800000), hotspot (1, 2).
std::vector<uint8_t> make_xcursor(std::initializer_list<uint32_t> sizes, uint32_t side) {
  std::vector<uint8_t> out;
  const auto put = [&out](uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
  };
  out.insert(out.end(), {'X', 'c', 'u', 'r'});
  put(16);
  put(0x10000);
  put(static_cast<uint32_t>(sizes.size()));
  uint32_t position = 16 + 12 * static_cast<uint32_t>(sizes.size());
  for (uint32_t size : sizes) {
    put(0xfffd0002);
    put(size);
    put(position);
    position += 36 + side * side * 4;
  }
  for (uint32_t size : sizes) {
    for (uint32_t v : {36u, 0xfffd0002u, size, 1u, side, side, 1u, 2u, 0u}) put(v);
    for (uint32_t i = 0; i < side * side; ++i) put(0x80800000u);
  }
  return out;
}

void test_cursor_theme() {
  namespace fs = std::filesystem;
  namespace ct = pupshade::cursor_theme;
  const auto file = make_xcursor({24, 32}, 4);
  const auto image = ct::parse_xcursor(file, 30);
  expect(image && image->nominal_size == 32 && image->width == 4 && image->hot_x == 1 && image->hot_y == 2,
         "xcursor: picks the nearest size");
  expect(image && image->rgba[0] == 255 && image->rgba[1] == 0 && image->rgba[3] == 0x80,
         "xcursor: un-premultiplies to straight alpha");
  expect(!ct::parse_xcursor(std::span(file).first(file.size() - 1), 32), "xcursor: truncated file rejected");
  auto bad = file;
  bad[0] = 'Y';
  expect(!ct::parse_xcursor(bad, 24), "xcursor: wrong magic rejected");
  auto huge = make_xcursor({24}, 4);
  huge[16 + 12 + 16] = 0x00;  // width = 4 -> 0x10000 (byte 2 set below)
  huge[16 + 12 + 18] = 0x01;
  expect(!ct::parse_xcursor(huge, 24), "xcursor: oversized picture rejected");

  // A theme that has no arrow of its own inherits it.
  const fs::path dir = fs::temp_directory_path() / ("pupshade-cursor-" + std::to_string(::getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir / "Pink");
  fs::create_directories(dir / "Base/cursors");
  std::ofstream(dir / "Pink/index.theme") << "[Icon Theme]\nName=Pink\nInherits=Missing, Base\n";
  std::ofstream(dir / "Base/cursors/left_ptr", std::ios::binary)
      .write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
  const ct::Sources sources{.theme = "Pink", .size = 24, .icon_dirs = {dir}};
  static constexpr const char* kArrow[] = {"default", "left_ptr"};
  const auto arrow = ct::load(sources, kArrow, 24);
  expect(arrow && arrow->nominal_size == 24, "cursor theme: follows Inherits");
  static constexpr const char* kHand[] = {"pointer"};
  expect(!ct::load(sources, kHand, 24), "cursor theme: missing shape is nullopt");
  const ct::Sources escape{.theme = "../Base", .size = 24, .icon_dirs = {dir / "Pink"}};
  expect(!ct::load(escape, kArrow, 24), "cursor theme: names with a path are not followed");
  fs::remove_all(dir);
}

void test_anticheat() {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / ("pupshade-ac-" + std::to_string(::getpid()));
  fs::remove_all(root);
  const fs::path game = root / "steamapps/common/Game";
  const fs::path bin = game / "Binaries/Win64";
  fs::create_directories(bin);
  expect(!pupshade::anticheat::detect(bin), "anticheat: clean game");
  fs::create_directories(game / "EasyAntiCheat");
  const auto found = pupshade::anticheat::detect(bin);
  expect(found && found->name == "EasyAntiCheat" && found->where == game, "anticheat: EAC at the game root");
  fs::remove_all(game / "EasyAntiCheat");
  std::ofstream(bin / "BEClient_x64.DLL") << "";
  expect(pupshade::anticheat::detect(bin) && pupshade::anticheat::detect(bin)->name == "BattlEye",
         "anticheat: BattlEye, any case");
  fs::remove(bin / "BEClient_x64.DLL");
  fs::create_directories(root / "steamapps/common/EasyAntiCheat");  // outside the game: not ours
  expect(!pupshade::anticheat::detect(bin), "anticheat: stops at the game root");
  fs::remove_all(root);
}

}  // namespace

void test_shader_maker() {
  namespace maker = pupshade::maker;
  namespace fx = pupshade::fx;
  const auto compiles = [](const maker::Recipe& recipe, const char* what) {
    const fx::CompileResult result =
        fx::compile_source(maker::generate(recipe), "/tmp/maker.fx", fx_options());
    if (!result.effect)
      std::fprintf(stderr, "%s (%s):\n%s", what, recipe.name.c_str(), result.errors.c_str());
    expect(result.effect.has_value(), what);
    return result;
  };
  // Every node alone must compile: list blocks in a list, the rest wired into a small graph.
  maker::Recipe all{"Everything", {}};
  for (const maker::BlockDef& def : maker::blocks()) {
    maker::Recipe one = maker::to_graph({std::string(def.name), {}});
    const uint32_t game = one.blocks[0].id;
    maker::Block node = *maker::make_block(one, def.type);
    const size_t at = one.blocks.size();
    one.blocks.push_back(node);
    for (size_t p = 0; p < def.inputs.size(); ++p) {
      if (def.inputs[p].kind == maker::PortKind::Picture) {
        one.blocks[at].inputs[p] = static_cast<int32_t>(game);
      } else {
        maker::Block mask = *maker::make_block(one, "radial_mask");
        one.blocks[at].inputs[p] = static_cast<int32_t>(mask.id);
        one.blocks.push_back(mask);
      }
    }
    uint32_t result_id = node.id;
    if (def.output == maker::PortKind::Mask) {
      maker::Block mix = *maker::make_block(one, "mix");
      mix.inputs = {static_cast<int32_t>(game), maker::kUnlinked, static_cast<int32_t>(node.id)};
      result_id = mix.id;
      one.blocks.push_back(mix);
    }
    one.blocks[1].inputs = {static_cast<int32_t>(result_id)};  // the output node
    const fx::CompileResult result = compiles(one, "every maker node compiles on its own");
    expect(!result.effect || result.effect->uses_depth == (def.kind == maker::BlockKind::Depth),
           "only depth nodes read depth");
    if (maker::fits_list(def)) all.blocks.push_back(*maker::make_block(all, def.type));
  }
  all.blocks[1].enabled = false;
  all.blocks[3].values[0] = {0.25f, 0.5f, 1.0f};
  const std::string text = maker::generate(all);
  const fx::CompileResult result = fx::compile_source(text, "/tmp/all.fx", fx_options());
  if (!result.effect) std::fprintf(stderr, "%s", result.errors.c_str());
  expect(result.effect.has_value(), "all maker blocks compile together");
  expect(result.effect && result.effect->module.techniques.size() == 1 &&
             result.effect->module.techniques[0].passes.size() > 1,
         "blocks that read neighbours start new passes");
  const std::optional<maker::Recipe> back = maker::parse(text);
  expect(back && *back == all, "recipe round trips through the .fx file");
  expect(!maker::parse("technique T { pass { } }"), "other shaders are not maker recipes");

  // Lists and graphs convert both ways while they are one straight line.
  const maker::Recipe graph = maker::to_graph(all);
  expect(graph.graph && graph.blocks.size() == all.blocks.size() + 2,
         "a list becomes a graph with game and output");
  const std::optional<maker::Recipe> flat = maker::to_list(graph);
  expect(flat && flat->blocks.size() == all.blocks.size() && flat->blocks[2].id == all.blocks[2].id,
         "a straight graph becomes a list again");
  // A branch: tint and glow mixed through a brightness mask, with an edge mask reading the tint.
  maker::Recipe branched = maker::to_graph({"Branch", {}});
  const auto add = [&](const char* type) -> maker::Block& {
    branched.blocks.push_back(*maker::make_block(branched, type));
    return branched.blocks.back();
  };
  const int32_t game = static_cast<int32_t>(branched.blocks[0].id);
  const int32_t tint = static_cast<int32_t>(add("tint").id);
  branched.blocks.back().inputs = {game};
  const int32_t glow = static_cast<int32_t>(add("glow").id);
  branched.blocks.back().inputs = {tint};
  const int32_t edges = static_cast<int32_t>(add("edge_mask").id);
  branched.blocks.back().inputs = {tint};
  const int32_t bright = static_cast<int32_t>(add("bright_mask").id);
  branched.blocks.back().inputs = {game};
  const int32_t both = static_cast<int32_t>(add("combine_mask").id);
  branched.blocks.back().inputs = {bright, edges};
  const int32_t mix = static_cast<int32_t>(add("mix").id);
  branched.blocks.back().inputs = {tint, glow, both};
  branched.blocks[1].inputs = {mix};
  const fx::CompileResult branch_result = compiles(branched, "a branched graph compiles");
  expect(branch_result.effect && branch_result.effect->module.techniques[0].passes.size() == 2,
         "the picture glow and edges read gets one texture pass");
  expect(!maker::to_list(branched), "a branched graph is not a list");
  const std::optional<maker::Recipe> branch_back = maker::parse(maker::generate(branched));
  expect(branch_back && *branch_back == branched, "graphs round trip through the .fx file");
  expect(!maker::can_link(branched, static_cast<uint32_t>(mix), static_cast<uint32_t>(tint), 0),
         "links that would loop are refused");
  expect(!maker::can_link(branched, static_cast<uint32_t>(bright), static_cast<uint32_t>(glow), 0),
         "a mask can't feed a picture input");
  expect(maker::can_link(branched, static_cast<uint32_t>(game), static_cast<uint32_t>(glow), 0),
         "rewiring to the game picture is fine");
  // A loop written by hand is cut, not followed forever; switched-off nodes pass through.
  maker::Recipe looped = branched;
  looped.blocks[2].inputs = {mix};
  looped.blocks[3].enabled = false;
  compiles(looped, "a looped graph still compiles");

  // Empty recipe: still a valid shader that leaves the picture alone.
  expect(fx::compile_source(maker::generate({"Nothing", {}}), "/tmp/n.fx", fx_options()).effect.has_value(),
         "an empty recipe compiles");
  // Ids stay unique and uniform names follow them.
  maker::Recipe r{"x", {}};
  r.blocks.push_back(*maker::make_block(r, "tint"));
  r.blocks.push_back(*maker::make_block(r, "tint"));
  expect(r.blocks[0].id != r.blocks[1].id, "new blocks get fresh ids");
  expect(!maker::make_block(r, "nope"), "unknown block types are refused");
  expect(maker::clean_name("  My   Sha/der!  ") == "My Shader", "names are cleaned for files");
  expect(maker::clean_name("///").empty(), "unusable names are empty");
}

void test_shader_maker_files() {
  namespace fs = std::filesystem;
  namespace mk = pupshade::maker;
  const fs::path dir = fs::temp_directory_path() / ("pupshade-maker-" + std::to_string(::getpid()));
  fs::remove_all(dir);
  const char* old_data = std::getenv("XDG_DATA_HOME");
  const std::string saved_data = old_data ? old_data : "";
  setenv("XDG_DATA_HOME", dir.c_str(), 1);

  mk::Recipe recipe{"Rainy night", {}};
  if (auto block = mk::make_block(recipe, "tint")) recipe.blocks.push_back(*block);
  expect(mk::save(recipe).empty(), "a made shader saves");
  expect(mk::list().size() == 1 && mk::list()[0].name == "Rainy night", "it is listed");
  {
    std::ofstream out(mk::folder() / "Mine.fx");
    out << "float4 PS() : SV_Target { return 0; }\n";
  }
  expect(!mk::remove("Mine").empty() && fs::exists(mk::folder() / "Mine.fx"),
         "a hand-written shader is never deleted");
  expect(!mk::remove("../Rainy night").empty(), "names with paths are refused");
  expect(mk::remove("Rainy night").empty() && mk::list().empty(), "a made shader deletes");
  expect(!mk::remove("Rainy night").empty(), "deleting twice reports it");

  setenv("XDG_DATA_HOME", saved_data.c_str(), 1);
  if (!old_data) unsetenv("XDG_DATA_HOME");
  fs::remove_all(dir);
}

/// Presets in presets/ ship with the install: each must load, name shaders that ship
/// too, and set only uniforms those shaders have (a typo would silently do nothing).
void test_bundled_presets() {
  namespace fs = std::filesystem;
  namespace st = pupshade::settings;
  const fs::path root = PUPSHADE_SOURCE_DIR;
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(root / "presets")) {
    if (entry.path().extension() != ".toml") continue;
    ++count;
    std::ifstream in(entry.path());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const st::ParsedPreset preset = st::parse_preset(text);
    if (!preset.error.empty()) std::fprintf(stderr, "%s: %s\n", entry.path().c_str(), preset.error.c_str());
    expect(preset.error.empty() && preset.fx.chain && !preset.fx.chain->empty(), "bundled presets load");
    for (const st::FxEntry& e : preset.fx.chain.value_or(std::vector<st::FxEntry>{})) {
      const fs::path shader = root / "shaders" / e.file;
      expect(fs::exists(shader), "bundled presets use bundled shaders");
      std::ifstream source(shader);
      const std::string code((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
      const auto result = pupshade::fx::compile_source(code, shader.string(), fx_options());
      expect(result.effect.has_value(), "bundled preset shaders compile");
      if (!result.effect) continue;
      const auto values = preset.fx.values.find(e.file);
      if (values == preset.fx.values.end()) continue;
      for (const auto& [name, v] : values->second) {
        const auto& uniforms = result.effect->module.uniforms;
        const bool known =
            std::any_of(uniforms.begin(), uniforms.end(), [&](const auto& u) { return u.name == name; });
        if (!known) std::fprintf(stderr, "%s: no uniform %s\n", e.file.c_str(), name.c_str());
        expect(known, "bundled preset values name real uniforms");
      }
    }
  }
  expect(count > 0, "there are bundled presets");
}

int main() {
  test_log_levels();
  test_base_name();
  test_helpers();
  test_parse_clamped();
  test_press_detector();
  test_keybind();
  test_settings_parse();
  test_settings_file();
  test_fx_two_pass();
  test_fx_depth_and_errors();
  test_fx_uniforms();
  test_fx_settings();
  test_fx_presets_and_catalog();
  test_cursor_theme();
  test_anticheat();
  test_shader_maker();
  test_shader_maker_files();
  test_bundled_presets();
  if (failures == 0) std::puts("all unit tests passed");
  return failures == 0 ? 0 : 1;
}
