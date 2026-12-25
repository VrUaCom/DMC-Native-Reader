#!/usr/bin/env bash
# Starts the simulator build with files made here (no game data), takes a
# picture of each screen and fails when the app is gone afterwards.
#   apple/ios-check.sh <folder for the pictures>
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
out="$1"; mkdir -p "$out"
app="$here/.build-ios/simulator/DMC Native Reader.app"
id=com.dmcrengine.nativereader

files="$(mktemp -d)"
python3 - "$files" <<'PY'
import struct, sys
lig = bytearray(0x920)
lig[0:4] = b'LIG2'
lig[4] = 3
struct.pack_into('<6H', lig, 6, 32, 32, 32, 70, 70, 80)
def light(i, flags, kind, place, fade, rank, rgb):
    at = 0x20 + i * 0x30
    lig[at + 0] = flags
    lig[at + 2] = kind
    struct.pack_into('<5f', lig, at + 0x10, *place, fade, rank)
    struct.pack_into('<3H', lig, at + 0x24, *rgb)
light(0, 2, 1, (10000, 9000, 4000), 0, 0, (240, 200, 160))
light(1, 3, 0, (400, 500, 600), 1e-6, 1e-6, (255, 60, 40))
light(2, 3, 0, (2600, 500, 2200), 1e-6, 1e-6, (40, 90, 255))
light(3, 2, 0, (1500, 700, 1300), 1e-6, 1e-6, (60, 220, 90))
open(sys.argv[1] + '/lamps.lig', 'wb').write(lig)
text = b'one = 1\r\ntwo = 2\r\n' + '; ロード 識別\r\n'.encode('cp932')
parts = [bytes(lig), text.ljust(64, b'\0')]
pac = bytearray(0x40); pac[0:4] = b'PAC\0'
struct.pack_into('<I', pac, 4, len(parts))
for i, part in enumerate(parts):
    struct.pack_into('<I', pac, 8 + 4 * i, len(pac)); pac += part
open(sys.argv[1] + '/lamps.pac', 'wb').write(pac)
open(sys.argv[1] + '/note.txt', 'wb').write(text)
# The triangle and the ten-frame motion of motion_playback_test.cpp.
import base64, zlib
for name, packed in (('move.mod', 'eNrz9XdRWOfeaM8ABYzMDKiAiQEvYGSAaGhgIA8wM3ACzWAC0ixg/gWEwWBgAKUdoHQAI6r+B3hNb7DHz8clh4sNBQJIJBqQB8OhAxSAWAWINUBhjUX+PygBMCEHuoIjdjYGcIBiLGCBAyqNGwAAlZwOpA=='),
                     ('move.mot', 'eNozYGBg8PUPYYAABUdkmpnBgQEdMAKxBAMTEMLUQdRyMfz/D6IBqzYFDQ==')):
    open(sys.argv[1] + '/' + name, 'wb').write(zlib.decompress(base64.b64decode(packed)))
PY

device() {  # the newest system's device whose name starts with $1
    xcrun simctl list devices available -j | python3 -c '
import json, sys
found = [d["udid"] for system, list in sorted(json.load(sys.stdin)["devices"].items()) if "iOS" in system for d in list if d["name"].startswith(sys.argv[1])]
print(found[-1] if found else "")' "$1"
}

shoot() {  # device, picture, file, panel
    xcrun simctl terminate "$1" "$id" >/dev/null 2>&1 || true
    SIMCTL_CHILD_DMC_OPEN="$home/Documents/$3" SIMCTL_CHILD_DMC_SHOW="$4" xcrun simctl launch "$1" "$id"
    sleep 14
    xcrun simctl io "$1" screenshot "$out/$2.png"
    if [ -n "${DMC_PRINT_PICTURES:-}" ]; then  # a small copy in the log, readable without the artifact
        sips -s format jpeg -s formatOptions 45 --resampleHeight 900 "$out/$2.png" --out "$files/$2.jpg" >/dev/null
        echo "PICTURE $2 $(base64 < "$files/$2.jpg" | tr -d '\n')"
    fi
    # Read whole: `grep -q` on a pipe would close it early and count as a failure.
    local running; running="$(xcrun simctl spawn "$1" launchctl list)"
    [[ "$running" == *"$id"* ]] || { echo "The app closed by itself: $2" >&2; exit 1; }
}

# Intel simulators starve the runner that hosts them: one device there.
devices=("iPhone 16" iPad)
[ "$(uname -m)" = arm64 ] || devices=("iPhone 16")
for name in "${devices[@]}"; do
    sim="$(device "$name")"
    [ -n "$sim" ] || { echo "No $name simulator" >&2; exit 1; }
    xcrun simctl boot "$sim" || true
    xcrun simctl bootstatus "$sim" -b >/dev/null
    xcrun simctl install "$sim" "$app"
    home="$(xcrun simctl get_app_container "$sim" "$id" data)"
    mkdir -p "$home/Documents" && cp "$files"/* "$home/Documents/"
    short="${name%% *}"
    shoot "$sim" "$short-lights" lamps.lig ""
    shoot "$sim" "$short-info" lamps.pac info
    shoot "$sim" "$short-settings" lamps.lig settings
    shoot "$sim" "$short-fly" lamps.lig fly
    shoot "$sim" "$short-text" note.txt ""
    shoot "$sim" "$short-motion" move.mod motion
    xcrun simctl shutdown "$sim"
done
echo "iOS check: ok"
