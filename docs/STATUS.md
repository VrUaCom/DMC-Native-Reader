# DMC Native Reader — Status

Last updated: **2027-01-01**.

## Product target

DMC Native Reader currently targets resource data from **Devil May Cry 3: Special Edition** as distributed in **Devil May Cry HD Collection**.

## Now (2027-01-01)

- `main` holds one C++ core and the shells for Android, Windows, Linux, macOS and iOS.
- Current release: **2.2.0** for Windows, Linux, macOS, iOS (unsigned), Android (v162) and the Blender add-on
  (`docs/releases/`). What `main` has gained since is under *Next* in the [changelog](../CHANGELOG.md).
- Built and tested on GitHub's machines. Not accepted on physical devices yet:
  [what is accepted and what is not](v2/ACCEPTANCE.md).

The sections below are the history of the earlier Android line.

## Accepted `main` on 2026-10-01

- current `main`: `52210874f74d5526c2f1bd9000aaeab4594a03de`
- Android product line: **v72/v73 runtime source under review**
- Android package: `com.dmcrengine.nativereader`
- Android ABI: `arm64-v8a`
- minSdk / targetSdk: `26 / 36`
- native product language: target-scoped **C++23**
- Android release tag: `android-v68-1.0.41`

The v68 line, post-v68 FXBANK/Visual-Info integration and the reviewed Phase-2
evidence/tooling are merged into `main`. The current Lady/LEDi/FX and
MotionScript continuation is kept in `NR-Luna-v73` until exact-head CI and
physical Android acceptance are complete.

Current v73 review head: `41358b89fb08ff9ec59284a267299bbfd52e51b7`.
This head contains the Pass 01 runtime ownership/lifecycle base, the Pass 02
exact P/E/G/V child-graph presentation gate, and the targeted Shl02/V423
parent-basis correction described below. Pass 01 remains historical evidence;
the active v73 implementation surface is the current branch head.

## Phase 1 baseline review

Phase 1 was reviewed read-only against the current `NR-Luna-v73` source,
commit ancestry and project documentation before this status update.

- ✅ **Implementation baseline: CLOSED** — architecture/scope lock, C++23-first
  Native Reader boundary, canonical resource/session pipeline, raw MOT vs Script
  Play separation, generic Effect Profile Registry, unknown-profile isolation,
  nested graph ownership/copyability, exact resource gating and terminal
  lifecycle foundations are evidenced by code and reviewed refs.
- ✅ Regression coverage for the Phase 1 foundations is authored and registered
  in the current v73 CMake inventory.
- 🟡 **Execution evidence: OPEN** — exact-head configure/build/CTest has not been
  run for the current v73 candidate; no test PASS or APK/device PASS is claimed.
- ⚫ Full P/E/G/V renderer/update clocks, deterministic replay/reverse seek, JNI
  Effects ON/OFF, APK production evidence, physical Android acceptance and full
  grenade/world-collision lifecycle are Phase 2/acceptance work, not missing
  Phase 1 implementation.

Review record: [`docs/reviews/NR_LUNA_V73_PHASE1_REVIEW_2026-09-29.md`](reviews/NR_LUNA_V73_PHASE1_REVIEW_2026-09-29.md).

## Android acceptance — initial v73 device pass

The first physical test pass used the debug APK built from
`NR-Luna-v73`, source commit `55f874d575203792d86fd88cc49c3209b8db4f14`,
workflow run `36587531306`. The APK installed and passed the repository
APK verifier.

- ✅ APK installed without a crash.
- ✅ Opening through both available routes worked.
- ✅ Screen rotation from the external file manager route preserved the opened
  resource.
- ✅ MOD, SCM, DDS and PTX baseline opening passed in the first pass.
- ✅ Reopening another file did not retain stale effects from the previous file.
- 🔴 **Acceptance regression:** after opening `PL000`, then opening
  `EM028` through Native Reader and rotating the screen, the restored
  session shows `PL000`; current `EM028` disappears. The selected
  slot/costume also resets to the first entry in comparable cases.
- 🟡 Video evidence identifies the MotionScript case: in
  `em034.pac · assembled` / `Lady · costume 1`, the short yellow-white effect
  repeats around the weapon handle/body area rather than the muzzle during
  `S12` acts 5, 4 and 3 (`slot_0005.mot`, `slot_0004.mot`,
  `slot_0003.mot`). A separate rocket-like visual is briefly near-vertical.
  This remains classified as an attachment/orientation regression.
- ✅ Exact trace is closed on `NR-Luna-v73`: actions 3/4/5 resolve to
  `CEm034Shl02 -> V423` from `em034.pac` FXBANK slot 28; the visible
  presentable child is `E752`, with local `T=(60,0,0)`. The parent chain
  resolves through Lady slot20 node0, with active placement on body joint 9
  and local `T=(-8.4,-1.0,-1.3), Rz=pi`. Retail then passes V423 a
  separately normalized copy of the selected slot20 matrix (EXE
  `0x1402e7a90`, mode 3), while the Shl02 render actor keeps its own
  direction basis. The Reader now mirrors that separation in
  `41358b89fb08ff9ec59284a267299bbfd52e51b7`; the FXBANK identity and local
  data remain unchanged. See [the detailed trace](reviews/NR_LUNA_V73_ANDROID_ACCEPTANCE_PASS01_2026-09-29.md).

