package com.dmcrengine.nativeviewer;

import android.graphics.Bitmap;

public final class NativeBridge {
    static {
        System.loadLibrary("dmcviewer");
    }

    private NativeBridge() {}

    public static native long open(int fd, String filename);
    /** The open model with more MODs as parts, a new session: the base's parts keep their textures and places.
     *  `title[0]`: the parts' names. 0: a part is no MOD, or the base is an assembled archive. */
    public static native long addModels(long base, String baseName, long[] handles, String[] names, String[] title);
    public static native void close(long handle);
    public static native String buildIdentity();
    /** The start screen's Info, written by the core (version passed in). */
    public static native String welcomeText(String appVersion);
    /** How openResource opened a file (spider OpenedAs). */
    public static final int OPENED_AS_REJECTED = 0;
    public static final int OPENED_AS_PLAIN = 1;
    public static final int OPENED_AS_ASSEMBLED_PAC = 2;
    public static final int OPENED_AS_STAGE = 3;
    /**
     * {Long handle, Integer OPENED_AS_*, String title, Boolean roomEffects}; null when unreadable.
     * describeOnly: the file as its description, nothing parsed or drawn (the reader closed on it last time).
     */
    public static native Object[] openResource(int fd, String filename, boolean describeOnly);
    /** A fatal native signal leaves a note in this file (crash_recorder.h). */
    public static native void installCrashRecorder(String path);
    /** What the shell is doing now, for that note. */
    public static native void setCrashContext(String text);
    /** Stops the process as a native fault would; the emulator check of the crash notes only. */
    public static native void testCrash();
    /** The animation strip: the library's MOT cards (withLibrary) and then the staged ones. */
    public static native MotionCard[] motionStrip(long handle, boolean withLibrary, String[] staged);
    /** The Settings window's rows, written by the core; describeDevice adds the GPU's limits to the hints. */
    public static native SettingRow[] settingsSchema(boolean describeDevice);
    /** The choice each stored value selects, one per key. */
    public static native int[] settingsSelection(String[] keys, float[] values);
    /**
     * Sets the core's GPU state from the stored values; returns {render flags, max side,
     * frame ms, speed in thousandths, shadows, fast preview, mesh line, collision line}.
     */
    public static native int[] applySettings(String[] keys, float[] values);
    /** What a benchmark ran with. */
    public static native String benchmarkSettings(String[] keys, float[] values);
    /** Info for the open session; staged holds role, name pairs. */
    public static native String sessionInfoText(long handle, String title, int navigationDepth,
            String backTitle, String[] staged);
    public static native String diagnostics(long handle);

    // Spider Black Widow is the single Android application/UI-state contract.
    // Java must not reconstruct policy from raw capabilities or diagnostics.
    public static native long blackWidowState(long handle);

    public static native int compositePartCount(long handle);
    public static native String compositePartName(long handle, int index);

    // Native-authoritative read-only projection for Android presentation.
    // Java displays this state but does not reconstruct placement/binding semantics.
    public static native String compositePartState(long handle, int index);

    public static native int compositePartNodeCount(long handle, int partIndex);
    public static native String compositePartNodeName(long handle, int partIndex, int nodeIndex);
    public static native int compositePartDefaultAttachmentSelector(long handle, int partIndex);
    public static native String attachModPartToHostJoint(
            long handle, int hostPartIndex, int childPartIndex, int hostJointIndex);
    public static native String resetModPartPlacement(long handle, int childPartIndex);

    public static native int imagePreviewWidth(long handle);
    public static native int imagePreviewHeight(long handle);
    public static native boolean imagePreview(long handle, Bitmap target);

    // Optional dual preview used by FXBANK and any future resource that has a
    // visual/playback representation plus a separate evidence/info rendering.
    public static native boolean hasDualPreview(long handle);
    public static native boolean infoPreviewActive(long handle);
    public static native boolean setInfoPreviewActive(long handle, boolean active);
    public static final int INSPECT_UV = 1;
    public static final int INSPECT_MESHES = 2;
    public static final int INSPECT_HIERARCHY = 3;
    public static native String inspectionTopic(long handle, int topic);

