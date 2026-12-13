#include "process.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace pupshade::process {
namespace {

// Matched case-insensitively against each name of the process.
constexpr std::array<std::string_view, 10> kHelpers = {
    "gamescope",      "gamescopereaper", "xalia.exe",    "steamwebhelper", "explorer.exe",
    "winedevice.exe", "services.exe",    "plugplay.exe", "rpcss.exe",      "conhost.exe",
};

bool equals_ignore_case(std::string_view a, std::string_view b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
    return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
  });
}

bool is_helper_name(std::string_view name) {
  return std::any_of(kHelpers.begin(), kHelpers.end(),
                     [&](std::string_view helper) { return equals_ignore_case(name, helper); });
}

std::string read_first_line(const char* path, char terminator) {
  std::ifstream in(path, std::ios::binary);
  std::string line;
  std::getline(in, line, terminator);
  return line;
}

}  // namespace

std::string_view base_name(std::string_view path) {
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

Identity current() {
  Identity id;
  id.argv0 = std::string(base_name(read_first_line("/proc/self/cmdline", '\0')));
  id.comm = read_first_line("/proc/self/comm", '\n');
  std::error_code error;
  const auto exe = std::filesystem::read_symlink("/proc/self/exe", error);
  if (!error) {
    id.exe = std::string(base_name(exe.string()));
  }
  return id;
}

bool is_helper(const Identity& identity) {
  return is_helper_name(identity.argv0) || is_helper_name(identity.comm) || is_helper_name(identity.exe);
}

std::string_view label(const Identity& identity) {
  if (!identity.argv0.empty()) return identity.argv0;
  if (!identity.comm.empty()) return identity.comm;
  return identity.exe;
}

}  // namespace pupshade::process
