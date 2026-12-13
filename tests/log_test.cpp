#include <cstdio>

#include "log.hpp"

using pupshade::log::Level;
using pupshade::log::parse_level;

int main() {
  int failures = 0;
  auto expect = [&](bool ok, const char* what) {
    if (!ok) {
      std::fprintf(stderr, "FAIL: %s\n", what);
      ++failures;
    }
  };
  expect(parse_level("error") == Level::Error, "error parses");
  expect(parse_level("warn") == Level::Warn, "warn parses");
  expect(parse_level("info") == Level::Info, "info parses");
  expect(parse_level("debug") == Level::Debug, "debug parses");
  expect(!parse_level("DEBUG").has_value(), "levels are case-sensitive");
  expect(!parse_level("").has_value(), "empty is rejected");
  expect(Level::Error < Level::Debug, "error is the most severe");
  return failures == 0 ? 0 : 1;
}