    // Companion-resource orchestration. Java only supplies a file descriptor;
    // native Spider/framing/DDS modules validate PTX and bind decoded texture
    // slots. Composite scenes may consume one shared PTX bank transactionally;
    // explicit per-part attachment remains the deterministic fallback.
    // Texture format change: native Spider texture re-encode action. The
    // result opens as a new session (0 on failure, reason in
    // reencodeTexturesDetail()); a PAC child rebuilds its PAC natively.
    public static native String[] textureFormatNames();
    public static native String[] textureFormatLabels();
    public static native long reencodeTextures(long handle, String format, boolean forceDx10);
    public static native String reencodeTexturesDetail();
    public static native String sourceFileName(long handle);
    public static native boolean writeSource(long handle, int fd);
    public static native boolean attachPtx(long handle, int fd, String filename);
    public static native boolean attachPtxToPart(long handle, int partIndex,
                                                  int fd, String filename);
    public static native String textureAttachmentInfo(long handle);
    // Newline-separated reasons the current view is shown but not read
    // canonically (orange warning). Empty when everything is canonical.

    // Generic nested-resource browser contract. Parent modules publish typed
    // children; Android does not know whether the parent is PTX/PAC/PNST/etc.
    public static native int childResourceCount(long handle);
    public static native String childResourceTitle(long handle, int index);
    public static native int childResourcePreviewWidth(long handle, int index);
    public static native int childResourcePreviewHeight(long handle, int index);
    public static native boolean childResourcePreview(long handle, int index, Bitmap target);
    public static native long openUvGallery(long handle);
    public static native long openChild(long handle, int index);

    // Android allocates/reuses the destination Bitmap. JNI writes native RGBA
    // pixels directly into it, avoiding an intermediate Java int[] frame.

    // Read-only PAC assembly: MODs in model space, slot-adjacent PTX, MOT library.
    /** A stage archive (st*.pac) as its assembled scene; 0 when it is not a stage. */
    // Spider stage / sound / export actions: the core decides and writes
    // every line; the shell carries out the named platform step.
    /** slot: 0 the base room's set, 1 the opened stage's (stage_slot.h). */
    public static native ActionOutcome loadStageConfig(int fd, String filename, int slot);
    public static native void clearStageConfig(int slot);
    /** File health of the session's file: "<level>\n<report>", level 0 fine, 1 notice, 2 problem. */
    public static native String fileHealth(long handle, String filename);
    /** The archives that come with the stage of a file name: {effect bank, configuration}, or empty. */
    public static native String[] stageArchives(String filename);
    /** The stage a base room preset holds ("st001"; "" none). */
    public static native String presetLabel(String room);
    /** The spawn points (POS) of the base room's configuration, by title. */
    public static native String[] baseSpawnPoints();
    /** Puts the model on the base room's spawn point `index`; -1 back on the room's own spot. */
    public static native boolean placeAtSpawn(int index);
    /** 1 when the session is a stage scene with its own companions, 0 when it uses the base room's. */
    public static native int stageSlot(long handle);
    /** "st001" for a stage scene, "" otherwise. */
    public static native String stageStem(long handle);
    /** The base room's four archives (Settings): a CompanionMenu with only its stage ops. */
    public static native CompanionMenu baseRoomMenu(boolean roomLoaded);
    /** The view held at a point (render pixels): marker card, joint, or scrub. */
    public static native ActionOutcome holdView(long handle, int width, int height,
                                                float yaw, float pitch, float zoom, int renderFlags,
                                                float panX, float panY, float roomYaw, boolean follow,
                                                float dolly, float x, float y,
                                                boolean joints, boolean scrub);
    public static native MarkerCard markerCard(int marker);
    /** id 0: the card went away. */
    public static native ActionOutcome runMarkerCardAction(int marker, int id);
    public static native NativeMenu soundMenu(long handle);
    /** Every effect of the loaded banks to play on the view (ids: rows; -1 stops). */
    public static native NativeMenu effectMenu(long handle);
    /** Every action of the archive's scripts: number, length, motion, the effects it starts. */
    public static native NativeMenu actionMenu(long handle);
    /** Loads action row {@code id} of {@link #actionMenu}; the core's report. */
    public static native String loadAction(long handle, int id);
    /** Plays effect row {@code id} of {@link #effectMenu} at the model's feet, looping; -1 stops. */
    public static native ActionOutcome playEffect(long handle, int id);
    public static native SoundPcm soundPcm(long handle, int index);
    /** The ⋮ menu for this session, from the facts only the shell holds. */
    public static native CompanionMenu companionMenu(long handle, boolean rootScene, boolean assembledPacSource,
                                                     boolean stageSource, boolean roomLoaded, boolean roomShown,
                                                     boolean recording);
    /** Runs a ⋮ item the core carries out (stage config); others answer STEP_NONE. */
    public static native ActionOutcome runCompanionAction(long handle, int id);
    /** The picked .ogg of a cutscene (a descriptor); the core's outcome. */
    public static native ActionOutcome loadCutsceneSound(long handle, int fd, String filename);
    /** The cutscene sound mix: {rate, channels}, or null without sound. */
    public static native int[] demoAudioFormat(long handle);
    /** The mix's sample frame at a timeline frame. */
    public static native long demoAudioPosition(long handle, float frame);
    /** `frames` sample frames of the mix from `position` (interleaved), null at its end. */
    public static native short[] demoAudioRead(long handle, long position, int frames);
    /** A gesture takes a cutscene's camera: {yaw, pitch, zoom} of its shot, or null. */
    public static native float[] demoTakeCamera(long handle);
    /** A cutscene's pad vibration at a timeline frame, 0..255 (0 none), chosen by the core. */
    public static native int demoVibration(long handle, float frame);
    /** A cutscene's subtitle at its current frame (lines joined by newlines), or null. */
    public static native String demoSubtitle(long handle);
    /** How to draw it: {centre x, top, size} as fractions of the picture, alpha, front rgb, back rgb; or null. */
    public static native float[] demoSubtitleStyle(long handle);
    /** A stage's start view, chosen by the core (its spawn point's game camera or floor): {yaw, pitch, zoom}, or null. */
    public static native float[] stageStartView(long handle);
    /** The exported picture's {width, height}, chosen by the core. */
    public static native int[] exportImageSize(long handle);
    public static native boolean renderExportImage(long handle, Bitmap target);
    /** HITS sources of a stage scene session. */
    // handles[0] = character PAC, the rest are added (plwp_*.pac weapons hang
    // from the body joint the game records for them).
    public static native long assemblePacs(long[] handles, String[] names, int variant);
    // Selectable positions of an archive (em000.pac classes and weapons,
    // em028.pac dress states); empty when there is only one look.
    public static native String[] archiveVariantNames(String archiveName);
    // Physical top-level PAC slot containing the nested MOT pack; -1 when the
    // motion did not come from a nested pack. Used only for UI grouping.

