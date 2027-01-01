package com.dmcrengine.nativeviewer;

/**
 * Passive ⋮ menu decided by the core (spider/companion_menu.h): shortcuts and
 * rows with their labels and glyphs, and the ids the shell sends back. The
 * ids mirror the core's Companion enum, as BlackWidowState mirrors its bits.
 */
public final class CompanionMenu {
    public static final int SETTINGS = 100;
    public static final int GESTURES = 101;
    public static final int ROOM_TOGGLE = 102;
    public static final int NEXT_ROOM_SPOT = 103;
    public static final int OPEN_FILE = 1;
    public static final int TEXTURE_FORMAT = 2;
    public static final int SAVE_FILE = 3;
    public static final int ADD_PAC = 4;
    public static final int BROWSE_ASSEMBLED_PAC = 5;
    public static final int BROWSE_STAGE_PAC = 6;
    public static final int STAGE_EFFECTS = 7;
    public static final int ADD_MOD_PARTS = 8;
    public static final int COMPOSITE_PARTS = 9;
    public static final int PLACE_MOD_PART = 10;
    public static final int RESET_MOD_PLACEMENT = 11;
    public static final int ATTACH_PTX = 12;
    public static final int STAGE_MOTION = 13;
    public static final int STAGE_TEXTURE = 14;
    public static final int STAGE_PHYSICS = 15;
    public static final int STAGE_CLOTH = 16;
    public static final int STAGE_OTHER = 17;
    public static final int STAGE_CONFIG_LOAD = 18;
    public static final int STAGE_CONFIG_TOGGLE = 19;
    public static final int STAGE_CONFIG_REMOVE = 20;
    public static final int DIAGNOSTICS = 21;
    public static final int PREFLIGHT = 34;
    /** The open file and another copy of it. */
    public static final int COMPARE = 40;
    public static final int BYTES = 41;
    public static final int PHONE_CAMERA = 36;
    public static final int BLENDER = 37;
    /** This phone in a headset with lenses. */
    public static final int HEADSET = 39;
    /** Every action of the archive's scripts. */
    public static final int ACTIONS = 38;
    public static final int CUTSCENE_CAMERA = 22;
    public static final int CUTSCENE_SOUND = 23;
    public static final int PHOTO = 26;
    public static final int VIDEO = 27;
    public static final int CAMERA_SETTINGS = 28;
    /** A cutscene's own files: the core opens them as a gallery (ActionOutcome STEP_OPEN_SESSION). */
    public static final int BROWSE_CUTSCENE_PAC = 29;
    public static final int EFFECTS = 30;
    /** Stage Ops: the room archive (stNNN.pac) and the stage's sounds. */
    public static final int STAGE_OPS_ROOM = 31;
    public static final int STAGE_OPS_SOUND = 32;
    /** An opened stage: the game's camera at its next spawn point (the tool bar's 🎥 square). */
    public static final int STAGE_GAME_CAMERA = 33;

    public final NativeMenu shortcuts;
    public final NativeMenu rows;
    /** What can be done but does not fit what is on the screen: under a folded row. */
    public final NativeMenu more;
    public final int[] dimmed;
    /** Stage Ops: the archives of a full stage, framed under the squares (icon = emoji). */
    public final NativeMenu stageOps;
    public final int[] stageOpsReady;
    /** Stage Ops rows holding an archive of another stage than the room (orange). */
    public final int[] stageOpsWarn;

    public CompanionMenu(NativeMenu shortcuts, NativeMenu rows, NativeMenu more, int[] dimmed,
                         NativeMenu stageOps, int[] stageOpsReady, int[] stageOpsWarn) {
        this.shortcuts = shortcuts;
        this.rows = rows;
        this.more = more;
        this.dimmed = dimmed == null ? new int[0] : dimmed;
        this.stageOps = stageOps;
        this.stageOpsReady = stageOpsReady == null ? new int[0] : stageOpsReady;
        this.stageOpsWarn = stageOpsWarn == null ? new int[0] : stageOpsWarn;
    }

    public boolean isWarn(int id) {
        for (int value : stageOpsWarn) if (value == id) return true;
        return false;
    }

    public boolean isReady(int id) {
        for (int value : stageOpsReady) if (value == id) return true;
        return false;
    }

    public boolean isDimmed(int id) {
        for (int value : dimmed) if (value == id) return true;
        return false;
    }
}
