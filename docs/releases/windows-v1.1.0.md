# DMC Native Reader for Windows — v1.1.0

Windows 10 (1809) or newer, x64.

- **`…-setup.exe`**: installs for your account, no administrator needed; adds itself to "Open with" for `.pac`, `.mod`, `.scm`,
  `.ptx`, `.dds`, `.mot`, `.lig` without taking them from another program. Removed in Windows' Settings → Apps.
- **`…-portable.zip`**: unpack and run `DMC-Native-Reader.exe`.

**The first start:** the installer has no paid certificate, so Windows SmartScreen warns about an unknown publisher.
"More info" → "Run anyway" if you trust this page and the checksum matches.

It replaces the v1.0.0 Preview, which read only MOD, SCM, DDS and PTX.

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

Tests on Windows, then a silent install, a start with a made model, and removal on GitHub's Windows machine. Not yet
checked by hand on a PC with its own graphics card.

`SHA256SUMS.txt` has the checksums. Built, installed and started by `.github/workflows/platform-release.yml`.
This is 1.1.0, not v2.0.