    // MotionScript playback is separate from raw MOT playback. A PAC may own
    // several independent controllers; every script gets its own Play button
    // beside each MOT it can actually address.
    public static native int motionScriptSlot(long handle, int scriptIndex);
    public static native boolean motionScriptCanPlayMotion(
            long handle, int scriptIndex, int motionIndex);
    public static native String loadLibraryMotionScript(
            long handle, int scriptIndex, int motionIndex);

    // MOT playback. Frames are MOT timeline units (60 per second in DMC3).
    // load* return a human-readable report; hasMotion tells whether it bound.
    public static native String loadLibraryMotion(long handle, int index);
    public static native String loadMotion(long handle, int fd, String filename);
    public static native boolean hasMotion(long handle);
    // Fingers on the view (spider/touch.h): the core knows the gestures, moves
    // `view` {yaw, pitch, zoom, panX, panY, roomYaw, dolly, follow} and says what is left to
    // do: {act, x, y, x2, y2, value, value2} per event, null for none.
    public static final int TOUCH_DOWN = 0, TOUCH_MOVE = 1, TOUCH_UP = 2, TOUCH_CANCEL = 3, TOUCH_EVENT = 7;
    public static final int ACT_MOVED = 1, ACT_TAP = 2, ACT_DOUBLE_TAP = 3, ACT_HOLD = 4, ACT_SCRUB = 5, ACT_SCRUB_END = 6,
            ACT_STEP_MOTION = 7, ACT_STEP_VARIANT = 8, ACT_TOGGLE_BARS = 9, ACT_TAKE_PICTURE = 10, ACT_STEP_EXPOSURE = 11,
            ACT_LEVEL = 12, ACT_SAY = 13, ACT_CAMERA_TAKEN = 14, ACT_SHOW_ZOOM = 15, ACT_SHOW_DOLLY = 16, ACT_SHOW_TURN = 17,
            ACT_FADE_READOUT = 18, ACT_DROP_READOUT = 19, ACT_FOLLOW = 20;
    public static native long touchNew();
    /** `fingers`: {id, x, y} of every finger; `changed`: the id of the one that came down or goes up. */
    public static native float[] touchSend(long touch, long handle, int phase, int changed, float[] fingers, double seconds,
            int width, int height, float density, float perMillimetre, int allowed, boolean room, boolean flat, float[] view);
    /** Time passing, while touchBusy: a long press, a lone tap, the turn after a flick. */
    public static native float[] touchTick(long touch, double seconds, boolean flat, float[] view);
    /** The line of the last events' number `index`. */
    public static native String touchLine(long touch, int index);
    public static native boolean touchBusy(long touch);
    public static native boolean touchMoving(long touch);
    public static native void touchScrub(long touch);
    public static native void touchClear(long touch);

