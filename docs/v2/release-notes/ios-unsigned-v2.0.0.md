# DMC Native Reader for iOS and iPadOS — v2.0.0 (unsigned)

iOS 16 or newer. **The `.ipa` carries no signature and does not install by itself**: sign it with your own Apple ID, for
example with AltStore, SideStore or Sideloadly. With a free Apple ID it has to be signed again every 7 days.

It is the Mac app's code with touch gestures.

## New in 2.0.0

- **Every file says what it is**, in plain words, and Info explains what was read line by line.
- **A stage's plan** (`stNNNcfg.pac`): spawn points, event zones, cameras, items, effects and lights, in space or from above.
- **Actions**: pick any action of a character; it plays with the effects the game starts in it. Dante and Vergil hold their weapons.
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

Run on iPhone and iPad simulators with made files. Not yet run on a real iPhone or iPad.

`SHA256SUMS.txt` has the checksums. Built, installed and started by `.github/workflows/platform-release.yml`.
