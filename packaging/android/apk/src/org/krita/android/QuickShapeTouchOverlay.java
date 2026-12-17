/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

package org.krita.android;

import android.app.Activity;
import android.graphics.PixelFormat;
import android.os.IBinder;
import android.util.Log;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;

/**
 * Transparent window that receives fingers while the stylus edits an ellipse.
 *
 * Android drops the touches of the window that the stylus is using, so a tap
 * only reaches the app through another window. Finger contacts go to
 * JNIWrappers.quickShapeContact. All methods run on the Android UI thread.
 */
final class QuickShapeTouchOverlay extends View {

    private static final String TAG = "krita.TouchOverlay";
    // Values of KisTouchContact::Phase.
    private static final int PRESS = 0;
    private static final int MOVE = 1;
    private static final int RELEASE = 2;
    private static final int CANCEL = 3;
    // The system keeps routing new touches here until it has applied the
    // change of hide(), so the window stays alive a little longer and passes a
    // stylus that lands in between on to the canvas.
    private static final long REMOVE_DELAY_MS = 200;

    private final Activity mActivity;
    private final float mDensity;
    private final Runnable mRemove = this::remove;
    private WindowManager.LayoutParams mParams = null;
    private int mSerial = 0;
    private boolean mAdded = false;
    private boolean mForwardingStylus = false;

    QuickShapeTouchOverlay(Activity activity) {
        super(activity);
        mActivity = activity;
        mDensity = activity.getResources().getDisplayMetrics().density;
    }

    void show(int serial) {
        if (mForwardingStylus) {
            // The stylus stream belongs to this window, so removing it would
            // cut the stroke. Fingers reach the canvas window meanwhile.
            return;
        }
        remove();
        final IBinder token = mActivity.getWindow().getDecorView().getWindowToken();
        if (token == null) {
            return;
        }
        mParams = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                PixelFormat.TRANSPARENT);
        mParams.token = token;
        mParams.setTitle("QuickShapeTouchOverlay");
        try {
            mActivity.getWindowManager().addView(this, mParams);
            mAdded = true;
            mSerial = serial;
        } catch (RuntimeException error) {
            // The shape stays editable with the stylus without this window.
            Log.w(TAG, "Unable to show the touch overlay", error);
        }
    }

    void hide() {
        if (!mAdded || (mParams.flags & WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE) != 0) {
            return;
        }
        mParams.flags |= WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
        mActivity.getWindowManager().updateViewLayout(this, mParams);
        postDelayed(mRemove, REMOVE_DELAY_MS);
    }

    void remove() {
        removeCallbacks(mRemove);
        if (mAdded) {
            mAdded = false;
            mForwardingStylus = false;
            mActivity.getWindowManager().removeViewImmediate(this);
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        final int tool = event.getToolType(0);
        if (tool == MotionEvent.TOOL_TYPE_STYLUS || tool == MotionEvent.TOOL_TYPE_ERASER) {
            forwardStylus(event);
        } else {
            reportFingers(event);
        }
        return true;
    }

    private void forwardStylus(MotionEvent event) {
        final int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            mForwardingStylus = true;
            removeCallbacks(mRemove);
        }
        final int[] here = new int[2];
        final int[] there = new int[2];
        getLocationOnScreen(here);
        mActivity.getWindow().getDecorView().getLocationOnScreen(there);
        final MotionEvent copy = MotionEvent.obtain(event);
        copy.offsetLocation(here[0] - there[0], here[1] - there[1]);
        mActivity.dispatchTouchEvent(copy);
        copy.recycle();
        if (mForwardingStylus
                && (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL)) {
            mForwardingStylus = false;
            post(mRemove);
        }
    }

    private void reportFingers(MotionEvent event) {
        final int action = event.getActionMasked();
        final int changed = event.getActionIndex();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                report(event, changed, PRESS);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                final boolean canceled = (event.getFlags() & MotionEvent.FLAG_CANCELED) != 0;
                report(event, changed, canceled ? CANCEL : RELEASE);
                break;
            case MotionEvent.ACTION_MOVE:
            case MotionEvent.ACTION_CANCEL:
                for (int i = 0; i < event.getPointerCount(); ++i) {
                    report(event, i, action == MotionEvent.ACTION_MOVE ? MOVE : CANCEL);
                }
                break;
            default:
                break;
        }
    }

    private void report(MotionEvent event, int index, int phase) {
        JNIWrappers.quickShapeContact(mSerial, phase, event.getPointerId(index),
                event.getX(index) / mDensity, event.getY(index) / mDensity,
                event.getTouchMajor(index) / mDensity, event.getEventTime());
    }
}
