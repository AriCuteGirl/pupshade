#!/usr/bin/env bash
# Installs (or removes) the PupShade input helper for one Proton game.
#
# The helper is a small Windows DLL that keeps the mouse and keyboard away from
# the game while the PupShade menu is open (DirectInput and raw input never
# pass through X, so the Linux layer alone cannot block them). It is loaded as
# dinput8.dll from the game's folder and forwards everything to Wine's own
# dinput8.
#
# Usage: scripts/install-helper.sh "<folder with the game's .exe>" [--uninstall]
# Then add WINEDLLOVERRIDES=dinput8=n,b to the game's launch options.
set -euo pipefail

usage() {
  echo "usage: $0 <folder containing the game's .exe> [--uninstall]" >&2
  exit 2
}
[[ $# -ge 1 && $# -le 2 ]] || usage
game_dir=$1
mode=${2:-install}
[[ "$mode" == install || "$mode" == --uninstall ]] || usage
[[ -d "$game_dir" ]] || { echo "error: '$game_dir' is not a folder" >&2; exit 1; }

target="$game_dir/dinput8.dll"
marker="PupShade input helper"
is_ours() { [[ -f "$1" ]] && grep -aq "$marker" "$1"; }

if [[ "$mode" == --uninstall ]]; then
  if is_ours "$target"; then
    rm -- "$target"
    echo "Removed the PupShade input helper from $game_dir."
    echo "You can drop WINEDLLOVERRIDES=dinput8=n,b from the launch options."
  else
    echo "No PupShade input helper in $game_dir; nothing removed."
  fi
  exit 0
fi

# 64 or 32-bit game? Read the PE machine field of the .exe files in the folder.
arch=""
shopt -s nullglob nocaseglob
for exe in "$game_dir"/*.exe; do
  pe_offset=$(od -An -tu4 -j60 -N4 "$exe" 2>/dev/null | tr -d ' ') || continue
  [[ -n "$pe_offset" ]] || continue
  machine=$(od -An -tx2 -j$((pe_offset + 4)) -N2 "$exe" 2>/dev/null | tr -d ' ')
  case "$machine" in
    8664) arch=x86_64; break ;;
    014c) arch=x86 ;;
  esac
done
shopt -u nullglob nocaseglob
if [[ -z "$arch" ]]; then
  echo "error: no Windows .exe found in '$game_dir'. Pass the folder that contains the game's .exe." >&2
  exit 1
fi

prefix="${PREFIX:-$HOME/.local}"
source_dll="$prefix/share/pupshade/helper/$arch/dinput8.dll"
if [[ ! -f "$source_dll" ]]; then
  echo "error: $source_dll is missing. Run scripts/install-user.sh with MinGW installed" >&2
  echo "       (Arch: mingw-w64-gcc, Debian/Ubuntu: mingw-w64, Fedora: mingw64-gcc-c++ mingw32-gcc-c++)." >&2
  exit 1
fi
if [[ -e "$target" ]] && ! is_ours "$target"; then
  echo "error: $target already exists and is not PupShade's (another mod?). Not replacing it." >&2
  exit 1
fi

install -m 0644 -- "$source_dll" "$target"
cat <<MSG
Installed the PupShade input helper ($arch) into $game_dir.

Add this to the front of the game's launch options:

    WINEDLLOVERRIDES=dinput8=n,b

for example:

    WINEDLLOVERRIDES=dinput8=n,b PUPSHADE=1 %command%

Remove it again with: $0 "$game_dir" --uninstall
MSG
