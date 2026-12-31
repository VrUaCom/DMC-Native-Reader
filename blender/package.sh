#!/usr/bin/env bash
# The add-on's folder with this machine's core: blender/package.sh <cmake build with DMC_NATIVE_READER_SHARED> <where to>
set -euo pipefail
build="$1" to="$2/dmc_native_reader"
here="$(cd "$(dirname "$0")" && pwd)"
case "$(uname -s)" in
    Linux) system=linux name=libdmc_reader.so ;;
    Darwin) system=macos name=libdmc_reader.dylib ;;
    *) system=windows name=dmc_reader.dll ;;
esac
case "$(uname -m)" in arm64|aarch64) machine=arm64 ;; *) machine=x64 ;; esac
found="$(find "$build" -name "$name" -not -name '*.dSYM' | head -1)"
[ -n "$found" ] || found="$(find "$build" -name "lib$name" | head -1)"
[ -n "$found" ] || { echo "$name was not built" >&2; exit 1; }
rm -rf "$to" && mkdir -p "$to/lib/$system-$machine"
cp "$here"/dmc_native_reader/*.py "$to/"
cp "$found" "$to/lib/$system-$machine/$name"
if [ "$system" = linux ] && command -v strip >/dev/null; then strip --strip-unneeded "$to/lib/$system-$machine/$name"; fi
if [ "$system" = macos ]; then strip -x "$to/lib/$system-$machine/$name"; codesign --force --sign - "$to/lib/$system-$machine/$name"; fi
