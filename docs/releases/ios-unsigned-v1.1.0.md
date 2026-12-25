# DMC Native Reader for iOS and iPadOS — v1.1.0 (unsigned)

iOS 16 or newer. **The `.ipa` carries no signature and does not install by itself**: sign it with your own Apple ID, for
example with AltStore, SideStore or Sideloadly. With a free Apple ID it has to be signed again every 7 days.

It is the Mac app's code with touch gestures, and replaces the build of August 2026.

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

Run on iPhone and iPad simulators with made files. Not yet run on a real iPhone or iPad.

`SHA256SUMS.txt` has the checksums. Built, installed and started by `.github/workflows/platform-release.yml`.
This is 1.1.0, not v2.0.
