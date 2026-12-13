#!/usr/bin/env bash
# Builds PupShade for 64-bit and 32-bit games and installs it for the current
# user (default prefix ~/.local). No root needed; nothing outside the prefix is
# touched. Re-run it after pulling to update.
#
# Env: PREFIX (default ~/.local), BUILD_DIR (default ./build), SKIP_32BIT=1
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
prefix="${PREFIX:-$HOME/.local}"
build="${BUILD_DIR:-$root/build}"

need() {
  if ! command -v "$1" >/dev/null 2>&1; then
    echo "error: '$1' not found. Install $2 first." >&2
    exit 1
  fi
}
need meson "meson (1.0 or newer)"
need ninja "ninja"
need g++ "g++ (GCC 13 or newer)"
need glslangValidator "glslang (Arch: glslang, Debian/Ubuntu: glslang-tools, Fedora: glslang)"

build_arch() {
  local dir=$1
  shift
  if [[ -f "$dir/build.ninja" ]]; then
    meson configure "$dir" --prefix "$prefix" >/dev/null
  else
    meson setup "$dir" --prefix "$prefix" --buildtype release "$@"
  fi
  meson compile -C "$dir"
  meson install -C "$dir" --quiet
}

build_arch "$build/x86_64" --libdir lib

if [[ "${SKIP_32BIT:-0}" == 1 ]]; then
  echo "note: SKIP_32BIT=1, 32-bit games will not load PupShade." >&2
elif echo 'int main() {}' | g++ -m32 -x c++ - -o /dev/null 2>/dev/null; then
  build_arch "$build/i386" --cross-file "$root/cross/i386-linux.ini" --libdir lib32
else
  echo "warning: no 32-bit C++ toolchain (Arch: lib32-gcc-libs, Debian/Ubuntu: g++-multilib, Fedora: libstdc++-devel.i686 glibc-devel.i686)." >&2
  echo "         Skipping the 32-bit layer; 32-bit games will not load PupShade." >&2
fi

# The Windows-side input helper (helper/), for Proton games. Optional: it needs MinGW.
helper_built=0
if command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
  build_arch "$build/helper-x86_64" --cross-file "$root/cross/mingw-x86_64.ini" "$root/helper"
  helper_built=1
  if command -v i686-w64-mingw32-g++ >/dev/null 2>&1; then
    build_arch "$build/helper-i686" --cross-file "$root/cross/mingw-i686.ini" "$root/helper"
  fi
else
  echo "note: MinGW not found (Arch: mingw-w64-gcc, Debian/Ubuntu: mingw-w64); skipping the input helper." >&2
  echo "      Without it, some Proton games still see the mouse while the menu is open." >&2
fi

# Bundled presets go to the user's preset folder, but never over a file that is
# already there: the player may have changed it.
presets="${XDG_CONFIG_HOME:-$HOME/.config}/pupshade/presets"
mkdir -p "$presets"
for preset in "$root"/presets/*.toml; do
  [[ -e "$preset" ]] || continue
  target="$presets/$(basename "$preset")"
  if [[ ! -e "$target" ]]; then
    cp "$preset" "$target"
    echo "added preset: $(basename "$preset" .toml)"
  fi
done

cat <<MSG

PupShade installed to $prefix.
Enable it per game in Steam: Properties > General > Launch Options:

    PUPSHADE=1 %command%

Log to a file while testing:

    PUPSHADE=1 PUPSHADE_LOG_FILE=/tmp/pupshade.log %command%
MSG
if [[ $helper_built == 1 ]]; then
  cat <<MSG

Menu input in Proton games: install the input helper into the game's folder,
then add WINEDLLOVERRIDES=dinput8=n,b to its launch options:

    $root/scripts/install-helper.sh "<folder with the game's .exe>"
MSG
fi
