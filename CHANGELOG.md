# Changelog

This changelog distinguishes accepted `main` history from development candidates. Historical build/evidence documents remain useful provenance but are not current support claims.

## Next

- **Bytes and file map**: the bytes of the open file and what each of them is, on every platform: go into a part and back up, look for a place, bytes,
  a number or text, save the map as text. In the 342 archives of the volume at hand 98.0% of the bytes have a name; 1.3% are not explained, and say so.
- **For AI programs**: `dmc_native_reader_cli mcp <game folder>` is a read-only MCP server: find files, ask what they are, read their bytes, compare them,
  see them drawn ([how](docs/MCP.md)). The tool is in the macOS program now as well. Six more questions: a search of the whole game, a motion's frames in one
  picture, joints in numbers, what happens along a motion, a stage's places and waves, what belongs with a file.
- **macOS, iPhone and iPad: motions play smoothly again.** When a frame went to the window through a picture, every frame
  rebuilt the whole window, all motion buttons included (Dante has over 150). On GitHub's Macs with Apple silicon and a
  made-up archive of 150 motions: 6.5 frames a second before, 25 to 44 in four runs now. Each build
  for macOS now checks that playing does not rebuild the window (`apple/mac-check.sh`).
- **More of the work on all processor cores.** One set of threads for the whole program, kept between frames, instead of new ones for every pass. On them now:
  the model's points and bones, lighting, the rows of the picture, decoding of textures, the photo camera's passes. Without a graphics chip what is hidden
  behind something else is no longer textured and lit. On 2 cores at 1920 x 1080 without a graphics chip: stage st001 116 ms a frame before, 95 now; Dante 14.8 and 12.5.
  The pictures are the same to the last bit. With a graphics chip the processor's part of a frame was 1 to 3 ms and stays about that.
- **Windows and Linux: a slow frame no longer stops the window.** The view is drawn on a thread of its own; buttons, panels and lists answer meanwhile. Stage st001
  without a graphics chip: one step of the window took 21 ms before, 9 now.
- **Windows and Linux: a playing motion draws the view and its line, not the rest of the window.** Dante at 1600 x 1000
  without a graphics chip: 17.6 ms a frame before, 14.3 now; with the Textures panel open 25 before, 17 now.
- **File check** says what is in a file and not only that it was read: objects, meshes, vertices, bones and size of a model, every motion's length, pictures of
  a texture set, the shapes of a shadow; what all of it comes to; and under *Worth a look* what the bytes themselves prove: a picture without smaller copies,
  a texture number that no set beside the model has, a shadow that is not closed. A model, picture or shadow that cannot be read makes the check fail
  and is named by its slot. *Compare* names the same facts.
- **Files of numbers say what their numbers are.** Checked on all 189 stage configurations of the game: every member is read to its last byte.
  - screen effects of a stage (SEF): fog, depth of field, glow, star glare, heat haze, grain and the rest, each with its settings by name;
  - camera flights (DCA): the points, where the camera looks, the angle and how long, with a map from above; before: numbers without names;
  - cameras of a room (CAM): every record by the game's own rule: kind, zones, priority, blending, rails; before, 16 stages were read by shape only;
  - fights (EST) and the mission's script (EventTbl) in words: what each command does and what its values are;
  - event zones (EVE): what a zone does, its fog, message, orbs or secret mission; entrances (POS) with their camera angle;
  - sounds by number (dbsT), the sound memory map, the parts a cutscene shows and hides (HID);
  - collision (HITS): whom a surface lets through;
  - player settings: every number the game reads has a name: 197 of the 224 shared ones, 376 of Dante's 448 and, in a list of his own, 142 of Vergil's 168
    (rushes, turns, charges, shots, bats, summoned swords, blocks, tricks). For the others no code was found that reads them, and the Reader says so.
    `ff&A` was never a tag: it is the first of these numbers, 10.4;
  - effect records: pictures and models (E), generators (G), particles (P) and composites (V) field by field: flight, falling, life, mixing, parts and when they start;
  - the rare screen effects: mist (wind, fineness, shift with the camera), edges, line drawing.
- **The game's camera in a base room** follows the game's rule: the priority decides which camera, a rail camera looks at the player, and the view changes with
  the distance. Before: the smallest zone won, and a rail camera looked at its rail.
