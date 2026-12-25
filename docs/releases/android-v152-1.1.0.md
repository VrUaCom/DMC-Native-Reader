# DMC Native Reader for Android — v152 (1.1.0)

- **Package:** `com.dmcrengine.nativereader`, **ABI:** `arm64-v8a`, Android 8 or newer
- **versionCode:** `152`, **versionName:** `1.1.0`
- **Signing:** the repository's stable test signature, so it installs over earlier builds from this page. This is not a
  Google Play release; Android asks to allow installs from the app you downloaded it with.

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
- The ☰ button lists the files of the opened archive.
- After a pause a motion goes on from where it stood.

## Your files

The program reads files of your own copy of **Devil May Cry 3: Special Edition** (Devil May Cry HD Collection). It holds
no game files and does not change the ones you open. Not affiliated with Capcom.

## Checked

Tests, the package check, and an Android 14 emulator with made files: opening, buttons, panels, camera, video, light scenes,
turning a model with a finger. Gestures of several fingers are checked by a core test only, not yet on a phone.

The APK and its SHA-256 are produced by the repository's Android release workflow.
