#!/usr/bin/env bash
# Removes exactly the files install-user.sh installed, using Meson's own
# install log in each build directory.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="${BUILD_DIR:-$root/build}"

removed=0
for dir in "$build/x86_64" "$build/i386"; do
  if [[ -f "$dir/build.ninja" ]]; then
    ninja -C "$dir" uninstall
    removed=1
  fi
done
if [[ $removed == 0 ]]; then
  echo "error: no build directories in $build; nothing to uninstall." >&2
  exit 1
fi
