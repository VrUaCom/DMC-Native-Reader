#!/usr/bin/env bash
# Presses the Android shell's buttons on a running emulator and reads what is
# on the screen (uiautomator): the files panel (☰) with its two views, and the
# bar of view tools. Run it after emulator_smoke.sh, which installs the app.
#
#   tools/emulator_ui.sh <archive.pac> <model.mod> <pictures dir> [adb serial] [room.pac] [lights.lig] [stNNNcfg.pac]
set -uo pipefail
ARCHIVE="${1:?archive}"; MODEL="${2:?model}"; SHOTS="${3:?pictures dir}"; SERIAL="${4:-emulator-5554}"; ROOM="${5:-}"; LIGHTS="${6:-}"; PLACES="${7:-}"
ADB="adb -s ${SERIAL}"
PACKAGE=com.dmcrengine.nativereader
SMOKE_FILES="${SMOKE_FILES:-files}"  # what emulator_smoke.sh was given
failures=0
mkdir -p "$SHOTS"

look() {  # name: the screen's texts and a picture
    for _ in 1 2 3; do
        $ADB shell uiautomator dump /sdcard/ui.xml >/dev/null 2>&1 && break
        sleep 2
    done
    $ADB exec-out cat /sdcard/ui.xml > /tmp/ui.xml
    $ADB exec-out screencap -p > "$SHOTS/$1.png"
    echo "-- $1"
    python3 - <<'P'
import re
for node in re.findall(r"<node [^>]*>", open("/tmp/ui.xml", encoding="utf-8", errors="replace").read()):
    get = lambda k: (re.search(k + r'="([^"]*)"', node) or [None, ""])[1]
    if get("text") or get("content-desc"):
        print("   ", get("bounds"), repr(get("text")), "|", get("content-desc"))
P
}
has() { if grep -qF -- "$1" /tmp/ui.xml; then echo "ok   $1"; else echo "FAIL: no \"$1\" on the screen"; failures=$((failures + 1)); fi; }
has_not() { if grep -qF -- "$1" /tmp/ui.xml; then echo "FAIL: \"$1\" is on the screen"; failures=$((failures + 1)); else echo "ok   no $1"; fi; }
tap() {  # a text or a description that contains $1
    local at
    at="$(python3 - "$1" <<'P'
import re, sys
for node in re.findall(r"<node [^>]*>", open("/tmp/ui.xml", encoding="utf-8", errors="replace").read()):
    if any(sys.argv[1] in (re.search(k + r'="([^"]*)"', node) or [None, ""])[1] for k in ("text", "content-desc")):
        a, b, c, d = map(int, re.search(r'bounds="\[(-?\d+),(-?\d+)\]\[(-?\d+),(-?\d+)\]"', node).groups())
        print((a + c) // 2, (b + d) // 2)
        break
P
)"
    [ -n "$at" ] || { echo "FAIL: nothing to press for \"$1\""; failures=$((failures + 1)); return; }
    # shellcheck disable=SC2086
    if [ -n "${HOLD:-}" ]; then $ADB shell input swipe $at $at "$HOLD"; else $ADB shell input tap $at; fi
    sleep 3
}
open_file() {
    $ADB shell am force-stop "$PACKAGE"
    $ADB shell am start -W -a android.intent.action.VIEW -t "$2" -d "file:///data/user/0/${PACKAGE}/files/smoke/$1" \
        -n "${PACKAGE}/com.dmcrengine.nativeviewer.DmcOpenActivity" >/dev/null 2>&1
    sleep 12
}
FILES="Files of the opened archive"

open_file "$ARCHIVE" application/vnd.dmc.pac
look archive;          has "$FILES"; has_not "Game library"
tap "$FILES"; look panel
has "Panel, shown now"; has "Game library"; has "Open a file"; has "#0"
$ADB shell input keyevent BACK; sleep 2; look panel-closed
has "$FILES"; has_not "Game library"
tap "$FILES"; look panel-again; tap "#0"; look file
has_not "Game library"
tap "$FILES"; look file-panel; has "#0"
tap "Full screen"; look full-screen
has "Full screen, shown now"
tap "Panel"; look panel-from-full; has "Game library"

