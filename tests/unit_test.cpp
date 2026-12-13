// Fast tests for the layer's pure logic: no Vulkan, no X11.

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>

#include "config.hpp"
#include "fx_compiler.hpp"
#include "input.hpp"
#include "keybind.hpp"
#include "log.hpp"
#include "process.hpp"
#include "settings.hpp"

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

  Settings custom;
  custom.effects = false;
  custom.sharpen = 0.125f;
  custom.vibrance = -0.5f;
  custom.menu_key = {pupshade::keybind::kCtrl | pupshade::keybind::kShift, "F12"};
  custom.effects_key = {0, "Scroll_Lock"};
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

  std::ofstream(file.path()) << std::string(70 * 1024, '#');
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
  expect(effect.module.techniques[0].passes[0].render_target_names[0] == "V__HalfTex", "pass 1 renders to HalfTex");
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
  const fx::CompileResult macro = fx::compile_source("#if FORCE_FAIL\n#error \"user macro\"\n#endif\n",
                                                     "inline.fx", with_macro);
  expect(!macro.effect && macro.errors.find("user macro") != std::string::npos, "user macros reach the source");
}

}  // namespace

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
  if (failures == 0) std::puts("all unit tests passed");
  return failures == 0 ? 0 : 1;
}
