package com.dmcrengine.nativeviewer;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.view.MotionEvent;
import android.view.View;

public final class DmcRenderView extends View {
    private static final int RENDER_WIREFRAME = 1 << 0;
    private static final int RENDER_HIERARCHY = 1 << 1;
    private static final int RENDER_BOUNDS = 1 << 2;
    private static final int RENDER_NORMALS = 1 << 4;
    private static final int RENDER_UV_LAYOUT = 1 << 5;
    private static final int RENDER_SHADOWS = 1 << 6;
    private static final int RENDER_COLLISION = 1 << 7;
    private static final int RENDER_ROOM = 1 << 8;
    private static final int RENDER_ROOM_COLLISION = 1 << 14;
    private static final int RENDER_PREVIEW = 1 << 13;
    // Fast preview: while a finger moves, the view spins or a motion plays,
    // frames render at half size with nearest texels; 150 ms after the last
    // touch a full-quality frame follows.
    private boolean fastPreview = true;
    private boolean touching;
    private Bitmap previewBitmap;
    private boolean showingPreview;
    private final Runnable fullFrame = () -> {
        if (!moving()) renderNow();
    };

    // Gestures (each can be switched off in the Gestures window).
    public static final int G_PAN = 1;            // two fingers drag: pan
    public static final int G_DOUBLE_TAP = 1 << 1; // reset view / place on room floor
    public static final int G_EDGE_MOTION = 1 << 2; // swipe from a side edge: prev / next MOT
    public static final int G_TAP_PAUSE = 1 << 3;  // tap the model: pause / resume
    public static final int G_FLING = 1 << 4;      // flick: inertia turn
    public static final int G_SCRUB = 1 << 5;      // long press + drag: scrub frames
    public static final int G_TWIST = 1 << 6;      // two-finger twist: turn the room / model
    public static final int G_THREE_SWIPE = 1 << 7; // three fingers sideways: prev / next position
    public static final int G_TOP_UI = 1 << 8;     // swipe down from the top edge: hide / show UI
    public static final int G_BONE = 1 << 9;       // long press: joint under the finger
    public static final int G_SCREENSHOT = 1 << 10; // three-finger tap: save a PNG
    public static final int G_FOLLOW = 1 << 11;    // four-finger tap: camera follows / stays
    public static final int G_DOLLY = 1 << 12;     // hold one finger, slide another up / down: move the camera
    public static final int G_CLOSE_PAN = 1 << 13; // two fingers held together, dragged: move the camera in space
    public static final int G_TURN = 1 << 14;      // hold one finger, twist two others: turn the camera round
    public static final int G_ALL = (1 << 15) - 1;

    /** What the gestures ask of the activity. */
    public interface GestureListener {
        void onStepMotion(int direction);
        void onStepVariant(int direction);
        void onToggleUi();
        /** The three-finger tap: a picture, as the camera settings say. */
        void onTakePicture();
        /** Camera mode: a camera setting one option up or down (three fingers up / down: the exposure). */
        void onCameraStep(String settingId, int step);
        /** Camera mode: the two-finger tap levels the camera. */
        void onCameraLevel();
        /** A gesture took a cutscene's camera (its cuts stopped driving the view). */
        void onCameraTaken();
        void onGestureNotice(String text);
        /** A native action answered a gesture (a held marker's card, ...). */
        void onActionOutcome(ActionOutcome outcome);
    }

    private GestureListener gestureListener;
    private int gestures = G_ALL;
    private float panX;
    private float panY;
    // Camera dolly, a fraction of the framing distance (native clamps it).
    private float dolly;
    private float roomYaw;
    private boolean follow;

    // The core's recogniser of the fingers (spider/touch.h): it moves the view and says the rest.
    private final long touch = NativeBridge.touchNew();
    private final float[] touchView = new float[8];
    private final Runnable touchTick = new Runnable() {
        @Override public void run() {
            if (!NativeBridge.touchBusy(touch)) return;
            fillTouchView();
            onTouchEvents(NativeBridge.touchTick(touch, SystemClock.uptimeMillis() / 1000.0, isUvLayoutVisible(), touchView), false);
            if (NativeBridge.touchBusy(touch)) postOnAnimation(this);
            else if (!NativeBridge.touchMoving(touch)) renderThrottled(true);
        }
    };

    /** What the shared scene needs of the activity: what is open here, and to open what the other side shows. */
    public interface SceneSharer {
        /** The opened archive's name; "" while something inside it, or nothing, is shown. */
        String sharedFile();
        int sharedLook();
        void openShared(String name);
        void showSharedLook(int look);
        /** The core loaded another motion. */
        void onSharedMotion();
        /** The phone's button: start the recording here, or end it. */
        void onRecordButton();
        /** The state changed (NativeBridge.phoneState). */
        void onPhoneState(int state);
    }

    private SceneSharer sharer;

    public void setSceneSharer(SceneSharer value) {
        sharer = value;
    }

    // Another device's fingers or hand move the view, or this phone is the camera
    // of another device's (spider/phone_camera.h), from the code to the end.
    private int phoneState;
    private boolean phoneFlying;
    private final Runnable phoneTick = new Runnable() {
        @Override public void run() {
            final int state = NativeBridge.phoneState();
            if (state != phoneState && sharer != null) sharer.onPhoneState(state);
            phoneState = state;
            final boolean over = state == 0 || state == 5;
            // Once more after the end: what the hand left behind is let go.
            syncPhone();
            if (over) {
                if (phoneFlying && flyMode && !sticks && !NativeBridge.cameraMode()) setFlyMode(false);
                phoneFlying = false;
                return;
            }
            postOnAnimation(this);
        }
    };

    private void syncPhone() {
        if (sharer == null) return;
        // On a flat picture there is no scene of this side's, but the other's may still open here.
        final boolean flat = session == 0 || staticImagePreview || isUvLayoutVisible();
        fillTouchView();
        final boolean was = isMotionPlaying();
        final String[] said = {null, null};
        final int changed = NativeBridge.phoneSync(flat ? 0 : session, SystemClock.uptimeMillis() / 1000.0, flat ? "" : sharer.sharedFile(), sharer.sharedLook(),
                renderWidth(), renderHeight(), renderFlags | settingsFlags, (renderFlags & RENDER_ROOM) != 0, videoWidth > 0, clock, touchView, said);
        if ((changed & NativeBridge.PHONE_FLYING) != 0) {
            // The camera stands at its own eye now, without the sticks.
            if (!flyMode) {
                NativeBridge.touchClear(touch);
                flyMode = true;
                sticks = false;
            }
            phoneFlying = true;
        }
        if ((changed & NativeBridge.PHONE_VIEW) != 0) onTouchEvents(null, false);
        if ((changed & NativeBridge.PHONE_MOTION) != 0) sharer.onSharedMotion();
        if ((changed & NativeBridge.PHONE_CLOCK) != 0) {
            final boolean plays = isMotionPlaying();
            clockMs = SystemClock.uptimeMillis();
            removeCallbacks(motionTick);
            if (plays) {
                if (!was) cutsceneAudio.play(session, motionFrame(), motionSpeed);
                postOnAnimation(motionTick);
            } else {
                cutsceneAudio.stop();
                requestFrame(motionFrame());
            }
        } else if ((changed & NativeBridge.PHONE_VIEW) != 0) {
            renderThrottled(false);
        }
        if (said[1] != null) notice(said[1]);
        if ((changed & NativeBridge.PHONE_RECORD) != 0) sharer.onRecordButton();
        // Both replace the session: last.
        final int look = (changed >> 8) - 1;
        if (look >= 0) sharer.showSharedLook(look);
        if (said[0] != null) sharer.openShared(said[0]);
    }

    public void followPhone() {
        removeCallbacks(phoneTick);
        postOnAnimation(phoneTick);
    }

