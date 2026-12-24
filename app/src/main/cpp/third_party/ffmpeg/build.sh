#!/usr/bin/env bash
# Configures, builds and installs the minimal FFmpeg inside its own source
# folder. Windows needs it: configure is a shell script, and paths with a drive
# letter ("C:/...") break FFmpeg's makefiles, so all of them stay relative.
#   build.sh <source> <prefix> <configure options...>
set -euo pipefail
# Behind the compiler's own tools: MSYS2 has another link.exe.
export PATH="$PATH:/usr/bin"
unix_path() { if command -v cygpath >/dev/null; then cygpath -u "$1"; else printf '%s' "$1"; fi; }
source_dir="$(unix_path "$1")"
prefix="$(unix_path "$2")"
shift 2
cd "$source_dir"
./configure --prefix="$prefix" "$@" || { tail -30 ffbuild/config.log; exit 1; }
make -j"${NUMBER_OF_PROCESSORS:-4}"
make install