- No file in an archive is left without a kind in the 342 files of the volume at hand: effect records of cutscenes, an attack list of Cerberus and two
  empty room setups are named now.
- **Phone as camera**: a new session right after another one shows its picture at once, and turns about its own scene, not the one before.

## 2.2.0

- Android v162: the APK carries the licence texts of its third-party components and the terms (`assets/licenses`); the program is that of v161;
- **A phone in a headset** (Android, *⋮ → In a headset…*): the scene through two lenses, a picture for each eye, the head as the camera, and with ARCore
  the steps, too. Headset, distances, size of the world and sharpness are chosen before. The chip bends the picture for the lenses and takes the head's turn
  once more as it goes to the glass (`spider/headset.h`). Not tried in a real headset yet; hands are not seen yet;
- **Compare with another file**, in every shell, as `compare` on the command line and as `dmc_compare`: which files inside two copies differ and in what;
- the file check knows a texture set that another tool rewrote by its pictures.

## 2.1.2 — for testing

- Archives with effects open at once. Every record's picture was drawn while the file opened, for hundreds of them, whether anybody looked or not; now
  each is drawn when it is first shown. On one computer 34 archives took 81 seconds and take 0.8 (em000.pac: 5.1 s and 0.04 s,
  static_effect.pac: 8.7 s and 0.003 s); the pictures are the same to the byte;
- while only the camera moves, the light on a standing model is not worked out again;
- A weapon, motion bank or Devil Trigger body that cannot be read leaves the character as it was; before, it stayed ticked although it was not
  on the screen, and every later change failed on it too;
- macOS and iOS: a character opens with the weapons the game starts it with (they were put on and at once taken off the screen);
- MODs added to a model grow it: its parts keep their textures and places, and no file is read again. On Windows, Linux, macOS and iOS more could
  not be added after the first time, and textures already attached were lost. A new part has no textures until you attach them;
- what is put on around a character is decided in one place for every shell (`spider/orb_weaver.h`).

## 2.1.1 — for testing

- Back out of a file leads to the list it was chosen from (*Find a file* or a group of the library), with the words typed, the place in the
  list and the file last opened marked. On Android it closed the Reader before; there Back twice in the list closes it;
- The code is under the MIT License;
- terms of use and disclaimer (`TERMS.md`, English and Ukrainian): in every package, on the start page, and in the Windows installer, which asks to agree.

## 2.1.0 — for testing

- NBZ volumes open in place, on every platform: choose the game's folder, or open `DMC3-0.nbz` itself. Its directory is read at once, a file inside
  only when it is opened, checked against the volume's checksum; the volume is never written to. Companions (effects, weapons, sounds) are found
  in the volumes, too;
- several volumes: the highest number wins, as in the game; the list says which one is used, and which volume the game does not reach;
- **Find a file**: every file of the game's folder and its volumes by words of its name;
- compressed files unpack about three times faster;
- the core reads bare hands (`spider/hands.h`, `dmc_hands_*`): pinch, two pinches, a pointing finger, the open palm, the fist. For the VR view to
  come and for any program that loads the core; no shell uses it yet.

## 2.0.4 — for testing

- a phone or tablet in the hand needs no file: it shows the picture of the device with the scene and is its camera; photo and recording from it;
- the scene can be on a Mac, a Windows or Linux computer, an Android tablet or in Blender;
- the browser's page shows the picture, too;
- an add-on for Blender with the Reader's own core: the phone as the scene's camera, takes, DMC files imported;
- the core can be built as one library for other tools (`DMC_NATIVE_READER_SHARED`).

## 2.0.3 — for testing

- one scene on two devices: the Reader on an Android phone joins by the code and is the camera in your hand, walking and turning; file, look,
  action, frame and camera are the same on both, and either changes them;
- the code's page asks: your fingers in the browser, or the Reader; one goes over into the other;
- the fingers' page has buttons for the motion: before, play or stop, next.

## 2.0.2 — for testing

- enemies and bosses: 345 of their actions show effects, 184 before; Lady's pistols flash and shoot, her launcher fires;
- shots, rockets and cartridges fly with their effects;
- an effect points where the game points it, and stays where it started unless it goes along;
- Kalina Ann plays together with Lady instead of floating beside her;
- some enemies borrow effects from another enemy's file; it is found by itself in the same or the game folder.

## 2.0.1 — for testing