- ✅ v73 EXE effect runtime pass ([details](research/dmc3-shell-effect-runtime-exe-v73.md)):
  - **Root cause of the vertical, one-frame rocket:**
    - the Reader built the Shl02 direction from `(1,0,0,1)` × the full slot20
      matrix, which included the hand translation;
    - EXE `0x14016F610` drops the translation first;
    - the Reader also froze the shell at spawn and retired it after 6 frames.
  - **Shl02 now follows the EXE:**
    - start at slot20 translation + (18.6,0,12), align-Z basis;
    - flight at 30/tick for its 120-tick lifetime, then explode;
    - V543 spawns on explode, and the shell retires 4 ticks later.
  - **Effect roots:**
    - V423 is CEm034's copied slot20 muzzle matrix;
    - V377 follows the shell;
    - V543 outlives the shell.
  - **Clocks:** the V-local clock (entry at `floor(a)+1`) and the E lifetimes
    (`+0x80`/`+0x84`) are bridged.
  - **Shl03:** receives the same translation fix.
  - **Gameplay-dependent parts:** the steering (from tick 10) and the
    collision/proximity end need gameplay context, which the Reader doesn't
    have: it holds the direction and flags the updates.
- ✅ Kalina control domain follows the CEm034 entry dispatcher:
  - the component track plays with the body for acts 10, 17..32 and 40..42,
    in actor space;
  - acts 0..6 keep Kalina on the hand constraint.
- ✅ Lady model-less shells:
  - SMG burst (act 50), dual pistols (act 44), Shl05 shots (act 46) and
    the grenade (act 60) now spawn their FXBANK effects from the EXE's
    no-player paths.
  - Bank-3 pistol states and the Shl01 Kalina missiles need the player or
    arena and remain deferred.
  - [Details](research/dmc3-shell-effect-runtime-exe-v73.md).

- ✅ CEffect sprite geometry follows the EXE draw paths (mode 1 camera
  quad, mode 2 oriented quad, modes 3/4 not drawn); the slot23 shotgun hangs
  from body joint 13; Kalina no longer flashes to the back on a loop.