    /** What the opened file is, in one plain line (spider/about.h). */
    public static native String aboutLine(long handle, String name);

    /** The gestures the user may switch off: ids are bits of the mask, the message says what is always on. */
    public static native NativeMenu gestureMenu();

    /** A phone as the camera (phone_camera.h): 0 off, 1 waiting, 2 asking, 3 connected, 4 silent, 5 ended. */
    public static native int phoneState();
    /** What to say now, and the buttons to send back. */
    public static native NativeMenu phoneMenu();

    // This phone in a headset (spider/headset.h): the choices before it goes in, one text to store,
    // the sensors from any thread, and frames that go straight to the window.
    public static native NativeMenu headsetChoices();
    public static native void headsetPress(int id);
    public static native String headsetText();
    public static native void headsetRestore(String text);
    public static native boolean headsetEnter(long handle, int width, int height, float yaw, float zoom, int renderFlags,
            float panX, float panY, float roomYaw, boolean follow, float dolly);
    public static native void headsetLeave();
    public static native void headsetTurn(float heading, float elevation, float roll);
    public static native void headsetWalk(float forward, float right, float up);
    /** kind: HEADSET_TAP_*; what to do: 0 nothing, HEADSET_PLAY, HEADSET_NEXT_MOTION. */
    public static native int headsetTap(int kind);
    public static final int HEADSET_TAP_ONCE = 0, HEADSET_TAP_TWICE = 1, HEADSET_TAP_HELD = 2;
    public static final int HEADSET_PLAY = 1, HEADSET_NEXT_MOTION = 2;
    public static native boolean headsetFrame(long handle, int width, int height, float perMmX, float perMmY, int renderFlags, float motionFrame);

    public static native void phonePress(int id);
    /** The code to scan, a square of ARGB pixels; null when there is none to show. */
    public static native int[] phoneCode(int pixelsPerModule);
    /** This phone's Reader joins another device's scene by the link of its page; `hand`: it can walk and turn. */
    public static native boolean phoneJoin(String link, boolean hand);
    /** phonePress ids the shell answers itself, too: the sensors on, the fingers. */
    public static final int PHONE_HAND = 6, PHONE_FINGERS = 7;
    /**
     * With every frame of a session: the other device's fingers or hand onto the view (as touchSend's), what
     * plays onto the clock. said: {a file to find and open, a line}. PHONE_* bits, and (bits >> 8) - 1 the look to show.
     */
    public static native int phoneSync(long handle, double seconds, String file, int look, int width, int height,
                                       int renderFlags, boolean roomShown, boolean recording, float[] clock, float[] view, String[] said);
    public static final int PHONE_VIEW = 1, PHONE_FLYING = 2, PHONE_MOTION = 4, PHONE_CLOCK = 8, PHONE_RECORD = 16;

    /** This phone in the hand shows the picture the other device draws and moves its camera; no file is needed here. */
    public static native boolean phoneLooksThrough();
    /** The newest picture (JPEG) when newer than number[0], which becomes its number; else null. */
    public static native byte[] phonePicture(long[] number);
    /** A photo the button asked for, once, to be saved here (JPEG). */
    public static native byte[] phonePhoto();
    /** A sensor's reading: heading to the right, elevation, roll clockwise; radians. */
    public static native void phoneTurn(float heading, float elevation, float roll);
    /** The sensors stopped: the next reading is a first one. */
    public static native void phoneRest();
    /** Metres walked, as the phone faces. */
    public static native void phoneStep(float forward, float right, float up);
    /** Every finger on the glass now, {id, x, y} each; empty: all lifted. */
    public static native void phoneTouch(float[] fingers, float width, float height);
    /** The buttons over the picture, and one pressed. */
    public static native NativeMenu phoneTools();
    public static native void phoneTool(int id);

    /** The model as .glb for Blender (blender.h), or null; said: {its file name, the message}. */
    public static native byte[] blenderModel(long handle, String name, float motionFrame, String[] said);

    /** The file check (preflight.h): SHA-256 of the files, every slot's reader, what is open. */
    public static native String preflight(long handle);
    /** The open file against another one, in words: which files inside differ and in what. */
    public static native String compareWith(long handle, int fd, String filename);
    /** The open file's bytes: title, about, bytes, size, at, back, next, part, up; then title, detail, at, part a line. */
    public static native String[] bytesPage(long handle, long at, int part, int rows, int perRow);
    /** What was found in words, and its place ("": nowhere). */
    public static native String[] bytesFind(long handle, String wanted, long from);
    /** The whole map of the file as text. */
    public static native String fileMap(long handle);

