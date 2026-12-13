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

cat <<MSG

PupShade installed to $prefix.
Enable it per game in Steam: Properties > General > Launch Options:

    PUPSHADE=1 %command%

Log to a file while testing:

    PUPSHADE=1 PUPSHADE_LOG_FILE=/tmp/pupshade.log %command%
MSG
