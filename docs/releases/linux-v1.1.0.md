# DMC Native Reader for Linux — v1.1.0

x86_64, glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36 and later).

- **`.AppImage`**: make it executable and run it.
- **`.deb`**: `sudo apt install ./DMC-Native-Reader-Linux-v1.1.0-x86_64.deb`; menu entry and file types included.
- **`.tar.gz`**: unpack anywhere, `bin/dmc_native_reader_linux`.

Opening files from the window uses `zenity` or `kdialog`; sound uses PipeWire, PulseAudio or ALSA tools.
The command line tool is `dmc_native_reader_cli` (in the AppImage: `--cli`).

It replaces v1.0.0.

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

Tests, then each package installed and started with a made model in clean Ubuntu 22.04, Debian 12 and Ubuntu 24.04. Not yet
checked by hand on a PC with its own graphics card.

`SHA256SUMS.txt` has the checksums. Built, installed and started by `.github/workflows/platform-release.yml`.
This is 1.1.0, not v2.0.
