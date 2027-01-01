# DMC Native Reader for Android — v162 (2.2.0)

<!-- prerelease -->
**A version for testing.** 1.1.0 stays the current one until this has been checked on real devices.

- **Package:** `com.dmcrengine.nativereader`, **ABI:** `arm64-v8a`, Android 8 or newer
- **versionCode:** `162`, **versionName:** `2.2.0`
- **Signing:** the repository's stable test signature, so it installs over earlier builds from this page. This is not a
  Google Play release; Android asks to allow installs from the app you downloaded it with.

## New in v162

- **Licence texts in the APK** (`assets/licenses`): FFmpeg (LGPL 2.1), Noto Sans CJK, stb_vorbis, ARCore, AndroidX Annotation, libc++, and this
  project's own licence and terms. Nothing else in the program changed since
  [v161](https://github.com/VrUaCom/DMC-Native-Reader/releases/tag/android-v161-2.2.0); this build has a new number because a published one is never replaced.

## New in 2.2.0

- **The phone in a headset** (*⋮ → In a headset…*), for a headset with lenses that holds the phone: you stand in the scene, each eye has its own
  picture, and you look by turning your head. Choose the headset, the distances of its lenses, the size of the world and the sharpness before. The
  button or a touch of the glass: once plays or pauses, twice faces ahead again, held takes the next motion; *Back* ends it. **With steps** it follows
  where you walk, too (ARCore; the phone's camera must be free). Hands are not seen yet. **Not tried in a real headset yet**: sit down for the first time.
- **Compare with another file** (menu *Model*, on a phone **⋮**): take a second copy, such as the game's own file beside a changed one. It says which files inside differ
  and in what (vertices, bones, the size and format of each texture, the length of a motion), what was added, removed or moved, and what in the second
  cannot be read. Neither file is changed.

## New in 2.1.2

- **Archives open at once.** The picture of every effect inside was drawn while the file opened, whether you looked or not. On one computer 34 archives
  took 81 seconds and take 0.8; `em000.pac` 5 seconds and 0.04, with 25 MB of memory where it took 1.8 GB. On a phone that much memory could
  close the program.
- **A weapon or motion file that cannot be read changes nothing.** Before, it stayed ticked although it was not on the screen, and every later change
  failed on it too. The Reader now also says which of the starting weapons it did not find.
- **MODs added to a model join it**: its parts keep their textures and places. A new part has no textures until you attach them.

## New in 2.1.1

- **Back leads to the list.** From a file opened out of a volume or the library, *Back* returns to the list it was chosen from: the words you
  typed, the place in the list and the file last opened are still there. On Android it closed the Reader before; now pressing Back twice in the
  list closes it.
- **Terms of use and the licence**: the code is under the MIT License; work with copies of your files, they are your own responsibility
  (`TERMS.md` in the package).

## New in 2.1.0

- **The game's volumes open as they are.** Open `DMC3-0.nbz` (in the game's `data/dmc3` folder), or choose that folder as the game folder: every
  file inside is listed, and one is read only when you open it. Nothing is unpacked by hand and the volume is never changed. Files you look at
  are kept in the program's own cache, up to 768 MB; the oldest leave by themselves.
- **What belongs to a file is found in the volume, too**: a stage's effects, configuration and sounds, a character's weapons.
- **Find a file** (in *Library*): type words of the name, such as `st001` or `em028`.
- **Several volumes**: the one with the highest number wins, as in the game. The list says which copy is used, and which volume the game never reaches.
- Compressed files unpack about three times faster.

## New in 2.0.4

- **The phone or tablet in your hand needs no file.** It shows what the camera sees, drawn by the device with the scene, and moves that
  camera as you walk and turn (Android; on iPhone and iPad by ARKit, not yet tried on a device). 📷 saves a photo on the phone, ⏺ makes the
  other device record a film, − and + change the lens, `1×` how far a metre walked goes.
- **Any device can hold the scene**: a Mac, a Windows or Linux computer, an Android tablet or phone, and Blender with the new add-on.
- **The browser's page shows the picture, too**, while your fingers move it.
- Both devices need 2.0.4. The picture travels through your own Wi-Fi without encryption; files are never sent.

## New in 2.0.3

- **A phone as the camera in your hand**: *Model → Phone as camera…*, scan the code, choose *In my hand, with the Reader app*. The Reader on an
  Android phone joins, and both screens show one scene: walk and turn, and the big screen shows what the phone sees. What you pick,
  play or stop on either happens on the other. Both devices need 2.0.3, the same Wi-Fi and their own copy of the file.
- **With your fingers** still works in the phone's browser, now with buttons for the motion; the page changes from one way to the other.

## New in 2.0.2

- **Effects of enemies and bosses**: 345 of their actions show effects, 184 before. Lady's pistols flash, bullets and cartridges fly, her
  launcher fires; shots of other enemies fly too, as recorded with a target straight ahead.
- **An effect points where the game points it**; Kalina Ann plays together with Lady.
- **Set the game folder** (or keep the files together): `static_effect.pac` and the file an enemy borrows effects from are then found.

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
  and no file is sent to it.
- **Open in Blender**: a copy of the model with textures, skeleton and the motion that is on. On phones it is saved as `.glb`.
- A [guide](https://github.com/VrUaCom/DMC-Native-Reader/blob/main/docs/guide/README.md) with pictures, in English and Ukrainian.
- Damaged files: one that made earlier builds use up all memory now opens or is refused.

## Your files

The program reads files of your own copy of **Devil May Cry 3: Special Edition** (Devil May Cry HD Collection). It holds
no game files and does not change the ones you open. Not affiliated with Capcom.

## Checked

This rebuilt APK itself has not been started on a device or an emulator. It passed the host tests and the package check, and was
compared with v161 file by file. The program was checked with made files on an Android 14 emulator for v161. Gestures of several
fingers are checked by a core test only, not yet on a phone.

The APK and its SHA-256 are produced by the repository's Android release workflow.