    // Fly camera (stages, collision views): the camera stands at its own eye;
    // a joystick appears under each finger — left half: move (forward / back,
    // sideways), right half: look (turn, tilt). Flying forward follows the
    // view, so looking up and pushing forward climbs.
    private boolean flyMode;
    // Fly without the sticks is the free camera of camera mode: it stands
    // at its own eye and the usual gestures turn it where it stands (no
    // orbit point), pinch zooms, the gyroscope and walking move it.
    private boolean sticks = true;
    private final int[] stickId = {MotionEvent.INVALID_POINTER_ID, MotionEvent.INVALID_POINTER_ID};
    private final float[] stickBaseX = new float[2], stickBaseY = new float[2];
    private final float[] stickX = new float[2], stickY = new float[2];
    private long flyLastMs;
    private final Runnable flyTick = new Runnable() {
        @Override public void run() {
            if (!flyMode || (stickId[0] == MotionEvent.INVALID_POINTER_ID
                    && stickId[1] == MotionEvent.INVALID_POINTER_ID)) {
                return;
            }
            final long now = SystemClock.uptimeMillis();
            final float dt = Math.max(0.0f, (now - flyLastMs) / 1000.0f);
            flyLastMs = now;
            // The core turns the finger offsets into motion (dead zone,
            // response, boost zones past the ring) and moves its eye.
            final boolean moveHeld = stickId[0] != MotionEvent.INVALID_POINTER_ID;
            final boolean lookHeld = stickId[1] != MotionEvent.INVALID_POINTER_ID;
            final float[] step = NativeBridge.flyTick(session, yaw, pitch,
                    moveHeld, stickX[0] - stickBaseX[0], stickY[0] - stickBaseY[0],
                    lookHeld, stickX[1] - stickBaseX[1], stickY[1] - stickBaseY[1],
                    getResources().getDisplayMetrics().density, dt);
            if (step != null && step.length >= 4) {
                final boolean changed = step[0] != yaw || step[1] != pitch || moveHeld;
                yaw = step[0];
                pitch = step[1];
                if (changed) renderThrottled(false);
            }
            postOnAnimation(this);
        }
    };
    private final GestureHud hud;
    private boolean scrubWasPlaying;
    private float scrubFrame;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private Bitmap bitmap;
    // The last frame went straight to the window under this view (the GPU).
    private boolean directShown;
    private long session;
    // DMC3 models face +Z while the camera looks along +Z, so yaw 0 shows the
    // back. Start from a front three-quarter view.
    private static final float DEFAULT_YAW = (float) Math.PI - 0.65f;
    private float yaw = DEFAULT_YAW;
    private float pitch = -0.45f;
    private float zoom = 1.0f;
    private int renderFlags;
    // The chosen room (Settings): kept across sessions; native skips it for
    // stages (SCM / archives holding SCM) and in wireframe / UV views.
    private boolean roomVisible;
    private boolean roomCollisionVisible;
    private boolean hierarchyAvailable;
    private boolean staticImagePreview;
    private double[] pictureView = new double[12];  // how the flat picture is enlarged (the core's)
    private long lastRenderMs;

    // MOT playback: frames are MOT timeline units, 60 per second in DMC3.
    private static final float MOTION_FRAMES_PER_SECOND = 60.0f;
    // The core's clock of it (NativeBridge.playback*) and when it was last moved.
    private final float[] clock = {0.0f, 0.0f, Float.NaN, 0.0f, 0.0f};
    private long clockMs;
    // Viewer settings (SettingsDialog): render size, motion frame interval
    // and speed, quality flags (native RenderFlag bits 9-12), shadows at open.
    private int maxRenderSide = 720;
    // Line widths the user chose (Settings), in pixels of a 720-pixel frame;
    // the frame's real size scales them so they look the same at 8K.
    private int meshLineUnits = 1;
    private int collisionLineUnits = 1;
    private boolean softwareLayer;
    private static final int RENDER_ROOM_ANIMATE = 1 << 15;
    // Redraw about 15 times a second while a room with scrolling textures shows.
    private final Runnable roomTick = new Runnable() {
        @Override public void run() {
            if ((settingsFlags & RENDER_ROOM_ANIMATE) == 0 || session == 0 || staticImagePreview) return;
            if (!moving()
                    && (renderFlags & RENDER_UV_LAYOUT) == 0 && NativeBridge.roomAnimated(session)) {
                renderNow();
            }
            postDelayed(this, 66);
        }
    };
    private java.util.function.IntConsumer resolutionListener;
    static final int[] RESOLUTION_STEPS = {7680, 6144, 5120, 3840, 2048, 1024, 720, 540, 360};
    private long motionMinFrameMs = 33;
    private float motionSpeed = 1.0f;
    private int settingsFlags;
    private boolean shadowsAtOpen = true;
    private final Runnable motionTick = new Runnable() {
        @Override public void run() {
            if (!isMotionPlaying() || session == 0) return;
            advanceMotion();
            final long now = SystemClock.uptimeMillis();
            // One that played to its end stands there, and that frame is shown.
            if (!isMotionPlaying()) {
                requestFrame(motionFrame());
                return;
            }
            if (now - lastRequestMs >= (worn ? Math.min(11, motionMinFrameMs) : motionMinFrameMs)) {
                requestFrame(motionFrame());  // posed on the render thread
                vibrate(NativeBridge.demoVibration(session, motionFrame()), now);
            }
            postOnAnimation(this);
        }
    };
    private long lastVibrateMs;
    /** A short pulse at the core's strength (a cutscene's PadVibe), renewed while it lasts. */
    private void vibrate(int amplitude, long now) {
        if (amplitude <= 0 || now - lastVibrateMs < 60) return;
        final Vibrator vibrator = (Vibrator) getContext().getSystemService(Context.VIBRATOR_SERVICE);
        if (vibrator == null || !vibrator.hasVibrator()) return;
        lastVibrateMs = now;
        vibrator.vibrate(VibrationEffect.createOneShot(80, Math.max(1, Math.min(255, amplitude))));
    }
    /** A cutscene's sound, streamed while its timeline plays. */
    private final CutsceneAudio cutsceneAudio = new CutsceneAudio();

    public DmcRenderView(Context context) {
        super(context);
        setBackgroundColor(0xff121216);
        hud = new GestureHud(getResources().getDisplayMetrics().density,
                getResources().getDisplayMetrics().scaledDensity);
    }

    public void setGestureListener(GestureListener listener) {
        gestureListener = listener;
    }

    public void setGestures(int mask) {
        gestures = mask;
    }

    public boolean isFollowing() {
        return follow;
    }

    public void setFollow(boolean value) {
        follow = value;
        renderNow();
    }

    private boolean enabled(int gesture) {
        return (gestures & gesture) != 0;
    }

    private void notice(String text) {
        if (gestureListener != null) gestureListener.onGestureNotice(text);
    }

    /** What is under a view pixel ("model|joint", "room|…", "placed|…", "none|…"). */
    private ActionOutcome hold(float viewX, float viewY) {
        if (session == 0 || getWidth() <= 0 || getHeight() <= 0) return null;
        final int rw = renderWidth();
        final int rh = renderHeight();
        return NativeBridge.holdView(session, rw, rh, yaw, pitch, zoom,
                renderFlags | settingsFlags, panX, panY, roomYaw, follow, dolly,
                viewX * rw / getWidth(), viewY * rh / getHeight(), enabled(G_BONE), enabled(G_SCRUB));
    }

    private String pick(float viewX, float viewY, boolean place) {
        if (session == 0 || getWidth() <= 0 || getHeight() <= 0) return "none|";
        final int rw = renderWidth();
        final int rh = renderHeight();
        final String hit = NativeBridge.pickView(session, rw, rh, yaw, pitch, zoom,
                renderFlags | settingsFlags, panX, panY, roomYaw, follow, dolly,
                viewX * rw / getWidth(), viewY * rh / getHeight(), place);
        return hit == null ? "none|" : hit;
    }

    /** Continue the bound MOT from `frame` (after a scrub, a benchmark, a new sound). */
    public void resumeMotionAt(float frame) {
        if (session == 0 || staticImagePreview) return;
        NativeBridge.playbackBind(session, clock);
        NativeBridge.playbackSeek(clock, frame);
        resumeMotion();
    }

    /** Plays the bound MOT on from where it stands; one that ended plays from the start. */
    public boolean resumeMotion() {
        if (session == 0 || staticImagePreview) return false;
        if (Float.isNaN(clock[NativeBridge.CLOCK_FRAME])) NativeBridge.playbackBind(session, clock);
        if (!NativeBridge.playbackStart(clock)) return false;
        clockMs = SystemClock.uptimeMillis();
        cutsceneAudio.play(session, motionFrame(), motionSpeed);
        removeCallbacks(motionTick);
        postOnAnimation(motionTick);
        return true;
    }

    /** The clock to now, with what its end or its loop brings. */
    private void advanceMotion() {
        final long now = SystemClock.uptimeMillis();
        final int step = NativeBridge.playbackAdvance(clock, (now - clockMs) / 1000.0f, motionSpeed);
        clockMs = now;
        if ((step & NativeBridge.CLOCK_SOUND_AGAIN) != 0) cutsceneAudio.play(session, motionFrame(), motionSpeed);
        if ((step & NativeBridge.CLOCK_ENDED) != 0) {
            cutsceneAudio.stop();
            removeCallbacks(fullFrame);
            postDelayed(fullFrame, 150);
        }
    }

    /** The size the view's frames are rendered at: what the camera's sizes start from. */
    public int[] captureViewSize() {
        return new int[]{renderWidth(), renderHeight()};
    }

    /** What a picture is taken of, read on the UI thread; rendered later on a worker. */
    public static final class CaptureState {
        long session;
        int viewWidth, viewHeight;
        float yaw, pitch, zoom, panX, panY, roomYaw, dolly;
        boolean follow;
        int flags;
        // The motion playing when the shutter was pressed (NaN, 0: still):
        // a slow shutter blurs it.
        float motionFrame = Float.NaN;
        float motionFps;
        String subtitle;
        float[] subtitleStyle;
        Bitmap still;  // a still image is copied as it is
    }

