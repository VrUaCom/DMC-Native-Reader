package com.dmcrengine.nativeviewer;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;

/**
 * This phone or tablet as the camera in the hand of another device's scene
 * (spider/phone_camera.h): the picture drawn over there over the whole screen,
 * the core's buttons under it, the fingers handed to the core. No file is open here.
 */
final class HandCameraView extends FrameLayout {
    interface Listener {
        /** A photo taken over there, a JPEG to save. */
        void onPhoto(byte[] jpeg);
        /** The session's window: in the hand or by fingers, the end. */
        void onMenu();
    }

    private final Listener listener;
    private final LinearLayout tools;
    private final Picture picture;
    private String toolsDrawn = "";
    private boolean running;

    // Pictures are decoded off the UI thread into three bitmaps in turn: one on
    // the screen, one that may still be on its way there, one to write.
    private HandlerThread thread;
    private Handler worker;
    private final Bitmap[] ring = new Bitmap[3];
    private int next;
    private final long[] number = {0L};

    HandCameraView(Activity activity, Listener listener) {
        super(activity);
        this.listener = listener;
        setBackgroundColor(Color.BLACK);
        setClickable(true);
        setKeepScreenOn(true);
        picture = new Picture(activity);
        picture.setContentDescription("The other device's picture");
        addView(picture, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
        tools = new LinearLayout(activity);
        tools.setGravity(Gravity.CENTER);
        addView(tools, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));
        setFitsSystemWindows(true);
    }

    void start() {
        if (running) return;
        running = true;
        thread = new HandlerThread("hand-camera");
        thread.start();
        worker = new Handler(thread.getLooper());
        worker.post(this::take);
        refreshTools.run();
    }

    void stop() {
        running = false;
        removeCallbacks(refreshTools);
        if (thread != null) thread.quitSafely();
        thread = null;
        worker = null;
    }

    private void take() {
        final Handler mine = worker;
        if (!running || mine == null) return;
        final byte[] photo = NativeBridge.phonePhoto();
        if (photo != null) post(() -> listener.onPhoto(photo));
        final byte[] jpeg = NativeBridge.phonePicture(number);
        if (jpeg != null) {
            final Bitmap fresh = decode(jpeg);
            if (fresh != null) {
                ring[next] = fresh;
                next = (next + 1) % ring.length;
                post(() -> {
                    picture.shown = fresh;
                    picture.invalidate();
                });
            }
        }
        mine.postDelayed(this::take, 4L);
    }

    private Bitmap decode(byte[] jpeg) {
        final BitmapFactory.Options options = new BitmapFactory.Options();
        options.inMutable = true;
        options.inBitmap = ring[next];
        try {
            return BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, options);
        } catch (IllegalArgumentException anotherSize) {
            options.inBitmap = null;
            return BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, options);
        }
    }

    private final Runnable refreshTools = new Runnable() {
        @Override public void run() {
            if (!running) return;
            final NativeMenu menu = NativeBridge.phoneTools();
            if (menu != null && !toolsDrawn.equals(java.util.Arrays.toString(menu.labels) + java.util.Arrays.toString(menu.icons))) {
                toolsDrawn = java.util.Arrays.toString(menu.labels) + java.util.Arrays.toString(menu.icons);
                tools.removeAllViews();
                for (int i = 0; i < menu.ids.length; ++i) {
                    final int id = menu.ids[i];
                    addTool(menu.icons[i], menu.labels[i], () -> {
                        NativeBridge.phoneTool(id);
                        removeCallbacks(this);
                        postDelayed(this, 60L);
                    });
                }
                addTool("\u22ee", "The session: in my hand, fingers, end", listener::onMenu);
            }
            removeCallbacks(this);
            postDelayed(this, 400L);
        }
    };

    private void addTool(String icon, String label, Runnable action) {
        final Button button = new Button(getContext());
        button.setText(icon);
        button.setAllCaps(false);
        button.setTextSize(18f);
        button.setMinWidth(0);
        button.setMinimumWidth(0);
        button.setPadding(0, 0, 0, 0);
        button.setContentDescription(label);
        button.setOnClickListener(v -> action.run());
        // Nine buttons share the width of the narrowest phone.
        final float dp = getResources().getDisplayMetrics().density;
        final LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(0, Math.round(52f * dp), 1f);
        tools.addView(button, place);
    }

    private static final class Picture extends View {
        Bitmap shown;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        private final RectF place = new RectF();

        Picture(Activity activity) {
            super(activity);
        }

        @Override protected void onDraw(Canvas canvas) {
            if (shown == null || shown.isRecycled()) return;
            final float scale = Math.min((float) getWidth() / shown.getWidth(), (float) getHeight() / shown.getHeight());
            final float width = shown.getWidth() * scale, height = shown.getHeight() * scale;
            place.set((getWidth() - width) / 2f, (getHeight() - height) / 2f, (getWidth() + width) / 2f, (getHeight() + height) / 2f);
            canvas.drawBitmap(shown, null, place, paint);
        }

        @Override public boolean onTouchEvent(MotionEvent event) {
            final int action = event.getActionMasked();
            final boolean over = action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL;
            final int lifted = action == MotionEvent.ACTION_POINTER_UP ? event.getActionIndex() : -1;
            final int count = over ? 0 : event.getPointerCount() - (lifted >= 0 ? 1 : 0);
            final float[] fingers = new float[count * 3];
            for (int i = 0, at = 0; i < event.getPointerCount() && at < fingers.length; ++i) {
                if (i == lifted) continue;
                fingers[at++] = event.getPointerId(i);
                fingers[at++] = event.getX(i);
                fingers[at++] = event.getY(i);
            }
            NativeBridge.phoneTouch(fingers, getWidth(), getHeight());
            return true;
        }
    }
}