- fonts, textures and pages of text can be enlarged and moved, in every shell; UV maps move too;
- the lamps of the base room are no longer shown round a character, an enemy or a weapon;
- the tool bar has only the buttons a file has a use for.

## 2.0.0 — for testing

What is accepted and what is not: `docs/v2/ACCEPTANCE.md`.

- every file and archive says in plain words what it is; the full description explains itself line by line;
- a stage configuration opens in 3D: spawn points, event zones, cameras, items, effects, lights;
- Actions: every action of a character's scripts can be chosen and plays with the effects the game starts in it;
- An action plays the motion its script names: before, 1598 of 10 983 actions showed another one or none;
- Arachne's two halves, Vergil's second blade and Dante's legs while aiming move by their own motions;
- Dante's weapons in his hands and on his back, moving by their own motions; their effects come with them;
- effects that are models are drawn, grow, turn and fade as the file says;
- 2D / 3D: a stage, its collision, its lights and its places from above or in space;
- "Belongs with": from a model to its textures, shadow, cloth, hit shapes, motions and actions, and back;
- Phone as camera: a phone scans a code and its fingers move the view; nothing is installed on it;
- Open in Blender: the model, its textures, skeleton and the motion that is on, as a copy;
- a guide with pictures in English and Ukrainian, and sample files of our own (`tools/samples`);
- a published Android release is never replaced by a later build.

## 1.1.0 — Android, Windows, Linux, macOS, iOS

**Released:** 2026-12-25

- one C++ core and the same viewing tools on every platform; installers for each;
- release notes: `docs/releases/*-1.1.0.md`.

## Android v68 / 1.0.41 — accepted `main`

**Released:** 2026-09-26  
**Release tag:** `android-v68-1.0.41`  
**Accepted main:** `f4548b2475f74e438dfade4d2e3653674fc81a36`

- promoted the v60–v68 line to `main`;
- current Android versionCode / versionName is `68 / 1.0.41`;
- native product language remains target-scoped C++23;
- expanded current native registry includes model/scene, texture, archive/motion, shadow/cloth, collision and effect inspection paths;
- current release notes live in `docs/releases/android-v68-1.0.41.md`.

## Windows v1.0.0 Preview — public technical preview

**Released:** 2026-09-20  
**Release tag:** `windows-v1.0.0-preview`

- portable Windows x64 read-only preview;
- public preview supports MOD / SCM / DDS / PTX viewing;
- the public Windows artifact predates Android v68 and must not be described as feature-parity with the current Android release.

## Historical development record — Native Reader 1.0.6 / v33 candidate

**Status:** draft PR #33 on `feature/png-export-multi-mod-v27`; exact-head build/device acceptance pending; not yet part of accepted `main`.

### Modular + Spider architecture

- production `NativeModuleRegistry` contains five promoted families: MOD / SCM / DDS / PTX / EventTbl;
- every promoted format route executes through Spider Crusader while canonical adapters/parsers remain format authorities;
- composition and PTX attachment now use `dmcresource::spider::actions` instead of JNI orchestration;
- Black Widow remains the native application-state/capability authority;
- Android JNI is transport/handle/Bitmap glue only;
- `DMCNativeReader::Core` is now the reusable portable **C++23** product target;
- Android C++23 builds pin NDK r30 LTS `30.0.16248370`;
- `cpp23_profile.h` enforces the C++23 + `std::expected` contract;
- Spider C++ (`spider.cpp23`) is the embedded C++23 product-language layer above the existing Crusader/Rengine executor, not a duplicated runtime;
- canonical architecture authority is `docs/MODULAR_SPIDER_V33.md`;
- C++23 migration review/research/plan is recorded in `docs/CXX23_SPIDER_MIGRATION_2026-09-15.md`.

### Canonical Rengine / SCM

- ReaderCore pin is `caf445226c7d61841292384a10e93e4f58ae29f9`, a descendant of SCM authority baseline `809824882c60487962e99ee41f16bca7e3ccbc83` and the canonical read-side MOD attachment authority consumed by Native Reader;
- the C++23 migration does not modify the Rengine repository or submodule pin;
- SCM retail versions 0.83 / 0.90 / 1.00 / 1.01 remain supported by the canonical parser contract;
- `header +0x13` remains `lighting_reference_node_index` for SCM;
- confirmed structural resource-code family domain includes 3 / 4 / 7 / 8;
- SCM regression covers hierarchy/order/object binding/world transform through final world-space render vertices, protecting stage placement such as `st002`;
- compatibility selector and confirmed material GIF packet authority remain regression-gated.

