#!/usr/bin/env bash
# The notices every package carries: collect.sh <folder>
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
cpp="$repo/app/src/main/cpp/third_party"
mkdir -p "$1"
cp "$repo/NOTICE.md" "$1/NOTICE.md"
cp "$repo/LICENSE" "$1/LICENSE.txt"
cp "$repo/TERMS.md" "$repo/TERMS.uk.md" "$1/"
cp "$cpp/noto_text/OFL.txt" "$1/Noto-OFL.txt"
cp "$cpp/ffmpeg/README.md" "$1/FFmpeg.md"
cp "$cpp/stb_vorbis/README.md" "$1/stb_vorbis.md"
# FFmpeg's own licence text, from the source the build fetched, where it was linked.
if [ -n "${2:-}" ] && [ -n "$(find "$2" -name libavcodec.a -print -quit)" ]; then
    lgpl="$(find "$2" -name COPYING.LGPLv2.1 -print -quit)"
    [ -n "$lgpl" ] || { echo "FFmpeg's licence text was not found under $2" >&2; exit 1; }
    cp "$lgpl" "$1/FFmpeg-LGPL-2.1.txt"
fi
