// Fast tests for the layer's pure logic: no Vulkan, no X11.

#include <cstdio>
#include <string_view>

#include "config.hpp"
#include "hotkey.hpp"
#include "log.hpp"
#include "process.hpp"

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

}  // namespace

int main() {
  test_log_levels();
  test_base_name();
  test_helpers();
  test_parse_clamped();
  test_press_detector();
  if (failures == 0) std::puts("all unit tests passed");
  return failures == 0 ? 0 : 1;
}
