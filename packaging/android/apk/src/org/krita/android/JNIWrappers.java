 /*
  * This file is part of the KDE project
  * SPDX-FileCopyrightText: 2019 Sharaf Zaman <sharafzaz121@gmail.com>
  *
  * SPDX-License-Identifier: GPL-2.0-or-later
  */

package org.krita.android;

class JNIWrappers {
    public static native void saveState();
    public static native boolean hasMainWindowLoaded();
    public static native void openFileFromIntent(String uri);
    public static native void setPrimaryScreenScale(double scale);
    public static native void savePrimaryScreenScale(boolean save);
    public static native void onSplashDialogDismissed();
    public static native void onScalingDialogShown();
    public static native void onScalingDialogDismissed();
    public static native void setPredictionAvailable(boolean available);
    public static native void pushPredictedPoints(long keyMs, int[] dxPx, int[] dyPx, float[] dtMs);
    public static native void recordStylusEventTime(long eventTimeMs, long eventTimeNanos, int historySize);
    public static native void recordDispatchedEvent(long eventTimeNanos);
    public static native void recordUiStall(long gapNanos);
    public static native boolean latencyProbeEnabled();
    public static native boolean strokePredictionEnabled();
    public static native boolean androidUnbufferedInputEnabled();
    public static native void quickShapeContact(int serial, int phase, int id, float x, float y,
            float majorAxis, long timeMs);
}