- ✅ Stage collision (HITS of the room):
  - a toolbar button ▦ shows the room's HITS walls and floors;
  - the collision is active whenever the room is drawn;
  - characters stop at walls and follow floors (Reader proxy: sphere r = 50);
  - the Shl02 rocket explodes where it meets the stage;
  - bullets stop there with their EXE hit effect (Shl00 V473, Shl05 V277);
  - the grenade bounces on the HITS (EXE raycast `0x1402C64F0` response);
  - EXE query `0x14005E880` and its category mask are documented;
  - a long press on ▦ (or on ◎, the hitboxes) opens the core's own account
    in the app's window (v98, spider `collision_report.h`): which HITS is
    shown (its file, the stage, the room), its sources (the first drawn),
    then one group per record kind in its drawing colour: records, floors /
    walls / ceilings, the type bits and the category bits with the known
    tests that skip them; for hitboxes the shapes by type and the attacks
    grouped by the target layers they hit;
  - the ↑ open tool sits in the toolbar only while nothing is open; with a
    file open it is *Open / replace resource* in the ⋮ menu;
  - [Details](research/dmc3-shell-effect-runtime-exe-v73.md#stage-collision-hits).
- ✅ A stage archive (st*.pac) opens as its assembled scene instead of the
  file gallery:
  - it is the same build as the room: every SCM/MOD, the PNST objects at
    their layout, and the stage textures;
  - it is drawn by the near-clipped room pass, with the camera on the first
    floor spot;
  - ▦ shows the stage's own HITS;
  - the files stay available from ⋮ → "Browse .PAC files…".

- ✅ Camera gestures with read-outs (Android, not device-tested yet):
  - **Pinch** shows the zoom (×) and the 35 mm-equivalent lens, with a log
    zoom track.
  - **Dolly:** hold one finger on one half of the screen and slide another up
    or down on the other half. The camera moves along its view axis;
    `ViewControls::dolly` is a fraction of the framing distance.
    - A model/room view shows the distance to the target.
    - A stage scene has no target, so it shows how far the camera moved.
    - Models cannot be passed through. A stage scene can be entered.
  - Model units are read as centimetres.
  - The lens assumes the renderer's 0.5 rad half-FOV on the short side and a
    43.27 mm full-frame diagonal.
  - Settings → gestures has an on/off row for the dolly.

- ✅ Stage scene fixes from the device report:
  - **Far geometry looked transparent:**
    - triangles of a soft-alpha texture were drawn only in the blend pass,
      which skips fully opaque texels;
    - a distant tower kept only its faint soft texels;
    - they now also go through the opaque pass.
  - **Wireframe (W)** draws the stage scene's meshes. Around a model it draws
    the room dimly behind it.
  - **Bones** show the joint hierarchy of every merged model (layout objects
    placed).
  - **Near-plane clipping** covers the wireframe, the HITS lines and the
    bones, so a camera inside the stage no longer streaks lines across the
    view.
  - **A .hits file** is a renderable 3D surface with its record edges
    outlined, in the viewer and as a gallery thumbnail, instead of only the
    info card.

- ✅ Line widths, collision kinds and 2K-8K (Android, not device-tested yet):
  - Settings → Render has a width row for mesh lines (wireframe, room
    meshes, bones) and for collision lines (HITS, attack shapes). The widths
    scale with the frame size, so they look the same at 8K.
  - HITS records have kinds, one per distinct `flags` value. The overlay and
    the .hits view colour each kind, and Settings lists them with their
    record counts and floor/wall/ceiling split.
    - st001 source 0: 6 kinds: `0x1`, `0x2`, `0x3`, `0x4`, `0x18000001`,
      `0x18060001`.
    - st000 source 0: 4 kinds: `0x1`, `0x9`, `0xA`, `0x18060001`.
    - The coarse source 1 of both stages has one kind, `0x0`.
    - Together that is 8 different values in the detailed sources, 9 with `0x0`.
  - **One colour per collision type, in every file (v99):** the colour no
    longer depends on the order the kinds appear in a file. Core
    `collision_color_class(flags)` picks a class and `collision_class_color`
    a fixed palette entry:
    - a known category (`flags >> 16`) wins: `0x1000` red, `0x1800`
      magenta, `0x1806` white, `0x186E` cyan;
    - any other category gets one of 8 colours by a fixed hash of its value;
    - with no category the type byte (`flags & 0xFF`) decides: 16 fixed
      colours, `0x0F` and above share the last (grey); `0x1` is blue.
    - The long-press report names the same classes in the same colours.
- ✅ UV for a stage (v99): an opened st*.pac has the UV tool; the UV gallery
  shows the stage mesh's UVs per texture (st006: 13 maps, st002: 25).
- ✅ Picture and video from the ⋮ menu (v99): two squares, 📷 *Take a
  picture* (the same as the three-finger tap) and 🎥 *Record a video* (⏹
  *Stop recording* while it runs, no sound; leaving the app stops it).
- ✅ Photo and video camera (v100, core `spider/camera.h`): 🎛 *Camera
  settings* in ⋮.
  - Picture: file, quality, size up to 8K, shape, self-timer, burst.
  - Video: size up to 4K, shape, frame rate, bit rate, H.264/H.265, key
    frames, a time limit, motion blur.
  - Lens: focal length, vignetting, distortion, fringing.
  - Aperture (v101): the f-number, depth of field (focus auto or a
    distance), blade count (bokeh shape), bright bokeh.
  - Picture size by megapixels (v101): 2 … 64 MP in the picture's shape.
  - v102:
    - RAW as DNG (linear RGB or a Bayer RGGB mosaic), and RAW + JPEG.
    - 100, 124, 150 and 200 MP pictures, drawn in tiles of the same camera.
    - Lenses up to 400 mm.
    - The 2.35:1 shape for pictures and videos.
    - Pictures render and save on a worker thread.
  - v103:
    - One camera for pictures and videos: one frame and one camera mode;
      separate 📷 and 🎥 squares.
    - f/0.5, f/0.95 and f/1.2.
    - ISO 25 … 4 000 000 in real steps: thirds of a stop to 102400, then
      whole stops.
    - Shutter 30 s … 1/2000 in thirds of a stop.
    - A circular polarizer turned with two fingers in camera mode.
  - v104: camera mode as its own mode:
    - The 📷 button beside ⋮ goes in and back out.
    - The two bottom rows become the camera's bar: the core's dials (each
      opens its settings in place) and the shutter, record, play/pause,
      settings, reset and back buttons.
  - v105: the gyroscope (3DoF), camera mode gestures, and the drone:
    - Turning the phone turns the camera: horizon locked or following the
      phone, sensitivity, smoothing.
    - Exact roll.
    - Three fingers roll the camera or step the EV; a two-finger tap levels
      it.
    - Focus by touch: double tap, AF lock, and the right-edge focus ring.
    - The volume keys are the shutter (hold: video).
    - ℹ explains it all in the app.
    - ✈ became the drone (its own picture), also in the camera bar.
    - [Details](CAMERA_PHOTO_VIDEO.md).
  - v106: walking with ARCore (6DoF):
    - 🚶 in the camera bar: steps, crouching and standing move the drone's
      eye, with a walk scale and the height following you or fixed.
    - ARCore is optional; the first time there is an ARCore note and the
      camera permission is asked.
    - The gyroscope's turns now follow the drone's convention.
    - The drone buttons show the user's drone picture
      (`res/drawable-nodpi/ic_drone.png`, 160 px).
  - v107: camera settings in squares:
    - Every dial and option is an equal square tile.
    - Short option names, with the explanations as hints.
    - An open dial's settings show at the top of the view, over it.
  - v108: camera mode's camera is free in space:
    - It is the fly camera without sticks, so it turns where it stands
      instead of round an orbit point.
    - The drone adds the sticks.
    - Leaving camera mode orbits again with the same picture.
  - v109: performance work starts
    ([PERFORMANCE.md](PERFORMANCE.md)):
    - The benchmark prints each frame stage (core `frame_profile`).
    - The camera passes run on every core: 1080p went from 212 to 69 ms.
    - No alpha pass after the GPU read back.
    - A five-step plan.
  - v110: the photo camera's development runs on the GPU:
    - The look, the lens and the polarizer.
    - The depth of field, from the GPU's depth; the auto focus reads a
      16 × 16 middle.
    - Sharpening.
    - The software depth render and the CPU passes are gone from GPU frames.
    - Checked with Mesa llvmpipe on the desktop.
  - v111: the horizon holds the world's level as the phone tilts.
    - Horizon "World" is the start; "Screen" is the gimbal.
    - The roll is part of the camera's projection on the CPU and the GPU,
      so a rolled frame is drawn at its own size, and the GPU develops it.
  - v112:
    - Camera mode is never kept, so the app and opened files start in the
      standard view.
    - One finger aims the free camera (right looks right, down looks
      down).
  - v113:
    - Camera mode films a cutscene through its own cuts: entering camera
      mode, the gyroscope and starting the cutscene no longer take its
      camera away. A finger still takes it, and ⋮ → Cutscene camera gives it
      back. The viewfinder shows CUTS while the cuts drive the view.
    - A playing cutscene or motion keeps moving while the gyroscope, a drag
      or the camera bar ask for frames (those requests carried no frame and
      held the motion still until camera mode was left).
    - GPU frames go straight to the screen (Settings → Graphics → Show
      frames): no read back to the CPU and no picture handed over again.
      Frames with lines, markers or bones, videos and pictures still go
      through a picture. A cutscene's fade is drawn by the GPU.
  - v114:
    - Turning the phone no longer reopens the scene: the activity takes the
      orientation change itself, so the session, the camera, the motion and
      the bars stay as they are, and the view lays itself out again.
    - While the gyroscope or walking is on, the app keeps its orientation
      (core `camera::holds_screen_orientation`).
    - 📱 in the camera bar turns the app to the other orientation and keeps
      it there; holding 📱 lets the phone turn it again.
  - v115:
    - Turning the ISO, the shutter or the aperture in Auto exposure goes to
      Manual, where they set the brightness (Auto keeps it, so they barely
      changed the picture). An Auto ISO becomes 100 so the picture starts
      where it was.
  - v116:
    - Pictures are exposed over the shutter: a playing cutscene or motion
      (and its camera) blurs at slow shutters, frozen at fast ones.
    - Holding (Tripod / Hand-held / Stabilised) shakes slow hand-held
      pictures; with the gyroscope the phone's own turns blur them. SHAKE in
      the viewfinder warns.
  - v117:
    - The GPU draws the lines, crosses and labels (hitboxes, room collision,
      stage markers, bones) itself, so those frames also go straight to the
      screen without a read back.
  - v118:
    - A cutscene archive's script and name lists show as SCRIPT and NAMES
      (.txt) instead of BIN, and the PAC after a name list shows the names
      of its files (m07_c00_movie.pac read through, CUTSCENES.md).
  - v119:
    - A cutscene's effect manifest (`G 105`, `P 228`, ...) shows as FX-IDS,
      and a PNST after a name list shows its names too (m07_b00.pac read
      through, CUTSCENES.md).
  - v120:
    - ⋮ → Browse .PAC files… for cutscenes: the archive's files as a
      gallery.
    - Opening a cutscene's container names its files from the name list
      before it (Set texts, models, motions, cameras, effect ids); empty
      clip texts show as EMPTY.
  - Shaders: 67 GLSL ES shaders of our own that behave like the HD
    port's, written clean-room from behaviour specifications
    (`docs/cleanroom/`, `app/src/main/cpp/shaders/nr/`).
  - v121:
    - The 67 DMC3 shaders are in the Reader: the core holds them with the
      game's names (`dmcresource::nr`, docs/SHADERS.md), the GPU compiles
      all of them, and draws models and vertex-coloured stages with the
      game's (dmc3_mod, dmc3_efm, dmc3_stg and tex_col_mod2, with fog). The
      picture stays as before; fog follows the game's curve.
    - Settings → Graphics → Shaders (GPU): DMC3 or the Reader's own; the
      Renderer info lists the shaders of the last frame.
  - v122:
    - ⋮ → Effects (play any): every V, G, E and P of the loaded banks (the
      file's, the stage effect bank, a cutscene's) loops at the model's
      feet, or in the middle of the picture with a free or cutscene camera.
    - Each row names the game classes whose code starts it: a catalog of
      all 875 effect spawn calls of dmc3.exe (research
      dmc3-effect-spawn-sites-v122.md).
  - v123:
    - em000 family: every event code the AI commands send now plays, not
      only the scythe's (G75, V105, V26, V274, G152, P44, V15 + G13, ...),
      from tables generated by running dmc3.exe's handler and commands in
      an emulator (research dmc3-em000-events-v123.md).
    - ⋮ → Effect bank (st*_effect.pac, static_effect.pac): any effect bank
      joins the Effects list; each row names its bank.
  - v124 (from the Rengine gates archive, written clean-room from two
    specifications in `docs/cleanroom/specs-v124/`):
    - Object material: every MOD and SCM object passes its nearest-filter
      flag and part alpha (128/255, or 1 above 0x80) to the GPU batches
      (`game_material.h`).
    - Settings → Graphics → Stage lights (experimental): the stage
      configuration's LIG2 table lights the DMC3 stage shader (four point
      lights) and the models' rig, through the game's choice of the four
      lights (`game_lights.h`). Off by default; that LIG2 is the game's
      live light source is not proven (research dmc3-gates-archive-v124.md).
  - macOS 0.1 (`apple/`): a SwiftUI shell over the C API for Apple silicon
    and Intel Macs, built by `apple/build-mac.sh` (CMake for the core with
    FFmpeg off, SwiftPM for the shell, an ad-hoc signed .app). It opens
    files (⌘O, drop, Finder), shows a texture's picture or the 3D view
    drawn by the CPU renderer (drag to turn, pinch to zoom), lists an
    archive's files with Back, and shows Info with the file health dot.
    The core now builds with libc++ (Apple's library): `EffectChildSpan`
    replaces a std::span of EffectChildRef inside EffectChildRef, and the
    crash recorder reads Apple's signal context. Checked on Linux: the core
    and its 54 tests with clang + libc++, and the Swift wrapper
    (`ReaderCore.swift`) against the real core on MOD, SCM, PAC and stage
    files. Not yet built on a Mac.
  - v151: after a v150 report of the reader closing on every MOD and SCM
    (gone after a reinstall, so saved data of an older version; not
    reproduced), the reader no longer closes without a trace.
    - A fatal native signal (`crash_recorder`) and an uncaught Java exception
      each leave a note; the file being opened is remembered until its first
      frame. The next start joins them into one report with a Share button.
    - The file the reader closed on opens as its description
      (`open_resource_description`: no format module runs, nothing is drawn)
      with "Draw this file again".
    - Settings has "Reset saved data", the same as a reinstall.
    - Defects of the review: animation card names are cut by characters, not
      bytes; every string to Java goes through one UTF-8 check
      (`text_utf8.h`); the open plan runs under the session lock again; JNI
      local references are freed per row.
    - `tools/emulator_smoke.sh` runs an APK on an Android emulator (start,
      open each test file, the crash notes and the description reopen);
      `-PdmcAbi=x86_64` builds for it; `tools/check_jni_signatures.py`
      compares the 147 natives on both sides. v151 passed all three.
  - v150: an SCM whose streams are laid out mesh by mesh (positions,
    normals, UVs and colours of one mesh, then the next) opens as its model
    instead of the raw description. The canonical parser reads every stream
    through its record offset and rejects such a file for placement alone;
    `scm_layout_compat` accepts it when placement is the only error, every
    stream was read in full and no two streams overlap, and the session
    carries a non-canonical note (the orange dot). Checked on a 5-object,
    67-mesh statue (sm0994): it draws whole from every side.
  - v149: the C API for the Apple shells (`app/src/main/cpp/capi`,
    `dmc_reader.h`, Swift module `DMCReader`). It mirrors what the Android
    shell asks over JNI: open (the core's open plan), children, state bits,
    the welcome and Info text, file health, a texture's own picture, a
    frame of the view into the caller's buffer (the CPU renderer works on
    any machine), the settings rows and their meaning, and the animation
    strip. `c_api_test` uses it from plain C and draws a texture and a
    model. File health's late notes merge is the core's
    (`file_health::session_report`), shared by JNI and the C API.
  - v148: Spider first, step 5a. The animation strip is the core's
    (`spider::actions::motion_strip`): one card per MOT (the session's
    library, then the staged ones), the Script Play buttons each really has,
    the pack boundaries and every label, in one call instead of six natives
    per card. `motionLibraryCount`, `motionLibraryName` and
    `motionLibraryPackSlot` are gone.
  - v147: Spider first, step 3. What a new base room keeps is the core's
    (`spider::actions::after_new_room`): its own stage's effect bank and
    configuration stay, another stage's go, and the missing ones of its own
    stage are named for the game folder search. The preset squares' stage
    name comes from `preset_label`. The shell keeps the files, the
    preferences and the folder search.
  - v146: Spider first, step 4. The Settings window is the core's
    (`spider/viewer_settings`): every row's section, label, choices, the
    value each choice stores, its default, its hint and how the shell keeps
    it, plus what the stored values mean (GPU state, the render flags with
    background, room line opacity and room animation, frame size and pace,
    the benchmark's summary). The Android shell draws the rows generically
    and fills two slots (the benchmark, the collision kinds); the base room
    and the game folder stay its own. Stored preferences keep their keys and
    types. Seven JNI setters give way to `settingsSchema`,
    `settingsSelection`, `applySettings` and `benchmarkSettings`.
  - v145: Spider first, steps 1 and 2. The open session's Info is written
    by the core (`spider::actions::session_info_text`: STRUCTURE, NOT
    CANONICAL, SESSION / EVIDENCE, NAVIGATION, STAGED COMPANIONS); the
    shell passes only its title, the navigation depth and the staged files.
    How a picked file opens is decided by the core (`open_resource`): an
    assembled PAC, a stage's room, the file itself, or the rejection text,
    plus whether a stage effect bank is also the room's effects. The JNI
    natives `info`, `inspection`, `nonCanonicalNotes`, `assemblePac`,
    `openStage` and `isStageSession` are replaced by `sessionInfoText` and
    `openResource`, which a C API for the Apple shells can mirror.
  - v144: the 🎥 game camera is a square of the bottom tool bar (beside
    Info) instead of the Stage Ops frame, so each spawn point is one tap
    away. It shows for an opened stage whose own configuration has a CAM
    camera at a spawn point (Black Widow `CanGameCamera`, bit 38).
  - v143: 🎥 Game camera in Stage Ops. In an opened stage whose
    configuration has spawn points under a CAM camera, the Stage Ops frame
    carries a 🎥 square beside its title. Each tap shows the game's camera
    at the next spawn point, round ("Spawn point 2 (2 / 4): the game's
    camera"; core `next_game_camera`, `game_camera_count`). The base room's
    ⇄ square no longer shows over an opened stage, where it moved the
    hidden base room.
  - v142: "Next spot" (the ⇄ square in ⋮) steps through the base
    configuration's spawn points (POS) when it has any: the model goes to
    each in turn, with the game's camera there, and the choice is kept
    with the base room. Without a configuration it steps through floor
    spots as before (core `next_base_spot`; the native is `nextBaseSpot`).
  - v141: the audit's last three points.
    - **Floor spots** are ordered as a walk (core `order_spots_as_walk`):
      "Next floor spot" steps to the nearest neighbour instead of across
      the room. The first spot stays.
    - **A motion's detail** says whether it scales bones
      (`MotionClip::scales_bones`, 16 frames sampled when it loads).
    - **Cleanup:** the unused natives `render`, `renderEx`, `setMotionFrame`
      and `clearMotion` are gone, along with the core's `stage_marker_card`
      (the shell uses spider `marker_card`) and `mesh_floor_shadow`. The
      JNI bridge now has 151 natives, each implemented and called.
  - v140: the game's camera in the base room. Choosing a spawn point in
    Settings → Base room puts the model there and resets the view to the
    camera the game has of that place: the base configuration's CAM zone
    that holds the model (core `choose_base_spawn`, and `stage_start_view`
    for a model in the base room). The zoom gives the model the size it has
    in the game's frame. The room's own spot (or no CAM zone there) keeps
    the usual view.
  - v139: LIG2 and Stage Ops say what they hold.
    - **Info of a LIG2 table** (a stage configuration's slot 1) now reads
      it through `game_lights`:
      - the lights (point / directional);
      - the two ambients, and how many static lights are kept;
      - how many lights stage objects (mask 1) and models (mask 2) can pick;
      - one row per light: type, flags, rgb, position, reach (black flag-4
        records marked as a possible shadow direction);
      - the raw words below that.

      The one-line summary no longer calls +0x04 a version.
    - **Stage Ops Config row:** with a configuration loaded, it adds its
      lights, spawn points and placed effects (long press).
    - **Another stage's archive:** an effect bank or configuration of
      another stage than the room shows in orange ("another stage's"). It
      can be removed with ✕.
  - v138: file health (core `file_health.h`). Each file is checked as it
    lies on disk when it opens.
    - **Red: the game would not load it.** The file is empty or all zero,
      the PAC is cut short (slots past the end), or it holds something else:
      the Reader's own diagnostics log, a ZIP, a picture or a web page under
      a game name.
    - **Orange: small mismatches.** A copy's name (" (1)", "copy"), a space,
      a doubled extension, .pac without a PAC inside, contents no reader
      takes, or parts read in a way the game's data is not specified.
    - A dot on the Info button carries the colour. It replaces the orange
      triangle in the title bar.
    - Info has three squares at the bottom: ✕ close, ⇩ download what is
      shown, and ⚠ the health report. ⚠ turns into ℹ to come back.
    - All 30 sample game files read fine; the overwritten st001cfg.pac is
      red.
  - v137: ⋮ shows Stage Ops for a stage opened as its scene only; around
    a model (e.g. pl000) the base room is built in Settings → Base room.
  - v136: a configuration loaded into the base room says "Base room
    config": its light, fog and effects are in the room, and Settings →
    Base room → Spawn point puts the model on a spawn point. There is no
    "hold a marker" and no view reset.
  - v135: fix: picking stage effects wrote the diagnostics log over the
    picked file (v72-v134). The effects picker and the diagnostics export
    had one request code (1014), so the picked file went to the export.
    - The diagnostics export now has its own code.
    - The build stops on a repeated request code (`checkRequestCodes`).
    - A configuration overwritten that way is named as such ("holds the
      Reader's diagnostics log").
  - v134: Stage Ops rows are one line, the height of a square button (a
    long press tells the rest); the base room squares stay level; a
    configuration that does not read says what its first bytes are.
  - v133: five base rooms, ✕ in the Stage Ops rows, a game folder.
    - Settings → Base room has squares 1-5. Each base room keeps its own
      room, effect bank, configuration and spawn point; base room 1 keeps
      the files of the single base room before. A square shows the stage
      it holds.
    - Each Stage Ops row (Settings and ⋮) ends in a square ✕ that removes
      what is loaded. The separate "Remove …" buttons and the ⋮ "Remove
      stage config" row are gone. The opened stage itself and the sounds
      have no ✕.
    - A new room clears the previous stage's effect bank and configuration
      (both kept when they belong to the new stage).
    - The base room's configuration brings light, fog and placed effects,
      no markers; markers show over a stage opened as its scene only. Its
      spawn points (POS, core `stage_markers::spawn_points`) are a list to
      put the model on, kept with the base room.
    - Settings → Game folder (a folder chosen once): picking stNNN.pac
      finds stNNN_effect.pac and stNNNcfg.pac (core
      `stage_markers::stage_archives`) and loads them, for the base room
      and for an opened stage that has none kept. Stage sounds: not read
      yet.
    - In a stage scene the ⋮ Stage Ops Room row opens another file.
  - v132: the base room and Stage Ops are separate (core `stage_slot.h`).
    Each keeps its own effect bank and configuration.
    - Settings → Base room is the surroundings every model, enemy and
      character stands in. It is kept across starts.
    - A stage archive opened as its own scene starts clean: none of the
      base room's companions. What ⋮ → Stage Ops adds to it belongs to that
      stage only. It is kept per stage (stage_stNNN_effect.bin / _cfg.bin)
      and comes back the next time that stage is opened.
    - The frame's title says which set it is: "this stage only" or "base
      room".
  - v131: stage configuration fixes and the Stage Ops look:
    - the configuration is read through the picker's descriptor, as before
      v130; if the copy into app storage fails it is still loaded;
    - a failure says how many bytes arrived;
    - another stage's configuration (e.g. st006cfg kept from the last
      start) is not drawn over this stage, and its Config row asks for this
      stage's file;
    - Stage Ops rows are buttons shaped like the square ones: grey while
      missing, green when loaded.
  - v130: Settings → Base room is built from the same four archives
    (the Stage Ops frame of the room loaded there):
    - the room, its effect bank and its configuration, each tapped to add
      or replace;
    - the configuration is now kept like the room and the bank, and comes
      back on the next start;
    - Remove rows for the bank and the configuration.
    Any room can thus be put together to look at enemies and characters in
    it.
  - v129: ⋮ → Stage Ops, a frame under the squares with the four archives
    of a full stage:
    - 🏛 Room (stNNN.pac), ✨ Effects (stNNN_effect.pac), 🗺 Config
      (stNNNcfg.pac), 🔊 Sounds;
    - each row names the file loaded (green) or the one to add (amber), and
      a tap loads it;
    - the effect bank and configuration rows moved there from the list;
    - stage sounds are not read yet, and their row says so.
    Why adding st001's bank and configuration seemed to change nothing:
    - st001cfg.pac places no effects (no STE records), so its bank only
      fills ⋮ → Effects (play any);
    - its configuration adds the fog and the markers.
    - st002's placed G effects do draw, but they are small and outside the
      start view.
  - v128: Stage lights follow Gates 47-48 (clean-room revision 4,
    `game_lights::stage_rig`):
    - Masks:
      - models ask with mask 2 (their constructor's), so they get the
        directional lights and the second ambient;
      - the stage asks with mask 1, so it gets the point lights (at most
        the table's static count) and the main ambient.
    - Stage packing: light position, falloff = the record's aux, and colour
      × 1/255. The vertex colours are taken as 0..1 in the game, so the
      Reader divides by 255 once more (best reading, not proven).
    - Stage normals reach the shader at unit length.
    - No scale set by eye is left.
  - v127: with Stage lights on, a model's rig is the game's (Gate 47,
    `0x1402FC850`; clean-room revision 3, `game_lights::model_rig`):
    - up to three lights, each a unit direction with its colour dimmed only
      by the record's aux attenuation (no longer by the score);
    - the LIG2 ambient (header +0x0C..+0x10) as the constant term, instead
      of a value set by eye.
    The stage's point lights keep the Reader's scale; the low mask bits are
    still the Reader's.
  - v126: the source of the stage lights is proven (Gate 46): the game
    copies cfg PAC slot 1 (LIG2) into `CLightStatic` and links its
    records into `CLightMgr`'s main list, which the selector reads. The
    setting stays experimental, because the masks and the light scale are
    not known yet.
  - v125: the stage lights choose their four lights as `0x1402EE560` does
    (revision 2 of the clean-room specification, after Gate 46):
    - flag 4 with mask bit 0x10;
    - insertion into four slots in list order (ties keep the first four,
      later ones ahead);
    - the manager's single light with mask bit 2.
  - Exposure: auto/manual, ISO, shutter, compensation, highlights, sensor
    noise.
  - Colour: white balance in kelvin, picture styles, contrast, saturation,
    sharpness.
  - A live viewfinder: the frame, a grid and the settings line.
  - Every setting starts at a value that leaves the picture as rendered.
  - [Details](CAMERA_PHOTO_VIDEO.md).
  - Resolution adds 2K (2048), 4K (3840), 5K (5120), 6K (6144) and 8K (7680)
    px on the long side. They render larger than the screen, and are shown
    by the software canvas (a bitmap over 100 MB or 4096 px cannot go to the GPU).
    While the view moves a preview of at most 1024 px is shown. If memory
    runs out the next lower size is chosen and stored.

- ✅ Room effects and the faint room (Android, not device-tested yet):
  - **Room mesh lines behind a model** (wireframe mode, the purple lines):
    Settings → Render has an opacity slider from 0 % (hidden) to 100 %
    (opaque) in 10 % steps, default 50 %. A stage opened on its own keeps its
    white wireframe.
  - **Stage layout keywords** (`# GAME`, traced from the stage files):
    - `uv part, texture, U, V` scrolls a texture: the sky's clouds move
      (rates read as 1/4096 texture per game frame, an inference).
    - `eff V 98` + `epos x, y, z` keeps an effect on an object (the burning
      drums of st002).
    - `beff` (effect when broken), `bmodel`, `item`, `vital`, `hit`,
      `lockon`, `special`, `# SET LIGHT` and `# DOOR` are recorded but not used.
  - **Stage effects:** choose `st*_effect.pac` (an FXBANK) in Settings → Room
    or the ⋮ menu of a stage. Opening such a file also loads it. The layout
    effects play from it in a loop (period from the E lifetimes).
  - **Effects placed by the stage configuration (v90):** a `stNNNcfg.pac`'s
    STE records are effects of the stage's bank: u16 dispatch kind (0 P, 1 E,
    2 G, 3 V), u16 effect id, position, rotation in degrees, scale (an
    inference from the data: st006cfg's ten records are all `V 98` at scale
    0.5, the only V of `st006_effect.pac`: the fire E 7 and its glow E 154 in
    the gargoyle mouths of the walls and over the floor). With the stage's
    effect bank and configuration loaded (same stage number) they play with
    the layout effects (`stage_markers::placed_effects`); `room_animated`
    (core) keeps the view redrawing.
  - **Layout states and fog (v91):** `# SET n DUMMY` objects (a cutscene's,
    st006's ice shards parked 5000 to the side) are not drawn; a STAY set
    whose `# SET` comment says broken (Shift-JIS 壊れ, st006: 101 / 103 / 105,
    the entrance ice, Cerberus' ice and the upper fence broken "for the
    demo") is the broken state of the STAY set before it at the same pos:
    the room shows the intact one, the break toggle swaps them
    (`stage_room::layout_sets_shown`). The configuration's SEF section 2 is
    the stage's depth fog, read like a cutscene's GFG (st006: 1000 .. 2360,
    grey at 0x34 of 0x80; st001 writes the distances the other way round,
    2100 / 1680, warm grey at 0x51; an inference from those files).
  - **E sprites are coloured and animated (v90):** the E record's colour
    track at +0x174 has the layout of a P track (four 20-byte keys, PS2
    colour 0x80 = 1.0; enable / loop / ease at +0x1C4..+0x1C6), played at
    the effect's age; +0x1C8 = 2 draws additively (both st006 fire records).
    The A animation advances a frame every `frame_time` ticks of the
    effect's age (looping from its loop frame) instead of holding frame 0.
    Both are read from the data (94 E records of the cutscenes and st006),
    not from a traced E draw.
  - **Model numbers:** layout model k is the PNST entry in slot 10·k (st002
    has slots 10, 30, 40, 50 only), no longer the k-th entry.
  - **Additive / subtractive room geometry** (light shafts) follows the vertex
    blend channel.
  - **P records are drawn** (all 109 of the corpus: CPtclSprt00 quads 83,
    CPtclPoly00 triangles 12, CPtclLine01 streaks 14): a burst with friction,
    gravity, a 3-segment colour track with per-vertex colours, per-layer local
    transforms and the GS ALPHA blend (alpha or additive), ported from
    `dmc3.exe` and replayed against emulated runs (synthetic truth in
    `particle_test`; all 109 real records compared over 12 ticks)
    (v97: an E sprite's pivot is on the screen, whose y runs down: the fire
    E 7, 60 x 120 pivoted at 30 100, rises from 20 below its root to 100
    above, its glow E 154 sitting 40 up at the flame's middle; st002's
    burning drums burn on top again, st006's gargoyles inside their mouths)
    (`docs/research/dmc3-particle-sprt00-exe-v75.md`). Random draws use a fixed
    seed. Classes 0, 2, 5 (no corpus record) are not drawn.
  - **G records are drawn** (all 74 of the corpus): the generator is replayed
    (spawn schedule, jitter, scale ramp, drift / C-clip motion, follow mode) and
    each spawned P / E / G / V child is drawn at its own age. The port reproduces
    every emulated spawn event of the 74 real records and of three synthetic
    scenarios (`generator_test`) (`docs/research/dmc3-generator-exe-v76.md`).
    Fixed seed; the G -> G path is not emulator-checked.
  - **Effect trigger recon (v77):** the enemy event channel (handler
    `0x1401C3130`, codes -> effects from an emulator run), the AI command
    tables of em000..em007, the sand death schedule, Nevan's spawn helpers,
    the player / weapon spawn sites and the stage keywords `beff`, `SET LIGHT`
    and `DOOR` are mapped in `docs/research/dmc3-effect-triggers-recon-v77.md`.
    Nothing new is drawn yet.
  - **em000 family attack effects (v78):** in Script Play, CEm000..CEm004
    show event code 3 (E42 + V42, x2, following the weapon part) at the
    frames the EXE AI commands wait for: actions 62 (40, 50), 66 (30), 68 (40,
    50), 82 (76), 84 (180), 85 (100), 87 (30). The table comes from emulated
    runs of every `CComEm000` command (rengine
    `docs/research/dmc3-em000-attack-effects-2026-10-01.md`); on the data it
    is the sand whirl of the teleport attacks. Test `enemy_effects_test`.
  - **Reverse kept in Rengine:** the v72..v77 effect reverses, a snapshot of
    the EXE facts that lived only in Reader comments, the fx analysis /
    emulator tools and the costume tools are in `VrUaCom/dmc-rengine-cpp`
    (branch `claude/devil-microy3-decompile-port-2v8pne`, commit `eae720e`):
    `docs/research/dmc3-effect-runtime-2026-10-01.md`,
    `dmc3-particle-p-records-2026-10-01.md`, `dmc3-generator-g-records-2026-10-01.md`,
    `dmc3-effect-triggers-2026-10-01.md`, `dmc3-native-reader-code-facts-2026-10-01.md`,
    `research/exe/fx/`, `tools/dmc3-costume-tools/`.
  - **Missing buildings in the render (the "LOD" report):** the room pass
    dropped triangles whose vertex normals pointed away from the camera, and
    stage normals are not reliable (whole far buildings faced "away"). There
    is no back-face cull now; the depth buffer hides what is behind. A render
    and the wireframe from the same view now agree on st001 and st002. The
    dark gap at the far end of the st002 street is empty in the wireframe too.

Acceptance disposition: APK installation and baseline opening are green, but
rotation/state restoration is NO-GO for Android acceptance until the current
Native Reader session, selected resource and selected costume/slot survive
configuration change. The Shl02/V423 parent-basis fix is now committed, but
still needs exact-head build plus APK/device retest. No APK/device validation
is claimed for this code pass.

## Phase 2 evidence integration

Phase 2 is already merged into `main` through merge commit
`bfdb99f2520b71d852bb299b5a07881131e80aa0`. Its product code and Spider/C++23
core are not a pending merge candidate.

The retained Phase-2 branch `phase2/consolidated` is an immutable historical
snapshot. The exact-head tooling remains active as regression infrastructure,
but it must target the reviewed current commit rather than the old branch.

The v73 runner now inventories the inherited Phase-2 tests plus the current
MotionScript/effects tests. Preflight is diagnostic only and does not replace
the exact-head build/evidence run.

## Branch architecture

- `main` — shared C++23 Native Reader core;
- `platform/android` — Android shell and APK integration;
- `platform/windows` — Windows shell and portable artifact integration;
- `platform/ios` — iOS shell integration;
- `NR-Luna-v73` — current Lady, FX and MotionScript/effects core continuation.

Historical feature, CI and phase branches remain available as source evidence;
cleanup must preserve their exact heads/tags before any retirement.

## Platform status

### Android — current public release

**v68 / 1.0.41**

The current Android release carries the v60–v68 development line, including expanded model/composite handling, animation and motion work, PAC-driven assembly, cloth/coat behavior, room backdrops, improved rendering, gesture controls and the broader native module registry now present in `main`.

See [`releases/android-v68-1.0.41.md`](releases/android-v68-1.0.41.md).

### Windows x64 — technical preview

**v1.0.0 Preview**

The currently published Windows artifact is an earlier technical preview. It provides portable read-only MOD / SCM / DDS / PTX viewing through the shared native architecture.

It is **not** yet a released Windows equivalent of Android v68. Windows parity/update work should be tracked separately and only promoted when a newer Windows artifact has been built, verified and published.

## Current native module registry

Current `main` registers:

- models, scenes, collision: MOD, SCM, EFM, SHW, HITS, collision shapes and index
- textures: DDS, PTX
- archives: PAC, PNST, effect banks, NBZ volumes
- motion and scripts: MOT, TSC, CLT, motion scripts, enemy action scripts
- stages: POS, EVE, CAM, ITM, STE, EST, SEF, LIG2, DCA, `.index`, TXT
- events and cutscenes: EventTbl, DEMO, its cameras, CLIPS
- sound: VAG, OGG, sound headers, dbsT, SPUMAPDT
- numbers and text: player settings, move settings, coat states, HID, MSG, TEXT, FON
- recognised: WMV, IPU

How each one is shown and what is not understood yet: [`FORMATS.md`](port/FORMATS.md).

A module being registered does not mean every semantic field of that format is fully reverse engineered. Unknown semantics remain explicitly unknown.

## Architecture boundary

```text
resource bytes
  -> bounded probe
  -> NativeModuleRegistry
  -> canonical native / DMC Rengine authority
  -> DMCNativeReader::Core
  -> session / inspection / rendering
  -> Android or Windows shell
```

DMC Native Reader remains **read-only**.

Editing, rebuilding and repacking belong to DMC Rengine / authoring tooling rather than Native Reader.

## Naming policy

Use the official names:

- **Devil May Cry HD Collection** — collection.
- **Devil May Cry 3: Special Edition** — game.
- **DMC3** — shorthand.

Do not use “Devil May Cry 3 HD Collection” as a product title.

## Immediate work

1. keep Android release documentation and source identity synchronized;
2. run exact-head validation for the current v73 review head;
3. complete Lady effects renderer/lifecycle coverage and physical Android acceptance;
4. bring the Windows implementation forward from the public v1.0.0 Preview baseline toward current shared-core parity;
3. keep platform-specific release claims scoped to artifacts that were actually built and published;
4. continue promoting deeper resource behavior only with bounded native parsing, evidence and regressions;
5. keep editing/writing outside Native Reader.