    // The clock of the playing motion, kept here, moved by the core
    // (spider/playback.h): {end, loop start, frame (NaN: no motion), playing, sound}.
    public static final int CLOCK_FRAME = 2, CLOCK_PLAYING = 3;
    public static final int CLOCK_SOUND_AGAIN = 1, CLOCK_ENDED = 2;
    public static native void playbackBind(long handle, float[] clock);
    public static native boolean playbackStart(float[] clock);
    public static native void playbackSeek(float[] clock, float frame);
    /** Moves the clock on; CLOCK_SOUND_AGAIN and CLOCK_ENDED bits. */
    public static native int playbackAdvance(float[] clock, float seconds, float speed);

    // A button that switches part of the view (a tool's id of the bar):
    // renderFlags[0] changes; the line to show, "" when this file has no such button.
    public static final int TOOL_WIREFRAME = 4, TOOL_BONES = 5, TOOL_SHADOWS = 6, TOOL_STAGE_COLLISION = 9,
            TOOL_BOUNDS = 25, TOOL_NORMALS = 26;
    public static native String pressSwitch(long handle, int tool, int[] renderFlags);

    // Self-timer and burst (spider/picture_run.h): {format, quality, shots, taken, wait}.
    public static final int RUN_SHOTS = 2, RUN_TAKEN = 3;
    public static native float[] pictureBegin(int viewWidth, int viewHeight);
    /** Null: nothing yet; "": take a picture now; else the timer's line. */
    public static native String pictureAdvance(float[] run, float seconds);
    public static native String pictureLine(int taken, int shots, String saved);

    // SHW shadow hulls bound to the assembled models (drawn with RENDER_SHADOWS).