    /** The view's camera now, for a picture of plan's size (NativeBridge.cameraPlan(0, ...)). */
    public CaptureState captureState(int[] plan) {
        final CaptureState state = new CaptureState();
        if (session == 0 || staticImagePreview) {
            state.still = bitmap == null || bitmap.isRecycled() ? null : bitmap.copy(Bitmap.Config.ARGB_8888, false);
            return state;
        }
        state.session = session;
        state.viewWidth = renderWidth();
        state.viewHeight = renderHeight();
        state.yaw = yaw;
        state.pitch = pitch;
        state.zoom = zoom;
        state.panX = panX;
        state.panY = panY;
        state.roomYaw = roomYaw;
        state.dolly = dolly;
        state.follow = follow;
        state.flags = renderFlags | settingsFlags | lineFlags(plan[0], plan[1]);
        if (isMotionPlaying()) {
            advanceMotion();
            state.motionFrame = motionFrame();
            state.motionFps = MOTION_FRAMES_PER_SECOND * motionSpeed;
        }
        state.subtitle = subtitle;
        state.subtitleStyle = subtitleStyle;
        return state;
    }

    /**
     * A picture as the core's camera plans it: the view's camera without the interface, framed
     * for the picture's shape and developed with the camera settings (in tiles past one render).
     * Safe off the UI thread; null when it could not be made (memory).
     */
    public static Bitmap renderPhoto(CaptureState state, int[] plan) {
        if (state.still != null) return state.still;
        if (state.session == 0 || plan == null || plan.length < 10) return null;
        try {
            final Bitmap image = Bitmap.createBitmap(plan[0], plan[1], Bitmap.Config.ARGB_8888);
            if (NativeBridge.renderCapture(state.session, 0, state.viewWidth, state.viewHeight, state.yaw,
                    state.pitch, state.zoom, state.flags, state.panX, state.panY, state.roomYaw, state.follow,
                    state.dolly, state.motionFrame, state.motionFps, image)) {
                if (plan[9] != 0) drawSubtitleOn(new Canvas(image), image.getWidth(), image.getHeight(), state);
                return image;
            }
            image.recycle();
        } catch (IllegalArgumentException | OutOfMemoryError error) {
            return null;
        }
        return null;
    }

    /**
     * A RAW picture (DNG) into the open file fd; developed, when given (plan's size), gets the
     * developed picture as well (RAW + JPEG).
     */
    public static boolean writeRaw(CaptureState state, int fd, Bitmap developed, boolean subtitles) {
        if (state.session == 0) return false;
        final boolean ok = NativeBridge.writeCaptureDng(state.session, state.viewWidth, state.viewHeight, state.yaw,
                state.pitch, state.zoom, state.flags, state.panX, state.panY, state.roomYaw, state.follow,
                state.dolly, state.motionFrame, state.motionFps, fd, developed);
        if (ok && developed != null && subtitles && state.subtitle != null) {
            drawSubtitleOn(new Canvas(developed), developed.getWidth(), developed.getHeight(), state);
        }
        return ok;
    }

    private static void drawSubtitleOn(Canvas canvas, int width, int height, CaptureState state) {
        drawSubtitleText(canvas, width, height, state.subtitle, state.subtitleStyle,
                new Paint(Paint.ANTI_ALIAS_FLAG));
    }

    /**
     * Frames at the video's size while it records (0 x 0 stops): the render thread draws them
     * through the core camera, the view shows them in the viewfinder's frame.
     */
    public void setRecording(int width, int height, boolean subtitles) {
        videoWidth = Math.max(0, width);
        videoHeight = Math.max(0, height);
        videoSubtitles = subtitles;
        recordedSeconds = 0;
        renderNow();
    }

    /** The recording's clock for the viewfinder. */
    public void setRecordedSeconds(int seconds) {
        recordedSeconds = seconds;
        renderNow();
    }

    private boolean canUseStaticImagePreview() {
        if (session == 0) return false;
        final BlackWidowState state = BlackWidowState.fromNative(
                NativeBridge.blackWidowState(session));
        return state.canPreviewImage;
    }

    private void releaseBitmap() {
        if (bitmap != null) {
            bitmap.recycle();
            bitmap = null;
        }
        if (previewBitmap != null) {
            previewBitmap.recycle();
            previewBitmap = null;
        }
        showingPreview = false;
    }

    private Bitmap previewTarget(int width, int height) {
        if (previewBitmap != null && !previewBitmap.isRecycled()
                && previewBitmap.getWidth() == width && previewBitmap.getHeight() == height) {
            return previewBitmap;
        }
        if (previewBitmap != null) previewBitmap.recycle();
        try {
            previewBitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        } catch (IllegalArgumentException | OutOfMemoryError error) {
            previewBitmap = null;
        }
        return previewBitmap;
    }

    private boolean moving() {
        return touching || isMotionPlaying() || NativeBridge.touchMoving(touch);
    }

    private Bitmap writableBitmap(int width, int height) {
        if (width <= 0 || height <= 0) return null;
        if (bitmap != null && !bitmap.isRecycled()
                && bitmap.getWidth() == width && bitmap.getHeight() == height) {
            return bitmap;
        }
        releaseBitmap();
        try {
            bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
            return bitmap;
        } catch (IllegalArgumentException | OutOfMemoryError error) {
            bitmap = null;
            return null;
        }
    }

    private void clearStaticImagePreview() {
        staticImagePreview = false;
        releaseBitmap();
        invalidate();
    }

    /** Applies the viewer settings; a playing motion keeps its frame. */
    public void applySettings(int maxSide, long frameMs, float speed, int flags, boolean shadows,
                              boolean preview, int meshLine, int collisionLine) {
        meshLineUnits = Math.max(1, Math.min(16, meshLine));
        collisionLineUnits = Math.max(1, Math.min(16, collisionLine));
        fastPreview = preview;
        if (isMotionPlaying() && speed > 0.0f && speed != motionSpeed) {
            advanceMotion();  // what has passed, at the speed it passed at
            if (isMotionPlaying()) cutsceneAudio.play(session, motionFrame(), speed);
        }
        maxRenderSide = Math.max(128, Math.min(7680, maxSide));
        motionMinFrameMs = Math.max(8, frameMs);
        motionSpeed = speed > 0.0f ? speed : 1.0f;
        settingsFlags = flags;
        removeCallbacks(roomTick);
        if ((flags & RENDER_ROOM_ANIMATE) != 0) postDelayed(roomTick, 66);
        shadowsAtOpen = shadows;
        if (!staticImagePreview) renderNow();
    }

    /** Play the MOT the native session has just been given, from its start. */
    public boolean startMotion() {
        if (session == 0 || staticImagePreview) return false;
        NativeBridge.playbackBind(session, clock);
        return resumeMotion();
    }

    /** Freeze on the current pose (the motion stays bound). */
    public void pauseMotion() {
        final boolean was = isMotionPlaying();
        clock[NativeBridge.CLOCK_PLAYING] = 0.0f;
        cutsceneAudio.stop();
        removeCallbacks(motionTick);
        if (was) {
            removeCallbacks(fullFrame);
            postDelayed(fullFrame, 150);
        }
    }

    public boolean isMotionPlaying() {
        return clock[NativeBridge.CLOCK_PLAYING] != 0.0f;
    }

    /** The frame the motion (or cutscene) stands at, 0 without one. */
    public float motionFrame() {
        return Float.isNaN(clock[NativeBridge.CLOCK_FRAME]) ? 0.0f : clock[NativeBridge.CLOCK_FRAME];
    }

    public void setSession(long newSession) {
        pauseMotion();
        clock[NativeBridge.CLOCK_FRAME] = Float.NaN;
        if (flyMode) leaveFly();
        NativeBridge.resetCamera();
        ++generation;
        synchronized (renderLock) {
            pendingRequest = null;
        }
        session = newSession;
        // Shadows start on; native ignores the flag when no SHW is bound.
        renderFlags = (shadowsAtOpen ? RENDER_SHADOWS : 0) |
                (roomVisible ? RENDER_ROOM : 0) |
                (roomCollisionVisible ? RENDER_ROOM_COLLISION : 0);
        hierarchyAvailable = false;
        staticImagePreview = false;
        releaseBitmap();
        setDirectShown(false);
        invalidate();
        if (session == 0) return;
        if (BlackWidowState.fromNative(NativeBridge.blackWidowState(session)).uvMapView) {
            renderFlags = RENDER_UV_LAYOUT;
        }

        if (canUseStaticImagePreview()) {
            loadStaticImagePreview();
        } else {
            resetView();
        }
    }