### Multi-MOD + shared PTX bank

- multi-select canonical MOD resources compose through Spider session actions;
- the compose production action is the first path routed through the typed Spider C++23 profile while still executing the canonical Crusader plan;
- each `CompositePart` retains source-local scene/node/texture-slot authority;
- every composite part now carries stable native `AssetId` + `InstanceId` identity from `WorkspaceGraph`;
- `WorkspaceGraph` mutation APIs use C++23 `std::expected` with typed failure reasons instead of collapsing all failures to invalid-ID sentinels;
- pre-attachment synthetic slot ranges keep different source namespaces explicit;
- shared PTX attachment unions required source-local slots, parses once and decodes each required slot once;
- all compatible parts point into one slot-indexed decoded texture bank, eliminating per-part RGBA copies for the same local slot;
- distinct PTX slot identities are never merged merely because their pixel payloads happen to match;
- explicit per-part PTX replacement remains available and preserves local-slot identity;
- `composite_mod_scene_test` uses the em028-style `001/004/005/006 + em028_000.ptx` layout and requires four decoded slots instead of the former synthetic ten-slot duplication.

### PNG export + direct Bitmap transport

- the shared reset control becomes `↓` only when native Black Widow exposes `CanExportPng`;
- UV gallery exports every texture-slot map as PNG to a system-selected folder;
- an opened UV map exports one 1024×1024 PNG;
- PTX gallery exports DDS children and individual PTX/DDS images through Android SAF;
- large PTX children can be lazily decoded from retained bounded encoded bytes;
- JNI writes native RGBA directly into reusable Java-owned `ARGB_8888` Bitmaps;
- legacy Java `int[]` frame transport remains forbidden;
- JNI resource operations fail closed on C++ exceptions.

### EventTbl / legacy texture routes

- EventTbl identity requires `EVT\0` bytes and is exposed as the canonical `EventTbl` registry family;
- EventTbl now has its own Spider Crusader execution regression;
- logical `.tm2` names with DMC descriptor + DDS bytes continue through the validated wrapped-DDS path rather than a fabricated Sony TIM2 decoder;
- PTX/DDS framing and model-texture authority are consumed from canonical DMC Rengine ReaderCore.

### Android modular packaging and size gates

- versionName / versionCode are `1.0.6` / `33`;
- APK contains exactly one native DSO: `lib/arm64-v8a/libdmcviewer.so`;
- `DMCNativeReader::Core` and `DMCRengine::ReaderCore` link statically into that one DSO;
- recovery `libdmcshim*`, `libdmccore00.so`, `dlopen` and `dlsym` paths are forbidden;
- `extractNativeLibs=false`; native DSO remains uncompressed for direct mmap;
- verifier checks canonical C++23, Spider C++, NDK r30, 16 KiB APK ZIP data alignment **and** every ELF `PT_LOAD` alignment;
- verifier checks Java/JNI exact symbol parity and that JNI composition/PTX actions route through Spider;
- APK budget <= 8 MiB, native DSO <= 4 MiB, total Dex <= 1 MiB;
- old v32 recovery build with four native DSOs is explicitly rejected and must not be used as a build base.

### v33 regression cleanup

- fixed `spider_model_execution_test` after EventTbl became the fifth production module;
- fixed registry lookup from stale `EVT` to canonical `EventTbl`;
- fixed EventTbl inspection identity expectation;
- aligned `v1-hardening.yml` with v33 / 1.0.6 and added host CTest before APK packaging;
- added `spider_event_execution_test`;
- added `cxx23_profile_test` as a compile/runtime contract for C++23, `std::expected` and Spider C++;
- added/extended `workspace_graph_test` for stable identities and typed C++23 errors;
- retired the stale v27 Spider contract in favor of `MODULAR_SPIDER_V33.md`.

### Current build boundary

No v33 APK is accepted yet. Both `ubuntu-latest` and a bounded `macos-15` probe have been observed failing before runner assignment with `runner_id=0` and no executed steps. Checkout, CMake, Gradle and tests therefore did not run in those jobs; these failures are infrastructure evidence, not green or red source evidence. The temporary macOS probe workflow was removed after confirming the account-level behavior.