    // Attack collision shapes on the body bones (drawn with RENDER_COLLISION):
    // used attack ids, and the selection (-1 = every attack) with its label.
    /** Render with gesture controls: pan (framing radii), room twist, follow. */
    /**
     * Worker-thread frame: pose the MOT at motionFrame (NaN: keep the pose),
     * render and write RGBA8 into a direct buffer; 0 failed, 1 ok, 2 pose failed.
     */
    public static native int renderToBuffer(long handle, int width, int height, float yaw,
            float pitch, float zoom, int flags, float panX, float panY, float roomYaw,
            boolean follow, float dolly, float motionFrame, java.nio.ByteBuffer out);
    /** "model|joint", "room|joint", "placed|joint" or "none|joint" under (x, y). */
    public static native String pickView(long handle, int width, int height, float yaw,
            float pitch, float zoom, int flags, float panX, float panY, float roomYaw,
            boolean follow, float dolly, float x, float y, boolean place);
    /** Loads the stage's effect bank (st*_effect.pac); its summary, or null. */
    public static native String loadRoomEffects(int fd, String filename, int slot);
    public static native void clearRoomEffects(int slot);
    /** The stage's sound bank (snd_rNNN.pac) of a slot: its summary, or null when it is not one. */
    public static native String loadRoomSounds(int fd, String filename, int slot);
    public static native void clearRoomSounds(int slot);
    public static native NativeMenu roomSoundMenu(int slot);
    public static native SoundPcm roomSoundPcm(int slot, int index);
    /** The game's common effect bank (static_effect.pac), for every view. */
    public static native String loadCommonEffects(int fd, String filename);
    public static native void clearCommonEffects();
    /** Another enemy's archive whose effects the opened one starts too. */
    public static native String loadLenderEffects(int fd, String filename);
    /**
     * The bar of view tools (spider/tool_bar.h), the same on every platform: the buttons this file has,
     * in order, six strings each: id, glyph, name, what it does, what a long press opens or "", "1" = lit.
     */
    public static native String[] toolBar(long handle, boolean uvView, boolean wireframe, boolean bones, boolean shadows, boolean bounds, boolean normals,
                                          boolean stageCollision, boolean soundPlaying, boolean flying, int hitboxes);
    /** The sound of a recorded film: 48 kHz, stereo, 16 bits. */
    public static native long filmSoundNew();
    public static native void filmSoundFree(long sound);
    /** A sound (mono) begins now in the film. */
    public static native void filmSoundPlay(long sound, short[] samples, int rate);
    public static native void filmSoundStop(long sound);
    /** The film's next `frames` sample frames, the cutscene in step with motion frame `frame`. */
    public static native short[] filmSoundRead(long sound, long session, float frame, boolean playing, int frames);
    /** A degree of roll (way -1 or 1); the line to show. */
    public static native String tiltCamera(int way);
    /** An eighth of a turn of the polarizer's ring; the line to show. */
    public static native String turnFilter();
    /** Where a flat picture is drawn (picture_view.h): {x, y, width, height}. `state`: 12 numbers, all zero shows it whole. */
    public static native float[] picturePlace(double[] state, float width, float height, float pictureWidth, float pictureHeight);
    /** Fingers on a flat picture: one moves it, two enlarge it, a double tap fills the view or shows it whole. True: draw it. */
    public static native boolean pictureTouch(double[] state, int phase, int changed, float[] fingers, double seconds, float density,
                                              float width, float height, float pictureWidth, float pictureHeight);
    /** The light button's step (light_scene.h): with how far each shines, the lamps alone, hidden; the line to show. */
    public static native String lightsView(long handle);
    /** The next light (way 1) or the one before (-1), which the view turns about; the line to show. */
    public static native String lightsStep(long handle, int way);
    /** The 2D / 3D button (flat_view.h): the plan from above or the scene; show the session anew after it. */
    public static native String flatView(long handle);
    /** The Places button of a stage configuration (place_scene.h): all, each kind in turn, hidden; the line to show. */
    public static native String placesView(long handle);
    public static final int HITBOXES_HIDDEN = -2;
    /** The next step of the hitbox button (or the body one) from `view`: {the view after it, the message}. */
    public static native String[] nextHitboxes(long handle, int view, boolean body);
    /**
     * The game folder (spider/game_library.h): the shell gives each file's name, its folder and a
     * handle of its own; the core says what they are and which belong together.
     */
    public static native long libraryNew();
    public static native void libraryFree(long library);
    /** False when the library is full: the walk can stop. */
    public static native boolean libraryAdd(long library, String[] names, String[] folders, String[] handles);
    /**
     * NBZ volumes, read in place (spider/game_volume.h). A file inside one has a file:// handle under
     * the cache folder and is there after volumeFetch(path): null when it can be read now, else why not.
     */
    public static native void volumeCache(String folder);
    public static native boolean volumeIs(String fileName);
    public static native String volumeFetch(String path);
    /** The folder, as the library names it, of the volume a path is inside of; "" when of none. */
    public static native String volumeHome(String path);
    /** A volume of the walk, by an open descriptor (duplicated); false when the library is full. */
    public static native boolean libraryAddVolume(long library, String name, String folder, int descriptor);
    /** The library's volumes, two strings each: name, what is in it or why it is left out. */
    public static native String[] libraryVolumes(long library);
    /** Files by the words of their name or path: how many there are, then title, detail, handle of each. */
    public static native String[] librarySearch(long library, String words, int limit);
    /** The handle of a file by name (any case), one in `near` first; null when there is none. */
    public static native String libraryFind(long library, String name, String near);
    public static native String libraryGroupTitle(int group);
    /** The archives of a group, three strings each: file, label, handle. */
    public static native String[] libraryGroup(long library, int group);
    /** What comes with `opened`, five strings each: role, file, label, "1" = with the file, handle or "". */
    public static native String[] libraryCompanions(long library, String opened, String near);
    // What is put on around the opened character (spider/orb_weaver.h). weaveStart .. weaveStep propose a set;
    // true: open the files of weaveState, assemble them with weaveLookNow, then weaveSettle or weaveRefuse.
    public static native long weaveNew();
    public static native void weaveFree(long web);
    /** Another character is open ("": none); nothing is put on. */
    public static native void weaveOpen(long web, String name, String handle);
    /** The kit, seven strings each: title, label, file, "1" = starts with it, "1" = devil trigger, "1" = on,
     *  handle or "". Walks the library: off the UI thread. */
    public static native String[] weaveOffer(long web, long library, String near);
    public static native boolean weaveStart(long web);
    public static native boolean weaveWhole(long web);
    public static native boolean weaveToggle(long web, String file);
    public static native boolean weaveAdd(long web, String name, String handle);
    public static native boolean weaveLook(long web, int look);
    public static native boolean weaveStep(long web, int by);
    public static native void weaveSettle(long web);
    /** The set could not be assembled; `unreadable`: the file that could not be read, or "". */
    public static native void weaveRefuse(long web, String unreadable);
    /** {title, a line for the user or "", then name and handle of every PAC, the body first}. */
    public static native String[] weaveState(long web);
    public static native int weaveLookNow(long web);
    /** A character's PACs, four strings each: kind (weapon, motions, dt), file, label, "1" = starts with it. */
    public static native String[] characterKit(String archive);
    /** The model's textures, two strings each: size, and the picture shown over it ("" = none). */
    public static native String[] textureSlots(long handle);
    /** {width, height, ARGB pixels...}; maxSide 0 = as it is; original = the file's own. */
    public static native int[] texturePixels(long handle, int slot, int maxSide, boolean original);
    /** A PNG or DDS over a texture, nothing written; the line to show. */
    public static native String overrideTexture(long handle, int slot, int fd, String filename);
    public static native boolean restoreTexture(long handle, int slot);
    /** Bodies drawn of a character collision: 1 hit, 2 hurt, 4 push. */
    public static native String selectCollisionRoles(long handle, int roles);
    /** The room drawn with the session has scrolling textures (clouds) or effects. */
    public static native boolean roomAnimated(long handle);
    /**
     * Kinds (distinct record flags) of the HITS shown with the session, one
     * string each: "flags|records|floors|walls|ceilings|rgb".
     */
    public static native String[] collisionKinds(long handle);
    /** The core's account of the collision: {title, summary, "rgb|heading|lines"...}; attack: hitboxes, else HITS. */
    public static native String[] collisionReport(long handle, boolean attack);
    /** The five base rooms and what each keeps, from the text stored before. One worker calls these. */
    public static native long baseRoomsNew(String text);
    public static native void baseRoomsFree(long rooms);
    /** {text to store, chosen number, its spawn point, the rooms' handles 1..5, the four archives loaded now}. */
    public static native String[] baseRoomsState(long rooms);
    public static native void baseRoomsChoose(long rooms, int number);
    /** Clears what is drawn; part, "", handle of each archive the chosen number keeps. */
    public static native String[] baseRoomsStart(long rooms);
    /** {"1" = loaded, message, then part, file, handle of each archive that comes with it}. */
    public static native String[] baseRoomsLoad(long rooms, long library, int part, String name, String handle, String folder,
                                                int fd, boolean keep);
    public static native void baseRoomsRemove(long rooms, int part);
    public static native void baseRoomsSetSpawn(long rooms, int index);
    /** The model onto the kept spawn point. */
    public static native void baseRoomsStand(long rooms);
    public static native int roomSpotCount();
    /** The base room's next place: "<spawn|floor>\t<index>\t<count>\t<title>", empty when none. */
    public static native String nextBaseSpot();
    /** Number of independently retained HITS environment-collision sources. */
    public static native int roomCollisionSourceCount();
    public static native int[] collisionAttackIds(long handle);
    public static native String selectCollisionAttack(long handle, int attack);
    /** Class events the playing enemy accepts (em000 family: "Death"). */
    public static native String[] classEventNames(long handle);
    /** Sends class event {@code index}; false unless a Script Play action runs. */
    public static native boolean triggerClassEvent(long handle, int index);
    /** Draws breakable stage objects broken (bmodel + one-shot beff) or intact. */
    public static native void setRoomBroken(boolean broken);

