package com.dmcrengine.nativeviewer;

import android.hardware.SensorManager;
import android.view.Surface;

/** A rotation sensor's reading as the camera's heading (to the right), elevation (up) and roll (clockwise), radians. */
final class PhoneTurn {
    float heading, elevation, roll;
    private final float[] rotation = new float[9];
    private final float[] screen = new float[9];

    /** `turned`: the screen's own rotation (Surface.ROTATION_*), which is taken out. */
    void read(float[] vector, int turned) {
        SensorManager.getRotationMatrixFromVector(rotation, vector);
        int x = SensorManager.AXIS_X;
        int y = SensorManager.AXIS_Y;
        switch (turned) {
            case Surface.ROTATION_90:
                x = SensorManager.AXIS_Y;
                y = SensorManager.AXIS_MINUS_X;
                break;
            case Surface.ROTATION_180:
                x = SensorManager.AXIS_MINUS_X;
                y = SensorManager.AXIS_MINUS_Y;
                break;
            case Surface.ROTATION_270:
                x = SensorManager.AXIS_MINUS_Y;
                y = SensorManager.AXIS_X;
                break;
            default:
                break;
        }
        SensorManager.remapCoordinateSystem(rotation, x, y, screen);
        // The screen's right, up and out of it, in the world (z is up).
        final float rightZ = screen[6], upZ = screen[7];
        final float forwardX = -screen[2], forwardY = -screen[5], forwardZ = -screen[8];
        heading = (float) Math.atan2(forwardX, forwardY);
        elevation = (float) Math.asin(Math.max(-1.0f, Math.min(1.0f, forwardZ)));
        roll = (float) Math.atan2(-rightZ, upZ);
    }
}
