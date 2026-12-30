# DMC Native Reader for Android — v154 (2.0.1)

<!-- prerelease -->
**A version for testing.** 1.1.0 stays the current one until this has been checked on real devices.

- **Package:** `com.dmcrengine.nativereader`, **ABI:** `arm64-v8a`, Android 8 or newer
- **versionCode:** `154`, **versionName:** `2.0.1`
- **Signing:** the repository's stable test signature, so it installs over earlier builds from this page. This is not a
  Google Play release; Android asks to allow installs from the app you downloaded it with.

## New in 2.0.1

- **A font, a texture or a page of text is a canvas**: pinch to enlarge it, drag to move it, tap twice to fill the view or see it whole. UV maps too.
- **A character, an enemy or a weapon shows no lamps of the room it stands in**; a stage's own files show them as before.
- **Only the buttons this file needs**: Bounds and Normals come with Wire, the light steps with the lights, and no scene buttons on a picture.

## New in 2.0

- **Every file says what it is**, in plain words, and Info explains what was read line by line.
- **A stage's plan** (`stNNNcfg.pac`): spawn points, event zones, cameras, items, effects and lights, in space or from above.
- **Actions**: pick any action of a character; it plays with the effects the game starts in it. Dante and Vergil hold their weapons.
- **The right motion for each action**: many actions showed another motion before, or none; Arachne's halves, Vergil's second
  blade and Dante's legs while aiming move by their own.
- **Belongs with**: from a model to its textures, shadow, cloth, hit shapes, motions and actions, and back.
- **Phone as camera**: scan a code with a phone in the same Wi-Fi and move the view with its fingers. Nothing is installed on it,
  and no file or picture is sent to it.
- **Open in Blender**: a copy of the model with textures, skeleton and the motion that is on. On phones it is saved as `.glb`.
- A [guide](https://github.com/VrUaCom/DMC-Native-Reader/blob/main/docs/guide/README.md) with pictures, in English and Ukrainian.
- Damaged files: one that made earlier builds use up all memory now opens or is refused.

## Your files

The program reads files of your own copy of **Devil May Cry 3: Special Edition** (Devil May Cry HD Collection). It holds
no game files and does not change the ones you open. Not affiliated with Capcom.

## Checked

Tests, the package check, and an Android 14 emulator with made files: opening, buttons, panels, camera, video, light scenes,
turning a model with a finger. Gestures of several fingers are checked by a core test only, not yet on a phone.

The APK and its SHA-256 are produced by the repository's Android release workflow.