    /** Draws the view on the graphics chip (OpenGL ES 3) when true, else on the CPU. */

    /** The view's window surface the GPU shows frames on (null: none); returns once the old one is let go. */
    public static native void setPresentSurface(android.view.Surface surface);

    /** Frames of the view straight onto its window (true) or read back into a picture. */

    /** Draw with the DMC3 (game) shaders where the game has one; the core picks them. */
    /** Light the NR shaders' stage and models with the stage configuration's LIG2 table (experimental). */
    /** GPU picture quality: MSAA samples (0 = off), mipmaps, anisotropic filtering (1 = off). */
    /** The graphics chip's limits: {max MSAA samples, max anisotropy}; zeros without a GPU. */
    /** A frame buffer in native memory (not the Java heap); free it once with freeFrameBuffer. */
    public static native java.nio.ByteBuffer allocateFrameBuffer(long bytes);
    public static native void freeFrameBuffer(java.nio.ByteBuffer buffer);
    /**
     * Draws frames back to back for `seconds` with these view settings (camera turning, motion
     * advancing from motionStart unless NaN) and returns the report: renderer, size, fps.
     */
    public static native String benchmarkView(long handle, int width, int height, float yaw, float pitch,
            float zoom, int flags, float panX, float panY, float roomYaw, boolean follow, float dolly,
            float motionStart, float seconds, String settings);
    /** What draws the frames ("GPU: OpenGL ES 3.2 / Adreno ...") and the frame counts. */
    // Camera (core camera_control): fly eye, orbit pivot, joystick response.
    /** The fly camera on, where the orbit camera of that view stands. */
    public static native boolean enterFly(long handle, int width, int height, float yaw, float pitch,
            float zoom, int flags, float panX, float panY, float roomYaw, boolean follow, float dolly);
    /** Back to orbit round where the flight looked: {yaw, pitch, panX, panY, dolly}. */
    public static native float[] leaveFly(long handle, float yaw, float pitch);
    /** Orbit the framed model again (Reset view, another file). */
    public static native void resetCamera();
    /** One frame of flying from the sticks' finger offsets (px): {yaw, pitch, moveBoost, moveZone}. */
    public static native float[] flyTick(long handle, float yaw, float pitch,
            boolean moveHeld, float moveDx, float moveDy, boolean lookHeld, float lookDx, float lookDy,
            float density, float dtSeconds);
    /** Where the HUD draws a stick's knob for a finger offset (px): {dx, dy}. */
    public static native float[] stickKnob(float dx, float dy, float density);

