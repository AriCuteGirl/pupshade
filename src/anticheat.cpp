#include "anticheat.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <string_view>

namespace pupshade::anticheat {
namespace {

constexpr int kMaxLevels = 4;
constexpr int kMaxEntries = 4096;  // per folder; game folders are small at their top levels

struct Marker {
  std::string_view file;  // lowercase
  std::string_view name;
};

// Folders and launchers the two big kernel-level anti-cheats install next to a game.
constexpr std::array kMarkers = {
    Marker{"easyanticheat", "EasyAntiCheat"},
    Marker{"easyanticheat_eos", "EasyAntiCheat"},
    Marker{"easyanticheat_x64.dll", "EasyAntiCheat"},
    Marker{"easyanticheat_x86.dll", "EasyAntiCheat"},
    Marker{"start_protected_game.exe", "EasyAntiCheat"},
    Marker{"battleye", "BattlEye"},
    Marker{"beclient_x64.dll", "BattlEye"},
    Marker{"beclient.dll", "BattlEye"},
    Marker{"beservice_x64.exe", "BattlEye"},
    Marker{"beservice.exe", "BattlEye"},
};

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

std::optional<Finding> scan_folder(const std::filesystem::path& dir) {
  std::error_code error;
  std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied,
                                         error);
  int seen = 0;
  for (; !error && it != std::filesystem::directory_iterator() && seen < kMaxEntries;
       it.increment(error), ++seen) {
    const std::string name = lower(it->path().filename().string());
    for (const Marker& marker : kMarkers) {
      if (name == marker.file) return Finding{std::string(marker.name), dir};
    }
  }
  return std::nullopt;
}

}  // namespace

std::optional<Finding> detect(const std::filesystem::path& game_dir) {
  if (game_dir.empty()) return std::nullopt;
  std::filesystem::path dir = game_dir;
  for (int level = 0; level < kMaxLevels && !dir.empty(); ++level) {
    if (auto found = scan_folder(dir)) return found;
    const std::filesystem::path parent = dir.parent_path();
    // The game's root is the folder right inside steamapps/common: stop there.
    if (parent == dir || lower(parent.filename().string()) == "common") break;
    dir = parent;
  }
  return std::nullopt;
}

bool allowed_by_user() {
  const char* value = std::getenv("PUPSHADE_ALLOW_ANTICHEAT");
  return value != nullptr && std::string_view(value) == "1";
}

}  // namespace pupshade::anticheat