    private void loadStaticImagePreview() {
        if (!canUseStaticImagePreview()) {
            clearStaticImagePreview();
            return;
        }

        final int width = NativeBridge.imagePreviewWidth(session);
        final int height = NativeBridge.imagePreviewHeight(session);
        final long expected = (long) width * (long) height;
        if (width <= 0 || height <= 0 || expected <= 0L ||
                expected > Integer.MAX_VALUE) {
            clearStaticImagePreview();
            return;
        }

        final Bitmap target = writableBitmap(width, height);
        if (target == null || !NativeBridge.imagePreview(session, target)) {
            clearStaticImagePreview();
            return;
        }

        staticImagePreview = true;
        pictureView = new double[12];
        lastRenderMs = SystemClock.uptimeMillis();
        invalidate();
    }

    /** Reload the currently selected native static preview without replacing the session. */
    public void refreshStaticImagePreview() {
        if (session == 0) return;
        staticImagePreview = false;
        loadStaticImagePreview();
    }

    // ---- Fly camera ----------------------------------------------------------

    /** Flying with the sticks (the drone), not the free camera. */
    public boolean isDroneFlying() {
        return flyMode && sticks;
    }

    public boolean isFlyMode() {
        return flyMode;
    }

    /**
     * Switches between the orbit camera and the fly camera. The fly camera starts where the orbit
     * camera stands, looking the same way, so the picture does not jump; back in orbit the camera
     * frames the model / stage again from the direction it last looked.
     */
    public boolean setFlyMode(boolean on) {
        return setFlyMode(on, true);
    }

    /**
     * The camera at its own eye (on) or orbiting again (off); with sticks it is the drone, without
     * them the free camera of camera mode. Already flying, only the sticks change.
     */
    public boolean setFlyMode(boolean on, boolean withSticks) {
        if (on && flyMode) {
            if (sticks != withSticks) {
                for (int side = 0; side < 2; ++side) releaseStick(side);
                removeCallbacks(flyTick);
                sticks = withSticks;
                hud.reset();
                renderNow();
            }
            return true;
        }
        if (on == flyMode) return true;
        if (on) {
            if (session == 0 || staticImagePreview || isUvLayoutVisible()) return false;
            claimCamera();
            // The core puts the fly eye where the orbit camera stands.
            if (!NativeBridge.enterFly(session, renderWidth(), renderHeight(), yaw, pitch, zoom,
                    renderFlags | settingsFlags, panX, panY, roomYaw, follow, dolly)) {
                return false;
            }
            // The eye already stands where the pan and dolly put the camera.
            panX = 0.0f;
            panY = 0.0f;
            dolly = 0.0f;
            NativeBridge.touchClear(touch);
            hud.reset();
            flyMode = true;
            sticks = withSticks;
        } else {
            leaveFly();
        }
        renderNow();
        return true;
    }

    /** Back to orbit: the core leaves the orbit turning round where the flight looked, and says the pose. */
    private void leaveFly() {
        flyMode = false;
        final float[] pose = NativeBridge.leaveFly(session, yaw, pitch);
        if (pose != null && pose.length >= 5) {
            yaw = pose[0];
            pitch = pose[1];
            panX = pose[2];
            panY = pose[3];
            dolly = pose[4];
        }
        for (int side = 0; side < 2; ++side) releaseStick(side);
        removeCallbacks(flyTick);
        touching = false;
    }

    /**
     * A camera gesture on a cutscene whose cuts drive the view: the core
     * hands the shot's camera over and the gesture continues from it (the
     * free camera stands at the shot's eye). Nothing happens otherwise.
     */
    private void claimCamera() {
        if (session == 0) return;
        final float[] view = NativeBridge.demoTakeCamera(session);
        if (view == null || view.length < 3) return;
        yaw = view[0];
        pitch = view[1];
        zoom = Math.max(GestureHud.ZOOM_MIN, Math.min(GestureHud.ZOOM_MAX, view[2]));
        panX = 0.0f;
        panY = 0.0f;
        dolly = 0.0f;
        if (gestureListener != null) post(gestureListener::onCameraTaken);
    }

    /** Only the stick is shown: the core puts the knob on the finger, or on the ring past it. */
    private void showStick(int side) {
        final float[] knob = NativeBridge.stickKnob(stickX[side] - stickBaseX[side],
                stickY[side] - stickBaseY[side], getResources().getDisplayMetrics().density);
        final float kx = knob != null && knob.length >= 2 ? knob[0] : 0.0f;
        final float ky = knob != null && knob.length >= 2 ? knob[1] : 0.0f;
        hud.showStick(side, stickBaseX[side], stickBaseY[side], stickBaseX[side] + kx, stickBaseY[side] + ky);
    }

    private void releaseStick(int side) {
        stickId[side] = MotionEvent.INVALID_POINTER_ID;
        hud.releaseStick(side);
    }