    // Photo and video camera (core spider/camera.h).
    /** One row per setting: "id\tsection\tlabel\tstart\toption\toption...". */
    public static native String[] cameraSettings();
    /** The chosen option of every setting, in cameraSettings() order. */
    public static native void setCameraChoices(int[] choices);
    /**
     * Kind 0 a picture, 1 a video, of a view rendered at that size: {width, height, format,
     * quality or bits per second, fps, key frame ms, limit s, timer s, burst, subtitles}.
     */
    public static native int[] cameraPlan(int kind, int viewWidth, int viewHeight);
    public static native boolean renderCapture(long handle, int kind, int viewWidth, int viewHeight, float yaw,
                                               float pitch, float zoom, int renderFlags, float panX, float panY,
                                               float roomYaw, boolean follow, float dolly, float motionFrame,
                                               float motionFps, Bitmap target);
    public static native int renderVideoFrame(long handle, int viewWidth, int viewHeight, float yaw, float pitch,
                                              float zoom, int renderFlags, float panX, float panY, float roomYaw,
                                              boolean follow, float dolly, float motionFrame,
                                              java.nio.ByteBuffer buffer);
    public static native void beginVideo();
    /** Camera mode is on: the bottom bars are the camera's. */
    public static native boolean cameraMode();

    /** The screen keeps its orientation: the gyroscope or walking aims the camera. */
    public static native boolean cameraHoldsOrientation();

    /** What else turning setting `index` to `option` changes: {message, "index\toption", ...}, or null. */
    public static native String[] cameraFollowUps(int index, int option);

    /** A cutscene's camera drives the view: camera mode films through it until a finger takes it. */
    public static native boolean cameraFollowsCuts(long handle);
    /** The camera bar's dials: "setting index[,index ...]\ttitle\tvalue". */
    public static native String[] cameraDials();
    /** Walking (ARCore) on in camera mode. */
    public static native boolean walkActive();
    /** The phone moved (metres: forward, right along the ground as it faces, up): the drone walks. */
    public static native boolean walk(float yaw, float forward, float right, float up);
    /** Gyroscope on in camera mode. */
    public static native boolean gyroActive();
    /** A phone reading (heading, elevation, roll; radians) gives the camera's turn {yaw, pitch}. */
    public static native float[] gyroTurn(float heading, float elevation, float roll);
    public static native void gyroReset();
    public static native void cameraLevel();
    /** Focus where a finger tapped (view render pixels); the line to show. */
    public static native String cameraFocusAt(long handle, int width, int height, float yaw, float pitch, float zoom,
                                              int renderFlags, float panX, float panY, float roomYaw, boolean follow,
                                              float dolly, float x, float y);
    public static native String cameraFocusLock();
    /** Turns the polarizer by radians (0 reads it); its angle, 0 .. pi. */
    public static native float cameraPolarizer(float turn);
    /** True in camera mode with the polarizer on: two fingers turn it. */
    public static native boolean cameraPolarizerTurnable();
    public static native void setCameraPolarizer(float radians);
    /** A RAW picture (DNG) into the open file fd; developed (or null) gets the developed picture. */
    public static native boolean writeCaptureDng(long handle, int viewWidth, int viewHeight, float yaw, float pitch,
                                                 float zoom, int renderFlags, float panX, float panY, float roomYaw,
                                                 boolean follow, float dolly, float motionFrame, float motionFps,
                                                 int fd, Bitmap developed);
    /** {float[] {shown, x, y, w, h, grid lines x0, y0, x1, y1 ...}, the settings line}. */
    public static native Object[] viewfinder(long handle, int width, int height, float zoom, boolean recording,
                                             int seconds);
}
