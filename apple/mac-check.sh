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
failed=0
for through in screen picture; do
    DMC_PLAY_CHECK="$files/play.pac" DMC_PLAY_THROUGH=$through "$here/.build/DMC Native Reader.app/Contents/MacOS/DMCNativeReader" &
    app=$!
    ( sleep 60; kill -0 $app 2>/dev/null || exit 0
      echo "No answer in 60 seconds; the app stands here:" >&2
      sample $app 2 -mayDie 2>/dev/null | grep -v '^$' | head -150 >&2; kill -9 $app 2>/dev/null ) & guard=$!
    wait $app || { echo "FAIL: $through" >&2; failed=1; }
    kill $guard 2>/dev/null || true
done
exit $failed