    private boolean onFlyTouch(MotionEvent event) {
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                final int index = event.getActionIndex();
                final float x = event.getX(index), y = event.getY(index);
                final int side = x < getWidth() * 0.5f ? 0 : 1;
                if (stickId[side] == MotionEvent.INVALID_POINTER_ID) {
                    final boolean first = stickId[0] == MotionEvent.INVALID_POINTER_ID
                            && stickId[1] == MotionEvent.INVALID_POINTER_ID;
                    stickId[side] = event.getPointerId(index);
                    stickBaseX[side] = stickX[side] = x;
                    stickBaseY[side] = stickY[side] = y;
                    showStick(side);
                    touching = true;
                    if (first) {
                        flyLastMs = SystemClock.uptimeMillis();
                        postOnAnimation(flyTick);
                    }
                }
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int side = 0; side < 2; ++side) {
                    if (stickId[side] == MotionEvent.INVALID_POINTER_ID) continue;
                    final int index = event.findPointerIndex(stickId[side]);
                    if (index < 0) continue;
                    stickX[side] = event.getX(index);
                    stickY[side] = event.getY(index);
                    showStick(side);
                }
                break;
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP: {
                final int id = event.getPointerId(event.getActionIndex());
                for (int side = 0; side < 2; ++side) {
                    if (stickId[side] == id) releaseStick(side);
                }
                if (event.getActionMasked() == MotionEvent.ACTION_UP) {
                    for (int side = 0; side < 2; ++side) releaseStick(side);
                    touching = false;
                    renderThrottled(true);
                }
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                for (int side = 0; side < 2; ++side) releaseStick(side);
                touching = false;
                renderThrottled(true);
                break;
            default:
                break;
        }
        invalidate();
        return true;
    }

    public void resetView() {
        if (flyMode) leaveFly();
        NativeBridge.resetCamera();
        float[] start = session != 0L && !staticImagePreview ? NativeBridge.stageStartView(session) : null;
        yaw = start != null ? start[0] : DEFAULT_YAW;
        pitch = start != null ? start[1] : -0.45f;
        zoom = start != null ? start[2] : 1.0f;
        panX = 0.0f;
        panY = 0.0f;
        dolly = 0.0f;
        hud.reset();
        roomYaw = 0.0f;
        NativeBridge.touchClear(touch);
        if (staticImagePreview) {
            invalidate();
        } else {
            renderNow();
        }
    }

    /** One of the bar's switches (NativeBridge.TOOL_*): the line to show, "" when it is none of this file's. */
    public String pressSwitch(int tool) {
        if (staticImagePreview || isUvLayoutVisible()) return "";
        final int[] flags = {renderFlags};
        final String line = NativeBridge.pressSwitch(session, tool, flags);
        if (line == null || line.isEmpty()) return "";
        // The base room's collision brings the room with it.
        if ((flags[0] & RENDER_ROOM) != 0) roomVisible = true;
        if (tool == NativeBridge.TOOL_STAGE_COLLISION) roomCollisionVisible = (flags[0] & RENDER_ROOM_COLLISION) != 0;
        renderFlags = flags[0];
        renderNow();
        return line;
    }

    public boolean isRoomDrawn() { return (renderFlags & RENDER_ROOM) != 0; }

    public boolean isWireframe() {
        return !staticImagePreview && !isUvLayoutVisible() &&
                (renderFlags & RENDER_WIREFRAME) != 0;
    }

    public boolean areBoundsVisible() { return (renderFlags & RENDER_BOUNDS) != 0; }

    public boolean areNormalsVisible() { return (renderFlags & RENDER_NORMALS) != 0; }

    public void setHierarchyAvailable(boolean available) {
        final boolean hierarchyWasRequested = (renderFlags & RENDER_HIERARCHY) != 0;
        hierarchyAvailable = !staticImagePreview && available;
        if ((!hierarchyAvailable || isUvLayoutVisible()) && hierarchyWasRequested) {
            renderFlags &= ~RENDER_HIERARCHY;
            renderNow();
        }
    }

    public boolean isHierarchyVisible() {
        return !staticImagePreview && !isUvLayoutVisible() && hierarchyAvailable &&
                (renderFlags & RENDER_HIERARCHY) != 0;
    }

    public void setRoomVisible(boolean visible) {
        roomVisible = visible;
        if (isUvLayoutVisible()) return;
        if (visible) {
            renderFlags |= RENDER_ROOM;
        } else {
            renderFlags &= ~RENDER_ROOM;
            roomCollisionVisible = false;
            renderFlags &= ~RENDER_ROOM_COLLISION;
        }
        if (!staticImagePreview) renderNow();
    }

    public boolean isRoomCollisionVisible() {
        return !staticImagePreview && !isUvLayoutVisible() &&
                (renderFlags & RENDER_ROOM_COLLISION) != 0;
    }

    public void refreshRoom() {
        if (!staticImagePreview && !isUvLayoutVisible()) renderNow();
    }

    public void setCollisionVisible(boolean visible) {
        if (staticImagePreview || isUvLayoutVisible()) return;
        if (visible) {
            renderFlags |= RENDER_COLLISION;
        } else {
            renderFlags &= ~RENDER_COLLISION;
        }
        renderNow();
    }

    public boolean isCollisionVisible() {
        return !staticImagePreview && !isUvLayoutVisible() &&
                (renderFlags & RENDER_COLLISION) != 0;
    }

    public boolean isShadowVisible() {
        return !staticImagePreview && !isUvLayoutVisible() &&
                (renderFlags & RENDER_SHADOWS) != 0;
    }

    public boolean isUvLayoutVisible() {
        return !staticImagePreview && (renderFlags & RENDER_UV_LAYOUT) != 0;
    }

    /** High resolutions (2K and up) render larger than the screen and are shown scaled down. */
    private boolean supersampled() {
        return maxRenderSide > 1024;
    }

    private float renderScale() {
        final float w = Math.max(64, getWidth());
        final float h = Math.max(64, getHeight());
        final float longest = Math.max(w, h);
        if (supersampled()) return maxRenderSide / longest;
        return longest <= maxRenderSide ? 1.0f : maxRenderSide / longest;
    }

    private int renderWidth() {
        return Math.max(64, Math.round(Math.max(64, getWidth()) * renderScale()));
    }

    private int renderHeight() {
        return Math.max(64, Math.round(Math.max(64, getHeight()) * renderScale()));
    }

    /** A frame while the view moves: half size, and never above about 1024 on the long side. */
    private float previewScale() {
        final float half = renderScale() * 0.5f;
        final float longest = Math.max(64, Math.max(getWidth(), getHeight()));
        return Math.min(half, Math.max(0.1f, 1024.0f / longest));
    }

    /** Render flags with the line widths (bits 16-21 meshes, 22-27 collisions) for a frame of this size. */
    private int lineFlags(int width, int height) {
        final float k = Math.max(width, height) / 720.0f;
        final int mesh = Math.max(1, Math.min(63, Math.round(meshLineUnits * Math.max(1.0f, k))));
        final int collision = Math.max(1, Math.min(63, Math.round(collisionLineUnits * Math.max(1.0f, k))));
        return (mesh << 16) | (collision << 22);
    }

    /** One step down the resolution list (memory ran out); the listener stores it. */
    private void lowerResolution() {
        int next = 360;
        for (final int step : RESOLUTION_STEPS) {
            if (step < maxRenderSide) {
                next = step;
                break;
            }
        }
        if (next == maxRenderSide) return;
        maxRenderSide = next;
        notice("Not enough memory: resolution lowered to " + next + " px");
        if (resolutionListener != null) resolutionListener.accept(next);
        renderNow();
    }

    void setResolutionListener(java.util.function.IntConsumer listener) {
        resolutionListener = listener;
    }

    /** The session is shown as its own picture (a texture, a description), not as rendered frames. */
    boolean showsStaticPicture() {
        return staticImagePreview;
    }

    // Runs once, when the next frame or picture of the session is on the screen.
    private Runnable whenShown;

    void whenNextShown(Runnable action) {
        whenShown = action;
    }

    private void notifyShown() {
        final Runnable action = whenShown;
        whenShown = null;
        if (action != null) action.run();
    }

    // ---- Render thread ----------------------------------------------------
    //
    // The UI thread only describes the frame it wants (camera, flags, motion
    // frame); the "dmc-render" thread poses and renders the latest request
    // into a direct buffer, and the UI thread copies it into the shown
    // bitmap. Requests replace each other, so a slow frame never builds a
    // queue, and touches are handled while a frame is being drawn.
    private static final class FrameRequest {
        long session;
        int generation;
        int width;
        int height;
        float yaw, pitch, zoom, panX, panY, roomYaw, dolly, motionFrame;
        int flags;
        boolean follow;
        boolean preview;
        String subtitle;          // the core's subtitle for this frame (null none)
        float[] subtitleStyle;
        boolean video;            // a recording's frame, at the video's size
        int viewWidth, viewHeight;     // the view's render size the camera frames from
        int screenWidth, screenHeight; // the view on screen, for the viewfinder
        int recordedSeconds;
        float[] finder;           // the core's viewfinder for this frame
        String finderStatus;
    }

    // Pixels live in native memory: ByteBuffer.allocateDirect is limited by the
    // Java heap, which two 8K frames (2 x ~120 MB) exceed. A buffer is freed
    // once, when it is neither listed nor on its way to the screen.
    private static final class FrameBuffer {
        final java.nio.ByteBuffer pixels;
        final int width;
        final int height;
        boolean busy;
        boolean retired;  // dropped while busy: freed when released
        private boolean freed;

        FrameBuffer(int width, int height) {
            this.width = width;
            this.height = height;
            pixels = NativeBridge.allocateFrameBuffer((long) width * height * 4L);
            if (pixels == null) throw new OutOfMemoryError("frame buffer " + width + "x" + height);
        }

        void dispose() {
            if (freed) return;
            freed = true;
            NativeBridge.freeFrameBuffer(pixels);
        }
    }

    /** Drops every buffer: free ones now, busy ones when they are released. Holds renderLock. */
    private void retireFrameBuffers() {
        for (FrameBuffer buffer : frameBuffers) {
            if (buffer.busy) buffer.retired = true; else buffer.dispose();
        }
        frameBuffers.clear();
    }

    private final Object renderLock = new Object();
    private final java.util.ArrayList<FrameBuffer> frameBuffers = new java.util.ArrayList<>();
    private HandlerThread renderThread;
    private Handler renderHandler;
    private FrameRequest pendingRequest;
    private boolean renderScheduled;
    private int generation;
    private long lastRequestMs;

    private final Runnable renderJob = new Runnable() {
        @Override public void run() {
            while (true) {
                final FrameRequest request;
                FrameBuffer target = null;
                synchronized (renderLock) {
                    request = pendingRequest;
                    pendingRequest = null;
                    if (request == null) {
                        renderScheduled = false;
                        return;
                    }
                    for (FrameBuffer buffer : frameBuffers) {
                        if (!buffer.busy && buffer.width == request.width && buffer.height == request.height) {
                            target = buffer;
                            break;
                        }
                    }
                    if (target == null) {
                        // Drop buffers of other sizes that are free; keep at most a few.
                        for (int k = frameBuffers.size() - 1; k >= 0; --k) {
                            final FrameBuffer old = frameBuffers.get(k);
                            if (!old.busy && (old.width != request.width || old.height != request.height)) {
                                frameBuffers.remove(k).dispose();
                            }
                        }
                        final boolean big = (long) request.width * request.height * 4L > 32L * 1024L * 1024L;
                        if (frameBuffers.size() >= (big ? 2 : 4)) {
                            // Every buffer is still on its way to the screen:
                            // keep the request; releasing a buffer resumes it.
                            if (pendingRequest == null) pendingRequest = request;
                            renderScheduled = false;
                            return;
                        }
                        try {
                            target = new FrameBuffer(request.width, request.height);
                        } catch (OutOfMemoryError error) {
                            retireFrameBuffers();
                            renderScheduled = false;
                            post(() -> lowerResolution());
                            return;
                        }
                        frameBuffers.add(target);
                    }
                    target.busy = true;
                }
                target.pixels.clear();
                final int status = request.video
                        ? NativeBridge.renderVideoFrame(request.session, request.viewWidth, request.viewHeight,
                                request.yaw, request.pitch, request.zoom, request.flags, request.panX, request.panY,
                                request.roomYaw, request.follow, request.dolly, request.motionFrame, target.pixels)
                        : NativeBridge.renderToBuffer(request.session, request.width, request.height,
                                request.yaw, request.pitch, request.zoom, request.flags, request.panX, request.panY,
                                request.roomYaw, request.follow, request.dolly, request.motionFrame, target.pixels);
                final Object[] finder = NativeBridge.viewfinder(request.session, request.screenWidth,
                        request.screenHeight, request.zoom, request.video, request.recordedSeconds);
                if (finder != null && finder.length == 2) {
                    request.finder = (float[]) finder[0];
                    request.finderStatus = (String) finder[1];
                }
                // Read with the frame it belongs to (the render thread holds the session).
                request.subtitle = NativeBridge.demoSubtitle(request.session);
                request.subtitleStyle = request.subtitle != null ? NativeBridge.demoSubtitleStyle(request.session) : null;
                final FrameBuffer done = target;
                post(() -> present(request, done, status));
            }
        }
    };

    private void releaseFrame(FrameBuffer buffer) {
        synchronized (renderLock) {
            buffer.busy = false;
            if (buffer.retired) buffer.dispose();
            if (pendingRequest != null && !renderScheduled && renderHandler != null) {
                renderScheduled = true;
                renderHandler.post(renderJob);
            }
        }
    }

    private void present(FrameRequest request, FrameBuffer buffer, int status) {
        // Bit 4: the GPU already put the frame on the window under this view.
        final boolean direct = (status & 4) != 0;
        status &= 3;
        if (request.generation != generation || status == 0 || staticImagePreview) {
            releaseFrame(buffer);
            return;
        }
        if (direct) {
            releaseFrame(buffer);
            setDirectShown(true);
            frameShown(request, status);
            return;
        }
        // A bitmap over 100 MB, or one the GPU cannot take as a texture, is
        // drawn by the software canvas.
        final boolean large = Math.max(request.width, request.height) > 4096
                || (long) request.width * request.height * 4L > 90L * 1024L * 1024L;
        if (large != softwareLayer) {
            softwareLayer = large;
            setLayerType(large ? LAYER_TYPE_SOFTWARE : LAYER_TYPE_NONE, null);
        }
        final Bitmap target = request.preview ? previewTarget(request.width, request.height)
                : writableBitmap(request.width, request.height);
        if (target == null && !request.preview && supersampled()) {
            releaseFrame(buffer);
            lowerResolution();
            return;
        }
        if (target != null) {
            buffer.pixels.rewind();
            target.copyPixelsFromBuffer(buffer.pixels);
            showingPreview = request.preview;
            setDirectShown(false);
        }
        releaseFrame(buffer);
        frameShown(request, status);
    }

    /** What every shown frame brings along: its subtitle, the viewfinder, the end of a motion. */
    private void frameShown(FrameRequest request, int status) {
        subtitle = request.subtitle;
        subtitleStyle = request.subtitleStyle;
        finderGeometry = request.finder;
        finderStatus = request.finderStatus;
        if (status == 2 && isMotionPlaying()) {
            clock[NativeBridge.CLOCK_PLAYING] = 0.0f;
            removeCallbacks(motionTick);
        }
        lastRenderMs = SystemClock.uptimeMillis();
        invalidate();
        notifyShown();
        if (request.preview) {
            removeCallbacks(fullFrame);
            postDelayed(fullFrame, 150);
        }
    }

    /** Frames straight on the window under the view: the view's own picture steps aside (transparent). */
    private void setDirectShown(boolean on) {
        if (directShown == on) return;
        directShown = on;
        setBackgroundColor(on ? 0x00000000 : 0xff121216);
    }

    /** The window under the view is gone: frames come back as pictures again. */
    public void presentSurfaceGone() {
        if (!directShown) return;
        setDirectShown(false);
        renderNow();
    }

    // ---- this phone in a headset (HeadsetWindow draws) ----

    private boolean worn;
    private final java.util.concurrent.atomic.AtomicInteger wornMotion =
            new java.util.concurrent.atomic.AtomicInteger(Float.floatToIntBits(Float.NaN));

    /** The head goes where this view's camera stands; false: nothing here to stand in. */
    public boolean wear() {
        if (session == 0 || staticImagePreview || isUvLayoutVisible() || videoWidth > 0) return false;
        claimCamera();
        if (!NativeBridge.headsetEnter(session, renderWidth(), renderHeight(), yaw, zoom, wornFlags(), panX, panY, roomYaw, follow, dolly)) return false;
        synchronized (renderLock) {
            pendingRequest = null;
        }
        wornMotion.set(Float.floatToIntBits(Float.NaN));
        worn = true;
        return true;
    }

    public void takeOff() {
        if (!worn) return;
        worn = false;
        NativeBridge.headsetLeave();
        renderNow();
    }

    /** What a frame in the headset is drawn with. */
    int wornFlags() {
        return renderFlags | settingsFlags;
    }

    long wornSession() {
        return session;
    }

    /** Where the motion went since the last frame, NaN when it did not; from the drawing thread. */
    float takeWornMotion() {
        return Float.intBitsToFloat(wornMotion.getAndSet(Float.floatToIntBits(Float.NaN)));
    }

    /** Ask the render thread for a frame; motionFrame NaN keeps the pose. */
    private void requestFrame(float motionFrame) {
        if (session == 0 || getWidth() <= 0 || getHeight() <= 0 || staticImagePreview) return;
        final FrameRequest request = new FrameRequest();
        request.video = videoWidth > 0 && videoHeight > 0;
        request.preview = !request.video && fastPreview && moving() && (renderFlags & RENDER_UV_LAYOUT) == 0;
        request.width = request.video ? videoWidth
                : request.preview ? Math.max(64, Math.round(getWidth() * previewScale())) : renderWidth();
        request.height = request.video ? videoHeight
                : request.preview ? Math.max(64, Math.round(getHeight() * previewScale())) : renderHeight();
        request.viewWidth = renderWidth();
        request.viewHeight = renderHeight();
        request.screenWidth = getWidth();
        request.screenHeight = getHeight();
        request.recordedSeconds = recordedSeconds;
        request.session = session;
        request.generation = generation;
        request.yaw = yaw;
        request.pitch = pitch;
        request.zoom = zoom;
        request.flags = renderFlags | settingsFlags | (request.preview ? RENDER_PREVIEW : 0)
                | lineFlags(request.width, request.height);
        request.panX = panX;
        request.panY = panY;
        request.roomYaw = roomYaw;
        request.dolly = dolly;
        request.follow = follow;
        // While a motion plays, every frame shows where it stands: frequent
        // camera-only requests (the gyroscope, a drag) must not hold it still.
        if (Float.isNaN(motionFrame) && isMotionPlaying()) {
            advanceMotion();
            motionFrame = motionFrame();
        }
        request.motionFrame = motionFrame;
        lastRequestMs = SystemClock.uptimeMillis();
        if (worn) {
            // The headset's own thread draws; it takes the motion's place from here.
            if (!Float.isNaN(motionFrame)) wornMotion.set(Float.floatToIntBits(motionFrame));
            return;
        }
        synchronized (renderLock) {
            // A pending pose must not be lost when a camera-only request replaces it.
            if (Float.isNaN(motionFrame) && pendingRequest != null && !Float.isNaN(pendingRequest.motionFrame)) {
                request.motionFrame = pendingRequest.motionFrame;
            }
            pendingRequest = request;
            if (renderHandler == null) {
                renderThread = new HandlerThread("dmc-render");
                renderThread.start();
                renderHandler = new Handler(renderThread.getLooper());
            }
            if (!renderScheduled) {
                renderScheduled = true;
                renderHandler.post(renderJob);
            }
        }
    }

    public interface BenchmarkListener {
        void onBenchmarkDone(String report);
    }

    /**
     * Maximum frame rate with the current settings: the render thread draws full-size frames back
     * to back for `seconds` (camera turning, the motion advancing when one plays) without showing
     * them. A playing motion is paused for the run and resumed after it. False: nothing to measure.
     */
    public boolean runBenchmark(float seconds, String settings, BenchmarkListener listener) {
        if (session == 0 || staticImagePreview || getWidth() <= 0 || getHeight() <= 0) return false;
        final boolean wasPlaying = isMotionPlaying();
        final float motionStart = wasPlaying ? motionFrame() : Float.NaN;
        if (wasPlaying) pauseMotion();
        final long handle = session;
        final int width = renderWidth();
        final int height = renderHeight();
        final int flags = renderFlags | settingsFlags | lineFlags(width, height);
        final float y = yaw, p = pitch, z = zoom, px = panX, py = panY, ry = roomYaw, d = dolly;
        final boolean f = follow;
        final String what = settings + (wasPlaying ? ", motion playing" : "");
        synchronized (renderLock) {
            if (renderHandler == null) {
                renderThread = new HandlerThread("dmc-render");
                renderThread.start();
                renderHandler = new Handler(renderThread.getLooper());
            }
            // On the render thread: no viewer frame is drawn at the same time.
            renderHandler.post(() -> {
                final String report = NativeBridge.benchmarkView(handle, width, height, y, p, z, flags,
                        px, py, ry, f, d, motionStart, seconds, what);
                post(() -> {
                    if (wasPlaying && session == handle) resumeMotionAt(motionStart);
                    renderNow();
                    listener.onBenchmarkDone(report == null ? "Benchmark failed." : report);
                });
            });
        }
        return true;
    }

    public void renderNow() {
        if (session == 0 || getWidth() <= 0 || getHeight() <= 0) return;
        if (staticImagePreview) {
            invalidate();
            return;
        }
        requestFrame(Float.NaN);
    }

    private void renderThrottled(boolean force) {
        if (staticImagePreview) return;
        requestFrame(Float.NaN);
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        removeCallbacks(roomTick);
        if ((settingsFlags & RENDER_ROOM_ANIMATE) != 0) postDelayed(roomTick, 66);
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(roomTick);
        pauseMotion();
        removeCallbacks(fullFrame);
        synchronized (renderLock) {
            pendingRequest = null;
            retireFrameBuffers();
            if (renderThread != null) {
                renderThread.quitSafely();
                renderThread = null;
                renderHandler = null;
                renderScheduled = false;
            }
        }
        super.onDetachedFromWindow();
    }

    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        // The side edges belong to the system back gesture; keep a 200 dp band
        // in the middle of each edge for the motion swipes (Android 10+).
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.Q) {
            final float density = getResources().getDisplayMetrics().density;
            final int edge = Math.round(48.0f * density)  /* the core's edge (spider/touch.cpp) */;
            final int band = Math.round(100.0f * density);
            final int mid = h / 2;
            final java.util.ArrayList<android.graphics.Rect> rects = new java.util.ArrayList<>();
            rects.add(new android.graphics.Rect(0, Math.max(0, mid - band), edge, Math.min(h, mid + band)));
            rects.add(new android.graphics.Rect(Math.max(0, w - edge), Math.max(0, mid - band), w, Math.min(h, mid + band)));
            setSystemGestureExclusionRects(rects);
        }
        if (staticImagePreview) {
            invalidate();
        } else {
            renderNow();
        }
    }

    private String subtitle;
    private float[] subtitleStyle;
    private final Paint pixelPaint = new Paint();  // no smoothing
    private final Paint subtitlePaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    // The core's viewfinder over the view: {shown, frame x, y, w, h, grid
    // lines x0, y0, x1, y1 ...} and its settings line.
    private float[] finderGeometry;
    private String finderStatus;
    private final Paint finderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint finderText = new Paint(Paint.ANTI_ALIAS_FLAG);
    private int videoWidth;
    private int videoHeight;
    private boolean videoSubtitles;
    private int recordedSeconds;

    private void drawFinder(Canvas canvas) {
        final float[] f = finderGeometry;
        if (f == null || f.length < 5 || f[0] == 0.0f) return;
        final float density = getResources().getDisplayMetrics().density;
        final float x = f[1], y = f[2], w = f[3], h = f[4];
        if (videoWidth == 0) {
            // What the picture leaves out, dimmed.
            finderPaint.setStyle(Paint.Style.FILL);
            finderPaint.setColor(0x8c000000);
            canvas.drawRect(0, 0, getWidth(), y, finderPaint);
            canvas.drawRect(0, y + h, getWidth(), getHeight(), finderPaint);
            canvas.drawRect(0, y, x, y + h, finderPaint);
            canvas.drawRect(x + w, y, getWidth(), y + h, finderPaint);
        }
        finderPaint.setStyle(Paint.Style.STROKE);
        finderPaint.setStrokeWidth(Math.max(1.0f, density));
        finderPaint.setColor(0x60ffffff);
        for (int i = 5; i + 3 < f.length; i += 4) canvas.drawLine(f[i], f[i + 1], f[i + 2], f[i + 3], finderPaint);
        finderPaint.setColor(videoWidth > 0 ? 0xd0ff4040 : 0xc0ffffff);
        finderPaint.setStrokeWidth(Math.max(1.5f, 1.5f * density));
        canvas.drawRect(x, y, x + w, y + h, finderPaint);
        final String status = finderStatus;
        if (status == null || status.isEmpty()) return;
        finderText.setTextSize(12.0f * density);
        finderText.setShadowLayer(3.0f * density, 0, 0, 0xff000000);
        float line = y + 18.0f * density;
        for (final String text : status.split("\n")) {
            finderText.setColor(text.startsWith("\u25cf") ? 0xffff5050 : 0xffffffff);
            canvas.drawText(text, x + 10.0f * density, line, finderText);
            line += 16.0f * density;
        }
    }

    /** The core's subtitle, drawn as it says: centred lines, an outline in its back colour. */
    private void drawSubtitle(Canvas canvas) {
        drawSubtitle(canvas, getWidth(), getHeight());
    }

    private void drawSubtitle(Canvas canvas, int width, int height) {
        drawSubtitleText(canvas, width, height, subtitle, subtitleStyle, subtitlePaint);
    }

    private static void drawSubtitleText(Canvas canvas, int width, int height, String text, float[] s,
                                         Paint subtitlePaint) {
        if (text == null || s == null || s.length < 10) return;
        final float size = Math.max(8.0f, s[2] * height);
        final int alpha = Math.round(Math.max(0.0f, Math.min(1.0f, s[3])) * 255.0f);
        subtitlePaint.setTextSize(size);
        subtitlePaint.setTextAlign(Paint.Align.CENTER);
        float y = s[1] * height + size;
        final float x = s[0] * width;
        for (final String line : text.split("\n")) {
            subtitlePaint.setStyle(Paint.Style.STROKE);
            subtitlePaint.setStrokeWidth(Math.max(2.0f, size * 0.14f));
            subtitlePaint.setColor(android.graphics.Color.argb(alpha, (int) s[7], (int) s[8], (int) s[9]));
            canvas.drawText(line, x, y, subtitlePaint);
            subtitlePaint.setStyle(Paint.Style.FILL);
            subtitlePaint.setColor(android.graphics.Color.argb(alpha, (int) s[4], (int) s[5], (int) s[6]));
            canvas.drawText(line, x, y, subtitlePaint);
            y += size * 1.2f;
        }
    }

    /** The view's picture with its subtitle, at a size of its own (a video frame). */
    public void drawCapture(Canvas canvas, int width, int height) {
        final Bitmap shown = staticImagePreview ? bitmap : (showingPreview ? previewBitmap : bitmap);
        if (shown == null || shown.isRecycled()) return;
        // A video frame: drawn whole, the subtitle as the camera settings say.
        if (!staticImagePreview && videoWidth > 0) {
            if (shown.getWidth() != videoWidth || shown.getHeight() != videoHeight) return;
            canvas.drawBitmap(shown, null, new android.graphics.Rect(0, 0, width, height), paint);
            if (videoSubtitles) drawSubtitle(canvas, width, height);
            return;
        }
        if (staticImagePreview) {
            final float scale = Math.min((float) width / shown.getWidth(), (float) height / shown.getHeight());
            final float left = (width - shown.getWidth() * scale) * 0.5f;
            final float top = (height - shown.getHeight() * scale) * 0.5f;
            canvas.drawBitmap(shown, null,
                    new RectF(left, top, left + shown.getWidth() * scale, top + shown.getHeight() * scale), paint);
            return;
        }
        canvas.drawBitmap(shown, null, new android.graphics.Rect(0, 0, width, height), paint);
        drawSubtitle(canvas, width, height);
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (!staticImagePreview && directShown) {
            // The frame is on the window under the view: only what goes over it.
            drawSubtitle(canvas);
            drawFinder(canvas);
            hud.draw(canvas);
            if (hud.needsFrame()) postInvalidateOnAnimation();
            return;
        }
        if (!staticImagePreview) {
            final Bitmap shown = showingPreview ? previewBitmap : bitmap;
            if (shown == null || shown.isRecycled()) return;
            final float[] f = finderGeometry;
            if (videoWidth > 0 && f != null && f.length >= 5 && f[0] != 0.0f
                    && shown.getWidth() == videoWidth && shown.getHeight() == videoHeight) {
                // A recording: the video frame in the viewfinder's frame, black around it.
                canvas.drawColor(0xff000000);
                canvas.drawBitmap(shown, null, new RectF(f[1], f[2], f[1] + f[3], f[2] + f[4]), paint);
            } else {
                canvas.drawBitmap(shown, null,
                        new android.graphics.Rect(0, 0, getWidth(), getHeight()), paint);
            }
            drawSubtitle(canvas);
            drawFinder(canvas);
            hud.draw(canvas);
            if (hud.needsFrame()) postInvalidateOnAnimation();
            return;
        }
        if (bitmap == null || bitmap.isRecycled()) return;

        final float[] at = NativeBridge.picturePlace(pictureView, getWidth(), getHeight(), bitmap.getWidth(), bitmap.getHeight());
        if (at == null) return;
        // Close up a picture's own pixels are what one looks for.
        canvas.drawBitmap(bitmap, null, new RectF(at[0], at[1], at[0] + at[2], at[1] + at[3]),
                at[2] >= 3.0f * bitmap.getWidth() ? pixelPaint : paint);
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        if (flyMode && sticks && !staticImagePreview) return onFlyTouch(event);
        final int phase;
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: phase = NativeBridge.TOUCH_DOWN; break;
            case MotionEvent.ACTION_MOVE: phase = NativeBridge.TOUCH_MOVE; break;
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP: phase = NativeBridge.TOUCH_UP; break;
            case MotionEvent.ACTION_CANCEL: phase = NativeBridge.TOUCH_CANCEL; break;
            default: return true;
        }
        final float[] fingers = new float[event.getPointerCount() * 3];
        for (int i = 0; i < event.getPointerCount(); ++i) {
            fingers[3 * i] = event.getPointerId(i);
            fingers[3 * i + 1] = event.getX(i);
            fingers[3 * i + 2] = event.getY(i);
        }
        final android.util.DisplayMetrics glass = getResources().getDisplayMetrics();
        if (staticImagePreview) {
            if (bitmap != null && !bitmap.isRecycled() && NativeBridge.pictureTouch(pictureView, phase,
                    event.getPointerId(event.getActionIndex()), fingers, event.getEventTime() / 1000.0, glass.density,
                    getWidth(), getHeight(), bitmap.getWidth(), bitmap.getHeight())) invalidate();
            return true;
        }
        fillTouchView();
        final float[] events = NativeBridge.touchSend(touch, session, phase, event.getPointerId(event.getActionIndex()), fingers,
                event.getEventTime() / 1000.0, getWidth(), getHeight(), glass.density, Math.max(1.0f, glass.xdpi) / 25.4f,
                gestures, (renderFlags & RENDER_ROOM) != 0, isUvLayoutVisible(), touchView);
        final boolean lifted = event.getActionMasked() == MotionEvent.ACTION_UP || phase == NativeBridge.TOUCH_CANCEL;
        onTouchEvents(events, lifted);
        removeCallbacks(touchTick);
        if (NativeBridge.touchBusy(touch)) postOnAnimation(touchTick);
        return true;
    }

    private void fillTouchView() {
        final float[] now = {yaw, pitch, zoom, panX, panY, roomYaw, dolly, follow ? 1.0f : 0.0f};
        System.arraycopy(now, 0, touchView, 0, now.length);
    }

    /** The view as the core left it, then what the fingers ask of the shell. */
    private void onTouchEvents(float[] events, boolean lifted) {
        yaw = touchView[0];
        pitch = touchView[1];
        zoom = touchView[2];
        panX = touchView[3];
        panY = touchView[4];
        roomYaw = touchView[5];
        dolly = touchView[6];
        follow = touchView[7] != 0.0f;
        if (events == null) return;
        // The lines belong to these events: read before an answer starts others.
        final String[] lines = new String[events.length / NativeBridge.TOUCH_EVENT];
        for (int i = 0; i < lines.length; ++i) {
            final int act = (int) events[i * NativeBridge.TOUCH_EVENT];
            if (act == NativeBridge.ACT_SAY || act == NativeBridge.ACT_FOLLOW) lines[i] = NativeBridge.touchLine(touch, i);
        }
        boolean moved = false;
        for (int i = 0; i < lines.length; ++i) {
            final int e = i * NativeBridge.TOUCH_EVENT;
            final float x = events[e + 1], y = events[e + 2], value = events[e + 5];
            switch ((int) events[e]) {
                case NativeBridge.ACT_MOVED: moved = true; break;
                case NativeBridge.ACT_TAP: onTap(x, y); break;
                case NativeBridge.ACT_DOUBLE_TAP: onDoubleTap(x, y, value != 0.0f); break;
                case NativeBridge.ACT_HOLD: onHold(x, y, value != 0.0f); break;
                case NativeBridge.ACT_SCRUB:
                    NativeBridge.playbackSeek(clock, scrubFrame + value);
                    scrubFrame = motionFrame();
                    requestFrame(scrubFrame);
                    break;
                case NativeBridge.ACT_SCRUB_END:
                    if (scrubWasPlaying) resumeMotionAt(scrubFrame);
                    notice("Frame " + Math.round(scrubFrame));
                    break;
                case NativeBridge.ACT_STEP_MOTION:
                    if (gestureListener != null) gestureListener.onStepMotion((int) value);
                    break;
                case NativeBridge.ACT_STEP_VARIANT:
                    if (gestureListener != null) gestureListener.onStepVariant((int) value);
                    break;
                case NativeBridge.ACT_TOGGLE_BARS:
                    if (gestureListener != null) gestureListener.onToggleUi();
                    break;
                case NativeBridge.ACT_TAKE_PICTURE:
                    if (gestureListener != null) gestureListener.onTakePicture();
                    break;
                case NativeBridge.ACT_STEP_EXPOSURE:
                    if (gestureListener != null) gestureListener.onCameraStep("exposure_compensation", (int) value);
                    break;
                case NativeBridge.ACT_LEVEL:
                    if (gestureListener != null) gestureListener.onCameraLevel();
                    break;
                case NativeBridge.ACT_CAMERA_TAKEN:
                    if (gestureListener != null) post(gestureListener::onCameraTaken);
                    break;
                case NativeBridge.ACT_FOLLOW:
                    moved = true;
                    notice(lines[i]);
                    break;
                case NativeBridge.ACT_SAY: notice(lines[i]); break;
                case NativeBridge.ACT_SHOW_ZOOM: hud.showZoom(value, x, y, getWidth(), getHeight()); break;
                case NativeBridge.ACT_SHOW_DOLLY:
                    hud.showDolly(value, events[e + 6] != 0.0f, dolly, x, y, events[e + 3], events[e + 4], getWidth(), getHeight());
                    break;
                case NativeBridge.ACT_SHOW_TURN: hud.showTurn(value, x, y, getWidth(), getHeight()); break;
                case NativeBridge.ACT_FADE_READOUT: hud.release(); break;
                case NativeBridge.ACT_DROP_READOUT: hud.reset(); break;
                default: break;
            }
        }
        invalidate();
        if (moved) renderThrottled(lifted);
    }

    /** A tap on the model stops and starts its motion. */
    private void onTap(float x, float y) {
        if (!enabled(G_TAP_PAUSE) || session == 0 || isUvLayoutVisible() || !NativeBridge.hasMotion(session)
                || !pick(x, y, false).startsWith("model")) return;
        if (isMotionPlaying()) {
            pauseMotion();
            notice("\u23f8 Paused");
        } else {
            resumeMotion();
            notice("\u25b6 Playing");
        }
    }

    private void onDoubleTap(float x, float y, boolean camera) {
        if (camera) {  // camera mode: focus there
            final float sx = (float) renderWidth() / Math.max(1, getWidth());
            final float sy = (float) renderHeight() / Math.max(1, getHeight());
            notice(NativeBridge.cameraFocusAt(session, renderWidth(), renderHeight(), yaw, pitch, zoom,
                    renderFlags | settingsFlags, panX, panY, roomYaw, follow, dolly, x * sx, y * sy));
            performHapticFeedback(android.view.HapticFeedbackConstants.CONTEXT_CLICK);
            renderNow();
            return;
        }
        final String hit = (renderFlags & RENDER_ROOM) != 0 ? pick(x, y, true) : "";
        if (hit.startsWith("placed")) {
            notice("Model placed here");
            renderNow();
        } else {
            resetView();
            notice("View reset");
        }
    }

    private void onHold(float x, float y, boolean camera) {
        if (camera) {  // camera mode: lock the focus where it is, or let it go
            notice(NativeBridge.cameraFocusLock());
            performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
            renderNow();
            return;
        }
        // The core decides what the press means (a stage-config marker, then
        // the joint, then scrubbing) and writes the line.
        final ActionOutcome outcome = hold(x, y);
        if (outcome == null) return;
        if (outcome.step == ActionOutcome.STEP_START_SCRUB) {
            scrubWasPlaying = isMotionPlaying();
            pauseMotion();
            scrubFrame = motionFrame();
            NativeBridge.touchScrub(touch);
        }
        if (outcome.step == ActionOutcome.STEP_NONE && outcome.message.isEmpty()) return;
        performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
        if (outcome.step == ActionOutcome.STEP_SHOW_MARKER_CARD) {
            if (!staticImagePreview) renderNow();
            if (gestureListener != null) gestureListener.onActionOutcome(outcome);
        } else if (!outcome.message.isEmpty()) {
            notice(outcome.message);
        }
    }

    /** The camera's yaw now (the walk goes the way it faces). */
    public float viewYaw() {
        return yaw;
    }

    /** The gyroscope's turn of the camera (radians). */
    public void turnBy(float dYaw, float dPitch) {
        if (session == 0 || staticImagePreview) return;
        if (dYaw != 0.0f || dPitch != 0.0f) {
            claimCamera();
            yaw += dYaw;
            pitch = Math.max(-1.55f, Math.min(1.55f, pitch + dPitch));
        }
        renderThrottled(false);
    }
}