PR #33 remains draft until a real exact-head clean C++23 build runs the full native suite, produces a verifier-clean ARM64 APK, and the Android device checklist is completed.

## Native Reader 1.0 v26 — accepted `main`

**Accepted:** 2026-09-10  
**Accepted main:** `0148f0bd1b384fa1d2b43124b88423fd7b66c379`  
**Merged through:** PR #32  
**versionName / versionCode:** `1.0` / `26`

### v25 — UV slot gallery

- UV inspection is grouped by canonical texture slot instead of overlaying all model UV triangles in one view;
- each texture slot gets its own gallery entry and zoomable UV map with triangle count;
- PTX and generated UV children share the same native gallery/session infrastructure;
- model texture binding remains the single required-slot validation authority;
- invalid/incomplete bindings fail closed instead of guessing slot ownership.

### v26 — focused tool information

- long-press UV shows texture slots and triangle counts;
- long-press wireframe/model structure shows objects, nested mesh groups and counts;
- long-press bones/hierarchy shows explicit parent relationships, roots and invalid/unknown references without fabricating hierarchy;
- hierarchy information availability is separated from spatial-render authority;
- focused reports reuse the typed `InspectionDocument` path rather than reparsing model bytes;
- verified candidate APK: versionName `1.0`, versionCode `26`, arm64-v8a, 597,665 bytes, 19 declared JNI exports, no Kotlin runtime;
- candidate APK SHA-256: `b80be422197ff8270f67049dbdd596603b0ebcf4f41884f6b22a5936fedf4596`.

### Acceptance

- the owner confirmed the required Android device tests on 2026-09-10 and explicitly approved PR #32 for merge;
- the bounded v25/v26 regression and APK evidence was accepted with that physical-device confirmation;
- GitHub-hosted jobs on the accepted line can fail before running any step, so hosted CI is not claimed green.

See `docs/UV_GALLERY_V25.md` and `docs/TOOL_INSPECTION_V26.md`.

## Native Reader 1.0 v24 — accepted historical baseline

**Accepted:** 2026-09-10  
**Accepted v24 code baseline:** `5a69a3cde2cd4af3534ad7056ea55b09f0e91659`  
**versionName / versionCode:** `1.0` / `24`

### Size and module-boundary cleanup

- removed the unintended Kotlin runtime dependency from the Java-only Android shell;
- reduced the APK from 1,488,118 bytes (v23) to 560,703 bytes (v24), approximately 62.3%;
- physical Android device installed-size report dropped from 6.27 MB to 2.32 MB;
- reduced the public native dynamic-symbol surface from 2,951 symbols to the 18 declared JNI entry points;
- moved portable session ownership out of JNI into `resource_session`;
- moved scene materialization out of rasterization into `scene_projection`;
- centralized shared vector math and resource limits;
- kept the production module registry exactly MOD / SCM / DDS / PTX.

### Acceptance

- seven local/native regressions passed;
- arm64 APK identity, ZIP, signing, module markers and JNI export gates passed;
- owner confirmed on the acceptance Android device that all four supported file families open and PTX model texture application works;
- GitHub-hosted jobs on the tested revision failed before executing any steps and produced no useful job logs, so CI is not claimed green.

See `docs/SIZE_AND_MODULES_V24.md`.

## Native Reader 1.0 v23 — PTX model texturing

- completed the shared DDS/PTX texture path over DMC Rengine read-side codec/framing authority;
- model + PTX companion attachment validates required canonical texture slots before applying textures;
- MOD/SCM UV streams remain typed canonical inputs;
- failed texture replacement preserves the previously valid companion state;
- seven local/native regressions and verified APK gates passed;
- physical-device acceptance was confirmed before promotion to `main`.

See `docs/PTX_MODEL_V23_EVIDENCE.md`.

## Native Reader v1 clean-core transition

The repository deliberately replaced the earlier broad multi-format/recognition surface with a four-module production core:

- MOD;
- SCM;
- DDS;
- PTX.

That four-module statement describes the historical v1 clean-core transition. The current v33 candidate promotes EventTbl as a fifth bounded production module. The old HITS/TXT/index/DCA/LIG/PAC/PNST/NBZ/partial-adapter surface remains excluded from the production registry/build and preserved as backlog/reference. Future families must be promoted individually through the current modular + Spider contract with canonical/evidence-backed authority and regressions.
