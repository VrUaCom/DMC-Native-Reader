# DMC Native Reader: the guide

[Українською](README.uk.md) · [Every tool, the command line included](TOOLS.md) · [Downloads](https://github.com/VrUaCom/DMC-Native-Reader/releases)

A program for looking into the files of **Devil May Cry 3: Special Edition** from *Devil May Cry HD Collection*: open a
file, see it in 3D, read in plain words what it is. It opens files and never changes them.

The pictures show the Linux window with **sample files of our own** (a toy robot and a small yard). No game file or
picture of one is in this repository. Phones, tablets, Mac and Windows have the same tools; where they stand is said below.

**\*** in the text: newer than 1.1.0. It is in 2.2.0, the current release.

## 1. Install and open

| System | Package | First start |
| --- | --- | --- |
| Android 8+ | `.apk` | allow installing from your browser or file manager |
| Windows 10+ | `-setup.exe` or the portable `.zip` | SmartScreen warns: *More info → Run anyway* |
| macOS 13+ | `.dmg` (Apple silicon or Intel) | right click → *Open*, as the package has no paid signature |
| Linux x86_64 | `.AppImage`, `.deb` or `.tar.gz` | make the AppImage executable |
| iPhone, iPad (iOS 16+) | unsigned `.ipa` | has to be signed by you first |

The files come from your own copy of the game: either its `.nbz` volumes as they are (next section), or files taken out of them.

- **Open**: the *Open* button, or on a phone *Open with* from the file manager. Dropping a file on the window works on computers.
- **Archives** (`.pac`) open put together: a character with textures and motions, a stage as a place.
- **The files inside** stand in the column on the left. On a phone the **☰** button shows them. *Back* returns to the archive.

![A model](pictures/model.png)

### The game's volumes\*

The game keeps its files in volumes: `data/dmc3/DMC3-0.nbz` in the folder of the HD Collection. *Open* the volume itself, drop it on the
window, or choose its folder in *Library → Choose the game folder* (on Android *Settings → Game folder*, then *☰ → Game library*). Everything inside is listed at once; a file is read when you open it.
**Nothing has to be unpacked, and the volume is never changed.**

**Library → Find a file** lists every file, and you type words of the name: `st001`, `em028`, `snd r001`. Under each name stands its size
and where it is. *Library* also has the archives by kind: characters, enemies, weapons, stages, cutscenes.

![Files of a volume, found by typing](pictures/volume.png)

- *Back* out of a file leads to this list again, with your words and your place in it.
- What belongs together is found in the volume, too: a stage's effects, places and sounds, a character's weapons.
- **Several volumes** (`DMC3-0.nbz`, `DMC3-1.nbz`, …, as mods add them): the highest number wins, as in the game. The list says when the
  game takes another copy, and when it never reaches a volume because a number before it is missing.
- Files you opened are kept in the program's own cache, up to 768 MB; the oldest leave by themselves.
- On Android a volume has to be in the device's own storage or on its card; from a cloud drive copy it there first.
- For 2.0.4 and older, or for other tools: [how to extract the files](https://vruacom.github.io/dmc-rengine-cpp/guides/extract-nbz/).

## 2. What is this file?

The line at the bottom of the window (on Android under the name) says what is open: *Character: 2 parts, 40 motions*.\*

**Info** tells more: what it is, what is inside, what is on the screen, what you can do, and then the full description of
everything that was read. After "—" stands what a line means.\* Where nobody knows yet what a number means, Info says so.

![Info](pictures/info.png)

**File check** (menu *Model*, on a phone **⋮**) lists every file of the archive, how it was recognised, and its SHA-256, so that
you can see whether a file is whole or has been changed.

![File check](pictures/file-check.png)

**Compare with another file**\* (the same menu) takes a second copy, such as the game's own file beside a changed one, and says which files inside
differ and in what: vertices, bones, the size and format of each texture, the length of a motion; what was added, removed or moved; and what in the
second cannot be read. Neither file is changed.

**Bytes and file map**\* (the same menu) shows the bytes of the file and says what each of them is: the vertex count of a mesh, a key of a motion, the
height of a zone. A part with a *›* has parts of its own. The field at the top finds a place (`0x1A0`), bytes (`4D 4F 44`), a number (`1.5f`, `300i`,
`300w`) or text. What nobody has explained yet is called *Not explained*. Nothing can be changed here.

**Belongs with**\* (the same menu, with a file from an archive open) leads to the files it works with: from a model to its textures, shadow,
cloth, hit shapes, motions and actions, and from each of them back.

![Belongs with](pictures/belongs-with.png)

## 3. Look at a model

| Computer | Phone or tablet | What it does |
| --- | --- | --- |
| drag | one finger | turn |
| wheel | pinch | nearer, farther |
| middle button, or Shift + drag | two fingers | move the view |
| hold on a joint | hold | what is there |
| `0` | double tap | back to the start |

A flat picture (a font, a texture, a page of text) is a canvas: the wheel or a pinch enlarges it, a drag moves it, a double click
or double tap fills the view with it or shows it whole.

The buttons below the view are only those this file has a use for:

- **Wire**: the triangles. **Bones**: the skeleton. **Bounds**, **Normals**: the model's box, the way its surface faces;
  they come with **Wire**.
- **Shadow**: the shadow the game would cast. **Hits**, **Body**: what hits and what is hit, for characters and enemies.
- **UV**: how the surface lies on each texture.

![Wireframe](pictures/wireframe.png)

![UV map](pictures/uv.png)

## 4. Play motions

The motions stand in a strip under the model: press one to play it, press again to pause. Space also pauses; `[` and `]`
go one frame back and forth; `M` takes the next motion. On a phone hold the model and drag sideways to go through the motion.

![A motion with the bones shown](pictures/motion.png)

**Actions**, in the menu, lists what a character does in the game: a blow, a jump, a shot. An action plays its motion together with the
effects the game starts in it, and the weapon goes to the hand when it should. For Dante add a weapon (`plwp_…`) and its motions
(`pl000_00_…`) first: his effects lie in the weapon's file. Open `static_effect.pac` as *Common effects* for the ones all characters share.

## 5. Stages

`stNNN.pac` opens as a place. With `stNNNcfg.pac` beside it, its lights and places are drawn in it.
**Fly** moves through it: `W A S D` and the arrows, or the sticks on a phone.

![A stage](pictures/stage.png)

**Stage** shows what the game walks on and bumps into, coloured by kind.

![Stage collision](pictures/stage-collision.png)

### Flat or in space\*

**2D** shows the same file from straight above, like a map: the higher, the lighter. **3D** goes back. It is there for
stages, stage collision, lights and places; **PNG** saves the map as a picture.

![A stage from above](pictures/stage-flat.png)

## 6. What stands and happens in a stage\*

`stNNNcfg.pac` opens as a plan of the stage:

- **green posts**: where characters appear; the arrow is the way they face;
- **orange boxes**: zones where something happens when you step in;
- **blue boxes and lines**: where a camera is used, and how it moves;
- **yellow posts**: items; **violet posts**: effects, with their number.

![Places of a stage](pictures/places.png)

**Places** shows one kind at a time. Hold a place for its card: what it is, its numbers, the file it comes from.

![One kind](pictures/places-one-kind.png)

![The same from above](pictures/places-flat.png)

## 7. Lights

A light file (`LIG2`) and `stNNNcfg.pac` show each lamp where it stands. **Lights** changes what is shown: how far each
reaches, those for the stage, those for characters, the lamps alone, none. **Light -** and **Light +** go from one to the next.
The white ball is lit as a character standing there would be.
The room a character or a weapon stands in is only a place to look at it: its lamps show in the stage's own files.

![A chosen light](pictures/lights.png)

## 8. Pictures and video

**Photo** turns the view into a camera with a viewfinder: lens, aperture, shutter, ISO, focus. **Picture** saves PNG, JPEG or WebP,
**RAW** saves a DNG, **Video** records with sound. `P` takes a picture at any time.

![The photo camera](pictures/camera.png)

### A phone as the camera\*

*Model → Phone as camera…*, *Show a code*, and scan the code with a phone in the same Wi-Fi. The phone's browser asks how you want to
move the camera; press **Allow** on the big screen, too.

![The code](pictures/phone-camera.png)

**In my hand, with the Reader app.** The phone or tablet *is* the camera: it shows what the camera sees, and on Android you walk and
turn with it (ARCore follows your steps; the first time it asks). It needs DMC Native Reader 2.0.4 or newer and **no file**: the big
screen's device draws the picture. Over the picture: ⏮ ▶ ⏭ for the motions, 📷 a photo saved on the phone, ⏺ a film recorded by the big
screen's device, − and + for the lens, `1×` for how far a metre walked goes, ⋮ for the session. One finger turns, two move, apart and
together go ahead and back. Take the view with the mouse whenever you like: the hand waits, then goes on from there.

**With my fingers, here.** The browser's page shows the picture, too, and your fingers move it: one turns, two move, pinch and twist.
No app is needed.

**The device with the scene** can be a Mac, a Windows or Linux computer, an Android tablet or phone (*⋮ → Phone as camera…*), or
Blender (below).

*Draw the scene here, from my own copy of the file* in the phone's ⋮ is for a phone with the game folder: it draws the same scene by
itself, so nothing waits for the network, and what you pick on either happens on the other. The base room, added weapons and photo
settings are not shared then.

The pictures travel through your own Wi-Fi without encryption; files are never sent. The code works once and for two minutes; a second phone gets nothing.

### The phone in a headset\*

On an Android phone: *⋮ → In a headset…*, for a headset with lenses that holds the phone (Google Cardboard and the like). You stand in the scene and look
by turning your head; each eye has its own picture, so the figure has depth. Choose the headset first; if the picture is double or bent at the
edges, change *Between the lenses* and *From the lenses to the screen* one step at a time. *Size* makes the scene a figure on a table or twice life.

Press **Put it in**, answer Android's hint about the full screen, if it shows one, and put the phone in sideways. The headset's button, or a touch of the glass: once plays or
pauses, twice makes what you face *ahead* again, held takes the next motion. *Back* ends it. **With steps** also follows where you walk (ARCore); the headset must
leave the phone's camera free. Sit or keep the floor clear, and stop when you feel unwell.

## 9. Blender\*

*Model → Open in Blender…* starts [Blender](https://www.blender.org/) with a copy of what is open: objects, UV, textures, the
skeleton with its weights and, when a motion is on, that motion frame by frame. No add-on is needed, and a Blender you already
work in is not touched. On a phone the copy is saved as `.glb`, to open on a computer.

**The add-on** (`DMC-Native-Reader-Blender-…zip`, Blender 3.6 or newer: *Preferences → Add-ons → Install from Disk*) brings the Reader's
own core into Blender:

- *3D view → sidebar (N) → DMC → Show a code*: a phone or tablet in your hand is the scene's camera, as above. 📷 saves the view on the
  phone; ⏺ plays the scene and keeps the camera's way as a new action, *DMC take*, the ones before staying in the file; *1 m walked* fits
  the scene's scale.
- *File → Import → DMC file*: a `.pac`, `.mod` or `.scm` into the scene that is open, without its motions.

The game's file is not changed, and what you change in Blender does not come back into it. Effects, collision and the game's own
shading are not in the copy.

## 10. Settings

Graphics (smooth edges, resolution, textures as pixels or smooth), the way models are lit, the background, the speed of motions,
the game folder where the Reader looks for files that belong together.

![Settings](pictures/settings.png)

## 11. Keys on a computer

| Key | | Key | |
| --- | --- | --- | --- |
| `O` | open | `Space` | play, pause |
| `Backspace` | back | `[` `]` | one frame |
| `I` | Info | `M` | next motion |
| `0` | reset the view | `C` | next look |
| `W` | wireframe | `F` | fly |
| `T` | bones | `N` | next spot |
| `H` `B` | hit shapes, body | `V` `P` | viewfinder, picture |
| `Esc` | close the panel | `F11` | full screen |

These are the keys of Linux and Windows; the Mac has a menu bar with its own.

## Your files

Work with copies of the game's files, never with the originals, and keep a backup. The Reader is made to read and not to change them, but your
files are your responsibility: [terms of use](../../TERMS.md).

## What it does not do

- It does not edit or repack files; that is the work of [DMC Rengine](https://github.com/VrUaCom/dmc-rengine-cpp).
- "Reads well" is not "works in the game": the Reader does not run the game.
- Some files are read but not understood in full; [the state of every format](../port/FORMATS.md).
