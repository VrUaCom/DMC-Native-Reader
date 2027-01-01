# Every tool

[The guide](README.md) · [Інструкція українською](README.uk.md)

## In the program

The buttons under the view depend on the file: only those that do something for it are there. **\*** is newer than 1.1.0.

| Button | What it does | For |
| --- | --- | --- |
| Reset | the view as it was at the start | anything in 3D |
| Wire, Bones, Bounds, Normals | triangles, skeleton, box, surface directions | models, stages |
| Shadow | the shadow from the model's shadow file | models with `SHW` |
| Hits, Body | attack shapes one attack at a time; where the character is struck | characters, enemies |
| Stage | the collision of the stage | stages with `HITS` |
| Lights, Light -, Light + | the lamps, one after another | `LIG2`, `stNNNcfg.pac`, stages |
| 2D / 3D\* | the plan from above, or the scene | stages, collision, lights, places |
| Places\* | spawn points, zones, cameras, items, effects by kind | `stNNNcfg.pac`, `POS`, `EVE`, `CAM`, `ITM`, `STE` |
| Sound | plays it | `VAG`, `OGG`, cutscenes |
| Fly | moves the camera through the scene | stages and what stands in one |
| Break | breaks the stage's objects | stages that have some |
| UV | the surface over each texture | models with textures |
| Camera | the game's own camera at the next spawn point | stages with their configuration |
| PNG | saves the picture | textures, plans, charts |
| Info | what the file is, and everything read from it | every file |
| Photo | the photo camera | anything in 3D |

In the menus (computers: *Model*, *Scene*, *Inspect*, *Camera*, *Textures*, *Settings*; phones: **⋮**):

| Entry | What it does |
| --- | --- |
| Library | the archives of your game folder and its volumes, by kind |
| Find a file\* | every file of the game folder and its `.nbz` volumes, by words of the name |
| Add PAC, add MOD parts | more files in one scene: a weapon in the hand, a coat |
| Attach PTX | textures for a model opened alone |
| Belongs with\* | the files of the archive this one works with |
| File check | every file inside, how it was recognised, SHA-256 |
| Compare with another file\* | which files inside two copies differ and in what: vertices, textures, motions; added, removed, moved |
| In a headset\* | an Android phone behind lenses: a picture for each eye, the head turns the view |
| Phone as camera\* | a QR code; the phone or tablet that scans it shows the view and moves it with its fingers, or, with the Reader on it, is the camera in your hand; no file needed there |
| Open in Blender\* | a copy as glTF: model, textures, skeleton, the motion that is on; phones save the `.glb` |
| Save as / texture format | the textures in another block format, as a **new** file |
| Room, effects, configuration, sounds | what a stage needs beside it |
| Diagnostics | the build and the log, for reporting a fault |

## Command line

`dmc_native_reader_cli` works without a window (Linux build; the Windows build makes one as well).

| Command | What it does |
| --- | --- |
| `inspect <file> [uv \| mesh \| hierarchy \| all]` | the description as text |
| `preflight <file> [--json]` | the file check; with `--json` also what is not known of the engine and the game |
| `compare <file> <other copy>`\* | which files inside differ and in what; exit code 0 for the same bytes, 2 for others |
| `check-all <folder or volume.nbz> [--json <out.json>]`\* | every game file checked: good, worth a look, broken, and why; exit code 2 when one is broken |
| `compare-all <folder or volume.nbz> <another>`\* | two whole sets, file by file: the same, changed (which slots), only in one; exit code 2 when they differ |
| `blender <file> <folder> [motion number] [--open]`\* | the copy for Blender, into a folder; with `--open` started in Blender |
| `collision <file> [--attack]` | the collision report |
| `report <file> --json <out.json>` | one file as JSON |
| `workspace-scan <folder> --json <out.json>` | a folder of files as JSON |
| `survey <game folder> <out.tsv>` | every file of a game folder: kind, size, how it opens |
| `volume <DMC3-0.nbz> [words \| --check]`\* | what is in a volume; with `--check` every file is read and its checksum compared |
| `export <file> <out.png>` | its picture |
| `export-dng <file> <out.dng>` | the view as RAW |
| `benchmark <file> [seconds]` | how fast it is drawn |
| `tex-formats`, `reencode <file> <format> [out]` | texture formats; a copy in another one |

```sh
dmc_native_reader_cli preflight pl000.pac
dmc_native_reader_cli export pl000.pac pl000.png
```

## Building

```sh
cmake -S app/src/main/cpp -B build -DDMC_NATIVE_READER_BUILD_TESTS=ON
cmake --build build -j
ctest --test-dir build
```

Android: `gradle :app:assembleDebug`. Mac and iPhone: [`apple/README.md`](../../apple/README.md). Linux: [`linux/README.md`](../../linux/README.md).
Packages for every platform: [`packaging/README.md`](../../packaging/README.md).

## Tools of the repository

| Tool | What it is for |
| --- | --- |
| `tools/samples/make_samples.cpp` | makes the sample files of the guide: `robot.pac`, `st900.pac`, `st900cfg.pac`. Nothing in them comes from a game |
| `tools/samples/make_pictures.cpp` | makes the guide's pictures by pressing the program's own buttons |
| `tools/emulator_smoke.sh` | installs the APK on an Android emulator, opens files, checks that a crash leaves a report |
| `tools/emulator_ui.sh` | presses the Android buttons and reads the screen |
| `tools/check_jni_signatures.py` | the Java and C++ sides of the Android app agree |
| `tools/verify_device_apk.py` | checks an APK before it goes to a phone |
| `tools/measure_installed_footprint.py` | the size of the installed app |
| `tools/test_all_pac_files.py`, `summarize_pac_results.py` | opens every archive of your game folder and sums up |
| `tools/make_text_glyphs.py` | the letters for the game's Japanese, Chinese and other texts |
| `tools/mod_fix/` | repairs a community player archive; [its own page](../../tools/mod_fix/README.md) |
| `tools/research/` | where the game's program starts effects and events |
| `tools/run_phase2_*.py`, `bootstrap_phase2_self_hosted_ubuntu.sh` | the full test run on a machine of your own |

The pictures again, after a change of the program:

```sh
build/dmc_make_samples samples
build/dmc_make_pictures samples docs/guide/pictures
```

They are saved without compression; make them small before adding them (a palette of 256 colours is enough).
