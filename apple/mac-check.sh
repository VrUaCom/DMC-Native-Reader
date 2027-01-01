#!/usr/bin/env bash
# Plays a motion of a made-up archive with 150 of them (no game data) in the
# built app and prints frames a second and how often the window was rebuilt:
# once straight on the screen, once through a picture. Fails when playing
# rebuilds the window.
#   apple/mac-check.sh
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
files="$(mktemp -d)"
python3 - "$files/play.pac" <<'PY'
import base64, struct, sys, zlib
# The triangle and the ten-frame motion of motion_playback_test.cpp.
model, motion = (zlib.decompress(base64.b64decode(t)) for t in (
    'eNrz9XdRWOfeaM8ABYzMDKiAiQEvYGSAaGhgIA8wM3ACzWAC0ixg/gWEwWBgAKUdoHQAI6r+B3hNb7DHz8clh4sNBQJIJBqQB8OhAxSAWAWINUBhjUX+PygBMCEHuoIjdjYGcIBiLGCBAyqNGwAAlZwOpA==',
    'eNozYGBg8PUPYYAABUdkmpnBgQEdMAKxBAMTEMLUQdRyMfz/D6IBqzYFDQ=='))
parts = [model] + [motion] * 150
pac = bytearray((8 + 4 * len(parts) + 15) // 16 * 16)
pac[0:4] = b'PAC\0'
struct.pack_into('<I', pac, 4, len(parts))
for i, part in enumerate(parts):
    struct.pack_into('<I', pac, 8 + 4 * i, len(pac))
    pac += part + b'\0' * (-len(part) % 16)
open(sys.argv[1], 'wb').write(pac)
PY
play() {  # how the frames go: 0 well, 1 the window is rebuilt or nothing plays, 3 (or killed) no frames came
    DMC_PLAY_CHECK="$files/play.pac" DMC_PLAY_THROUGH=$1 "$here/.build/DMC Native Reader.app/Contents/MacOS/DMCNativeReader" &
    local app=$!
    ( sleep 60; kill -0 $app 2>/dev/null || exit 0
      echo "No answer in 60 seconds; the app stands here:" >&2
      sample $app 2 -mayDie 2>/dev/null | sed '/Total number in stack/,$d' | grep -v '^$' | head -200 >&2; kill -9 $app 2>/dev/null ) & local guard=$!
    local code=0; wait $app || code=$?
    kill $guard 2>/dev/null || true
    return $code
}
# The virtual graphics chip of GitHub's Intel Macs stops at times, in its own
# driver: such a round says nothing of the app and is played again.
failed=0
for through in screen picture; do
    code=3
    for round in 1 2 3; do
        code=0; play $through || code=$?
        [ $code -gt 1 ] || break
    done
    if [ $code -gt 1 ] && [ "$(uname -m)" != arm64 ]; then
        echo "NOT CHECKED: $through: no frames from this machine in three rounds"
    elif [ $code -ne 0 ]; then
        echo "FAIL: $through" >&2; failed=1
    fi
done
exit $failed
