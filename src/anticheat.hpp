#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace pupshade::anticheat {

/// What was found and where, e.g. "EasyAntiCheat in /games/X".
struct Finding {
  std::string name;
  std::filesystem::path where;
};

/// Looks for EasyAntiCheat or BattlEye files in `game_dir` and the folders above
/// it, up to the game's root (the folder inside steamapps/common) or four levels.
/// Only names are compared; nothing is opened or run.
std::optional<Finding> detect(const std::filesystem::path& game_dir);

/// True when the user set PUPSHADE_ALLOW_ANTICHEAT=1 to run anyway.
bool allowed_by_user();

}  // namespace pupshade::anticheat
