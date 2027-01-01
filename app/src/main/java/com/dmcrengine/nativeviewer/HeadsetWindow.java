package com.dmcrengine.nativeviewer;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.view.GestureDetector;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

/**
 * The whole glass for a headset: the core (spider/headset.h) draws both eyes onto this window's
 * surface, one frame after another; the rotation sensor is the head, ARCore the steps, a touch
 * the headset's button. Nothing of it is decided here.
 */
final class HeadsetWindow extends Dialog {
    interface Listener {
        void onPlayOrPause();
        void onNextMotion();
        /** The window is gone; why, or null when the user left. */
        void onLeft(String why);
    }

    private static final int SENSOR_US = 5000;       // 200 a second, the most without a permission
    private static final int REFUSED_FRAMES = 30;

    private final Activity activity;
    private final DmcRenderView view;
    private final Listener listener;
    private final boolean walks;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ArWalker walker;
    private HandlerThread sensorThread;
    private Thread drawing;
    private volatile boolean drawn;
    private volatile int width, height, turned;
    private volatile float perMmX, perMmY;
    private String why;
    private boolean over;

    HeadsetWindow(Activity activity, DmcRenderView view, boolean walks, Listener listener) {
        super(activity, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        this.activity = activity;
        this.view = view;
        this.walks = walks;
        this.listener = listener;
        walker = new ArWalker(activity, new ArWalker.Listener() {
            @Override public void onStep(float forward, float right, float up) {
                NativeBridge.headsetWalk(forward, right, up);
            }

            @Override public void onTrackingState(String text) { }  // nothing to read it on between the lenses
        });
    }

    private final SensorEventListener head = new SensorEventListener() {
        private final PhoneTurn turn = new PhoneTurn();

        @Override public void onSensorChanged(SensorEvent event) {
            turn.read(event.values, turned);
            // Until the screen lies across the head is not in place.
            if (width > height) NativeBridge.headsetTurn(turn.heading, turn.elevation, turn.roll);
        }

        @Override public void onAccuracyChanged(Sensor sensor, int accuracy) { }
    };

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        final Window window = getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.BLACK));
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_FULLSCREEN
                    | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS);
            if (Build.VERSION.SDK_INT >= 28) {
                final WindowManager.LayoutParams place = window.getAttributes();
                place.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
                        ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                        : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
                window.setAttributes(place);
            }
        }
        final SurfaceView glass = new SurfaceView(activity);
        glass.setContentDescription("The scene for a headset");
        glass.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder holder) { }

            @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
                stopDrawing();
                final DisplayMetrics metrics = new DisplayMetrics();
                activity.getWindowManager().getDefaultDisplay().getRealMetrics(metrics);
                turned = activity.getWindowManager().getDefaultDisplay().getRotation();
                perMmX = metrics.xdpi / 25.4f;
                perMmY = metrics.ydpi / 25.4f;
                width = w;
                height = h;
                // The phone is still on its way to lie across.
                if (w <= h) return;
                NativeBridge.setPresentSurface(holder.getSurface());
                startDrawing();
            }

            @Override public void surfaceDestroyed(SurfaceHolder holder) {
                stopDrawing();
                if (!over) NativeBridge.setPresentSurface(null);
            }
        });
        final GestureDetector button = new GestureDetector(activity, new GestureDetector.SimpleOnGestureListener() {
            @Override public boolean onDown(MotionEvent event) { return true; }

            @Override public boolean onSingleTapConfirmed(MotionEvent event) {
                return pressed(NativeBridge.HEADSET_TAP_ONCE);
            }

            @Override public boolean onDoubleTap(MotionEvent event) {
                return pressed(NativeBridge.HEADSET_TAP_TWICE);
            }

            @Override public void onLongPress(MotionEvent event) {
                pressed(NativeBridge.HEADSET_TAP_HELD);
            }
        });
        glass.setOnTouchListener((v, event) -> button.onTouchEvent(event));
        setContentView(glass);
        hideBars();
    }

    private boolean pressed(int kind) {
        switch (NativeBridge.headsetTap(kind)) {
            case NativeBridge.HEADSET_PLAY: listener.onPlayOrPause(); break;
            case NativeBridge.HEADSET_NEXT_MOTION: listener.onNextMotion(); break;
            default: break;
        }
        return true;
    }

    @SuppressWarnings("deprecation")
    private void hideBars() {
        final Window window = getWindow();
        if (window == null) return;
        window.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) hideBars();
    }

    @Override protected void onStart() {
        super.onStart();
        final SensorManager sensors = (SensorManager) activity.getSystemService(Activity.SENSOR_SERVICE);
        Sensor sensor = sensors == null ? null : sensors.getDefaultSensor(Sensor.TYPE_GAME_ROTATION_VECTOR);
        if (sensor == null && sensors != null) sensor = sensors.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR);
        if (sensor == null) {
            leave("This phone has no gyroscope: a headset cannot follow the head");
            return;
        }
        // On a thread of its own: the turn is read as the frame goes to the glass.
        sensorThread = new HandlerThread("headset-head");
        sensorThread.start();
        sensors.registerListener(head, sensor, SENSOR_US, new Handler(sensorThread.getLooper()));
        if (walks) walker.start(false);
    }

    @Override protected void onStop() {
        super.onStop();
        end();
    }

    private void leave(String reason) {
        why = reason;
        // Not from within show() or a surface's own call.
        main.post(this::dismiss);
    }

    private void end() {
        if (over) return;
        over = true;
        stopDrawing();
        final SensorManager sensors = (SensorManager) activity.getSystemService(Activity.SENSOR_SERVICE);
        if (sensors != null) sensors.unregisterListener(head);
        if (sensorThread != null) sensorThread.quitSafely();
        sensorThread = null;
        walker.close();
        listener.onLeft(why);
    }

    private void startDrawing() {
        if (over || drawing != null) return;
        drawn = true;
        drawing = new Thread(this::draw, "headset-draw");
        drawing.setPriority(Thread.MAX_PRIORITY);
        drawing.start();
    }

    private void stopDrawing() {
        drawn = false;
        final Thread old = drawing;
        drawing = null;
        if (old == null) return;
        try {
            old.join(2000L);
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
    }

    /** One frame after another; the window's own pace holds them back. */
    private void draw() {
        int refused = 0;
        while (drawn) {
            if (NativeBridge.headsetFrame(view.wornSession(), width, height, perMmX, perMmY, view.wornFlags(), view.takeWornMotion())) {
                refused = 0;
                // The session is let go for a moment: the buttons' work needs it, too.
                java.util.concurrent.locks.LockSupport.parkNanos(500_000L);
                continue;
            }
            if (++refused >= REFUSED_FRAMES) {
                main.post(() -> leave("The graphics chip of this phone did not show the headset's picture"));
                return;
            }
            try {
                Thread.sleep(16L);
            } catch (InterruptedException stop) {
                return;
            }
        }
    }
}
