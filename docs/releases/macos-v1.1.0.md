# DMC Native Reader for macOS — v1.1.0

The first packaged Mac build. macOS 13 or newer.

- **`…-Apple-silicon.dmg`** for M1 and later, **`…-Intel.dmg`** for Intel Macs.
- Open the image and drag the app to Applications.

**The first start:** the app is not notarized by Apple (that needs a paid developer account), so macOS refuses it once.
Open System Settings → Privacy & Security and press "Open Anyway", if you trust this page and the checksum matches.

## New since the last public builds

- **One C++ core and the same viewing tools on Android, iPhone and iPad, Mac, Windows and Linux.** Phones and tablets share
  their touch gestures; computers use mouse and keys.
- **Light files** (`LIG2`, `stNNNcfg.pac`) open as a 3D scene: where each lamp is, its reach, what it lights; step from one to the next.
- **Check before the game**, in the menu: SHA-256 of the opened file and its companions, the reader of every slot of the
  archive, and three separate verdicts: structure, engine, original game. The Reader has not run the game, so the last two
  say UNKNOWN; "reads well" is not "works in the game".
- Texts in every language of the game, Japanese and Chinese included.
- Motions that play once stop on their last frame; frames can be stepped and scrubbed everywhere.
- Photo camera (timer, bursts, PNG, JPEG, WebP, RAW), video with sound, fly camera, base rooms, character kits.

## Your files

The program reads files of your own copy of **Devil May Cry 3: Special Edition** (Devil May Cry HD Collection). It holds
no game files and does not change the ones you open. Not affiliated with Capcom.

## Checked

Tests on both kinds of Mac, then copied from the disk image to Applications and started there with a file. Not yet checked by
hand on a Mac.

`SHA256SUMS.txt` has the checksums. Built, installed and started by `.github/workflows/platform-release.yml`.
This is 1.1.0, not v2.0.