open_file "$MODEL" application/vnd.dmc.mod
look model
has "Reset the view"; has "Wireframe"; has "Resource information"; has "$FILES"
tap "Wireframe"; look wireframe; has "Wireframe"
has "The model's bounds"; has "The surfaces' normals"; tap "The model's bounds"; tap "The surfaces' normals"; look model-lines
# Fingers: a drag turns the model and it stays turned; a double tap brings the
# view back, a hold and the edges leave the app alive. The middle of the
# screen is compared, without the clock.
middle() { $ADB exec-out screencap > "/tmp/$1.raw"; }
apart() {  # two screens: how much of the middle differs, in thousandths
    python3 - "/tmp/$1.raw" "/tmp/$2.raw" <<'P'
import struct, sys
a, b = (open(p, "rb").read() for p in sys.argv[1:3])
w, h = struct.unpack_from("<2I", a)
start = len(a) - w * h * 4
rows = range(h // 4, h * 6 // 10, 4)
n = d = 0
for y in rows:
    for x in range(w // 6, w * 5 // 6, 4):
        at = start + 4 * (y * w + x)
        n += 1
        d += any(abs(a[at + c] - b[at + c]) > 24 for c in range(3))
print(1000 * d // max(1, n))
P
}
finger() {  # what, two screens, "same" or "other"
    local by; by="$(apart "$2" "$3")"
    if { [ "$4" = other ] && [ "$by" -ge 5 ]; } || { [ "$4" = same ] && [ "$by" -lt 5 ]; }; then echo "ok   $1 ($by per mille differ)"
    else echo "FAIL: $1 ($by per mille differ)"; failures=$((failures + 1)); fi
}
double_tap() { $ADB shell 'input tap 540 900; input tap 540 900'; sleep 4; }  # one shell: the second within the core's 0.3 s
double_tap; middle start
$ADB shell input swipe 400 1000 700 1000 1500; sleep 3; middle turned
finger "a drag turns the model" start turned other
double_tap; middle reset; look after-double-tap
$ADB shell input swipe 540 1000 540 1000 900; sleep 2
$ADB shell input swipe 1078 1000 500 1000 250; sleep 2; look after-gestures; has "Wireframe"
tap "Add or attach DMC resource"; look menu; has_not "Browse .PAC files"
# A phone as the camera: the code comes and goes. The copy for Blender is made.
has "Phone as camera"; tap "Phone as camera"; look phone; has "Show a code"
tap "Show a code"; look phone-code; has "The code to scan with the other phone"; has "The code works once"
tap "Cancel"; look phone-end; has "Show a code"
$ADB shell input keyevent BACK; sleep 2; look after-phone
tap "Add or attach DMC resource"; look menu; tap "Open in Blender"; look blender; has "1 object, 1 triangle"; has "SAVE .GLB"
$ADB shell input keyevent BACK; sleep 2; look after-blender
# In a headset: across the whole glass, two round pictures, dark between them; Back takes it off.
tap "Add or attach DMC resource"; look menu; tap "In a headset"; look headset; has "Headset: "; has "Size: life"
for at in "life" "twice life" "a figure on a table" "half of life"; do tap "Size: $at"; look "headset-size"; done; has "Size: life"
# Android's own hint about full screen, once in a phone's life, would lie over it.
$ADB shell settings put secure immersive_mode_confirmations confirmed
tap "PUT IT IN"; sleep 6; $ADB exec-out screencap -p > "$SHOTS/worn.png"; $ADB exec-out screencap > /tmp/worn.raw
if python3 - /tmp/worn.raw <<'P'
import struct, sys
a = open(sys.argv[1], "rb").read()
w, h = struct.unpack_from("<2I", a)
start = len(a) - w * h * 4
def at(x, y):
    i = start + 4 * (int(h * y) * w + int(w * x))
    return sum(a[i:i + 3])
print(w, h, "corners", at(0.01, 0.02), at(0.99, 0.02), "between", at(0.5, 0.02), "eyes", at(0.3, 0.3), at(0.7, 0.3))
raise SystemExit(not (w > h and max(at(0.01, 0.02), at(0.99, 0.02), at(0.5, 0.02)) < 15 and min(at(0.3, 0.3), at(0.7, 0.3)) > 30))
P
then echo "ok   both eyes are on the glass"; else echo "FAIL: no two eyes on the glass"; failures=$((failures + 1)); fi
$ADB shell input tap 900 500; sleep 1; $ADB shell input keyevent BACK; sleep 5

sleep 2; look before-camera
tap "Camera mode"; look camera
has "Take a picture"; has "Record a video"; has "Camera settings"; has "Reset view"; has "Lock the focus"
# A film of six seconds, and a picture: both files are there, the film with both tracks.
tap "Record a video"; sleep 6; tap "Record a video"; sleep 6
$ADB shell 'ls -l /sdcard/Movies/DMC*/' | tail -3
film="$($ADB shell 'ls /sdcard/Movies/DMC*/*.mp4' | tr -d '\r' | tail -1)"
rm -f shots/film.mp4
if [ -n "$film" ] && $ADB pull "$film" shots/film.mp4 >/dev/null && grep -aq moov shots/film.mp4 && grep -aqE 'avc1|hvc1' shots/film.mp4 && grep -aq mp4a shots/film.mp4; then
    echo "ok   film with picture and sound tracks ($(stat -c %s shots/film.mp4) bytes)"
else
    echo "FAIL: film with picture and sound tracks"; failures=$((failures + 1))
fi
look after-film; has "Take a picture"; tap "Take a picture"; sleep 5
if $ADB shell 'ls /sdcard/Pictures/DMC*/' | grep -q .; then echo "ok   picture saved"; else echo "FAIL: picture saved"; failures=$((failures + 1)); fi
look after-picture; tap "Lock the focus"
$ADB shell input swipe 900 2226 300 2226 400; sleep 2; look camera-more; has "Level the camera"
tap "Level the camera"
$ADB shell input swipe 1000 2226 50 2226 200; sleep 2; $ADB shell input swipe 1000 2226 50 2226 200; sleep 2
look camera-end; has "Back to the scene"
tap "Back to the scene"; look after-camera; has "Wireframe"; has_not "Take a picture"

# An NBZ volume: what is in it, the search, a file from it.
python3 -c "
import sys, zipfile
with zipfile.ZipFile('/tmp/DMC3-0.nbz', 'w', zipfile.ZIP_DEFLATED) as z:
    z.write(sys.argv[1], 'GData.afs/inside.pac'); z.write(sys.argv[2], 'GData.afs/inside.mod')" "$SMOKE_FILES/$ARCHIVE" "$SMOKE_FILES/$MODEL"
$ADB push /tmp/DMC3-0.nbz /data/local/tmp/DMC3-0.nbz >/dev/null
$ADB shell "run-as $PACKAGE cp /data/local/tmp/DMC3-0.nbz files/smoke/DMC3-0.nbz"
open_file DMC3-0.nbz application/octet-stream
look volume; has "Find a file"; has "inside.pac"; has "DMC3-0.nbz: GData.afs"
tap "Words of the file"; $ADB shell input text mod; sleep 3; look volume-search; has "inside.mod"; has_not "inside.pac"
tap "inside.mod"; sleep 6; look volume-file; has "Wireframe"
# Back is the list again, with the words; Back twice leaves.
$ADB shell input keyevent 4; sleep 3; look volume-back; has "Find a file"; has "inside.mod"; has_not "inside.pac"
tap "inside.mod"; sleep 6; look volume-again; has "Wireframe"

# A light file: its lamps in space, the three light buttons, the list of its lights.
if [ -n "$LIGHTS" ]; then
    open_file "$LIGHTS" application/octet-stream
    look lights; has "The next light"; has "The light before"; has_not "Wireframe"
    tap "The next light"; look light-first; tap "The next light"; look light-second
    if cmp -s "$SHOTS/light-first.png" "$SHOTS/light-second.png"; then echo "FAIL: the next light shows the same"; failures=$((failures + 1)); else echo "ok   another light"; fi
    HOLD=900 tap "Lights: with"; look light-list; has "Light 1 (chosen)"; has "Fades out at (the sphere)"
    $ADB shell input keyevent BACK; sleep 2; look light-back; tap "Lights: with"; look lights-alone
fi

# A stage configuration: its places kind by kind, flat and in space again, and
# a file of it.
if [ -n "$PLACES" ]; then
    open_file "$PLACES" application/vnd.dmc.pac
    look places; has "3 spawn points"; has "Places: spawn points"; has "Flat: the plan from above"
    tap "Places: spawn points"; look places-spawn
    if cmp -s "$SHOTS/places.png" "$SHOTS/places-spawn.png"; then echo "FAIL: one kind of place shows the same"; failures=$((failures + 1)); else echo "ok   one kind of place"; fi
    tap "Flat: the plan from above"; look places-flat; has "In space"; has_not "Places: spawn points"
    tap "In space"; look places-space; has "Places: spawn points"
fi

# A base room kept by a version before (its own file and names) comes back, and
# the five rooms switch.
if [ -n "$ROOM" ]; then
    $ADB shell am force-stop "$PACKAGE"
    cat > /tmp/viewer.xml <<'P'
<?xml version='1.0' encoding='utf-8' standalone='yes' ?>
<map><int name="room.preset" value="2" /><string name="room.p2.name">st001.pac</string><int name="room.p2.spawn" value="3" /></map>
P
    $ADB push "$ROOM" /data/local/tmp/room.bin >/dev/null; $ADB push /tmp/viewer.xml /data/local/tmp/viewer.xml >/dev/null
    $ADB shell chmod 644 /data/local/tmp/room.bin /data/local/tmp/viewer.xml
    $ADB shell "run-as $PACKAGE cp /data/local/tmp/room.bin files/room_p2.bin"
    $ADB shell "run-as $PACKAGE cp /data/local/tmp/viewer.xml shared_prefs/viewer.xml"
    kept() { $ADB shell "run-as $PACKAGE cat shared_prefs/viewer.xml" | tr -d '\r' | sed 's/&#9;/\t/g; s/&#10;/\n/g'; }
    # The base rooms are below the picture settings: scrolled to.
    rooms() {  # name: scrolled until the squares and the line under them show
        look "$1" >/dev/null
        for _ in $(seq 14); do
            grep -qF 'content-desc="Base room 2"' /tmp/ui.xml && grep -qF 'text="Base room ' /tmp/ui.xml && break
            $ADB shell input swipe 540 1700 540 1100 500; sleep 1; look "$1" >/dev/null
        done
        look "$1"
    }
    settings() { tap "Add or attach DMC resource"; look room-menu; has "Hide the room"; tap "Settings"; rooms "$1"; }
    open_file "$MODEL" application/vnd.dmc.mod; look room-model
    settings room-kept; has "Base room 2: st001.pac"
    if kept | grep -q "room_p2.bin/st001.pac" && kept | grep -qP "2\tspawn\t3"; then echo "ok   the room before is kept in the core's text"; else echo "FAIL: the kept rooms"; kept; failures=$((failures + 1)); fi
    tap "Base room 1"; sleep 3; rooms room-empty; has "Base room 1: empty"
    tap "Base room 2"; sleep 3; rooms room-again; has "Base room 2: st001.pac"
    open_file "$MODEL" application/vnd.dmc.mod; look room-restarted
    settings room-second-start; has "Base room 2: st001.pac"
fi

# The link of "Phone as camera": the app asks, joins, and shares its camera. A
# stand-in for the other device's Reader answers on this machine (10.0.2.2 there).
KEY=0123456789abcdef0123456789abcdef
python3 -c "
from PIL import Image" 2>/dev/null || pip install -q pillow
python3 - > /tmp/joined.txt 2>&1 <<'P' &
import http.server, io, time
from PIL import Image
KEY = "0123456789abcdef0123456789abcdef"
def picture(color):
    out = io.BytesIO(); Image.new("RGB", (1280, 720), color).save(out, "JPEG"); return out.getvalue()
RED, PHOTO = picture((220, 30, 30)), picture((30, 30, 220))
class Other(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    begun, photo = None, 0
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        if self.path == f"/k/{KEY}/join":
            Other.begun, answer = time.time(), KEY[::-1].encode()
            print("join", repr(body), flush=True)
        elif body.startswith("P1\nphoto"):
            answer = b"1 0 1\n" + PHOTO; print("photo taken", flush=True)
        elif body.startswith("P1\n"):
            answer = b"1 0 %d\n" % Other.photo + (RED if body.startswith("P1\n0 ") else b"")
        elif self.path == f"/s/{KEY[::-1]}" and time.time() - Other.begun < 8:
            answer = b"asking\n"
        else:
            answer = b"on\nS 1 1 0 0 -1 -1 else.pac\nT 1 1 0 0\nC 1 1 0 10 20 -300 0.5 -0.2 1 0 0\n"
            if "B f" in body: Other.photo = 1
            if body.count("\n") > 1: print("scene", repr(body), flush=True)
        self.send_response(200); self.send_header("Content-Length", str(len(answer))); self.end_headers(); self.wfile.write(answer)
    def log_message(self, *a): pass
http.server.ThreadingHTTPServer(("0.0.0.0", 8765), Other).serve_forever()
P
OTHER=$!
# No file is open: the phone needs none.
$ADB shell am force-stop "$PACKAGE"; sleep 1
$ADB shell am start -W -a android.intent.action.VIEW -c android.intent.category.BROWSABLE -d "dmcreader://join/10.0.2.2:8765/k/$KEY" >/dev/null 2>&1; sleep 4
look join; has "Share a scene"; has "10.0.2.2"
tap "JOIN"; look joining; has "Press Allow on the other screen"
sleep 8; look joined; has "Walking with ARCore"
tap "NOT NOW"; look through; has "The other device's picture"; has "Take a photo"
$ADB exec-out screencap -p > /tmp/through.png
if python3 -c "
from PIL import Image
p = Image.open('/tmp/through.png').convert('RGB'); r, g, b = p.getpixel((p.width // 2, p.height // 2)); print(r, g, b)
raise SystemExit(not (r > 180 and g < 80 and b < 80))"; then echo "ok   the other device's picture is on the screen"; else echo "FAIL: no picture"; failures=$((failures + 1)); fi
$ADB shell input swipe 300 900 700 900 300
tap "Take a photo"; sleep 2; look photo; has "1×"
tap "The session"; look menu; has "No file is needed here"; has "Fingers"; has "from my own copy"
tap "Draw the scene here"; look own; has "else.pac"; has "Show the other device"
tap "End the session"; look ended
kill "$OTHER"
check() { if grep -q "$1" /tmp/joined.txt; then echo "ok   $2"; else echo "FAIL: $2"; tail -5 /tmp/joined.txt | cut -c1-300; failures=$((failures + 1)); fi; }
check "^join 'R1" "joined"
check "^scene 'R1.*nC [2-9]" "the finger moved the other device's camera"
check "^photo taken" "the photo was asked for and came"
if $ADB shell ls "/sdcard/Pictures/DMC\\ Native\\ Reader/" | grep -q "DMC photo"; then echo "ok   the photo is saved here"; else echo "FAIL: the photo is not saved"; failures=$((failures + 1)); fi

if [ -z "$($ADB shell pidof "$PACKAGE" | tr -d '\r')" ]; then echo "FAIL: the app is gone"; failures=$((failures + 1)); fi
echo "== result: $failures failure(s)"
[ "$failures" -eq 0 ]
