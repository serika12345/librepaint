package io.github.serika12345.librepaint.reference;

import android.app.Activity;
import android.content.Context;
import android.hardware.input.InputManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Choreographer;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;

import java.io.File;
import java.lang.reflect.Method;

/**
 * Small GLES reference app for the Android pen display latency experiment.
 *
 * One activity selects one of five presentation modes with the intent extra
 * "mode": swap-immediate, swap-earliest, swap-deadline,
 * swap-deadline-replace, front-buffer and swap-predicted.
 * The app draws a white background, a black 21 px square at the pen position
 * and a black 20 px line while the pen touches, the same shapes as the
 * desktop wayland_reference_app.c. The native renderer records the probe
 * marks that scripts/perf/android-predict/analyze_latency.py reads.
 */
public final class ReferenceActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "reference";

    static {
        System.loadLibrary("reference");
    }

    private SurfaceView surfaceView;
    private String mode = "swap-immediate";
    private String logPath;
    private boolean checkOnly;
    private boolean surfaceReady;
    private boolean renderScheduled;
    private boolean pendingRelease;
    private boolean touching;
    private boolean predictionChecked;
    private int deadlinePolls;
    private float lastX = -1.0f;
    private float lastY = -1.0f;

    private Object predictor;
    private Method predictMethod;
    private Method recordMethod;
    private Method availableMethod;
    private boolean predictByTime;

    private final Handler handler = new Handler(Looper.getMainLooper());

    private final Runnable pollRunnable = new Runnable() {
        @Override
        public void run() {
            if (nativePollFrames() > 0) {
                handler.postDelayed(this, 4);
            }
        }
    };

    // The deadline render runs on the native render thread after its wait, so
    // keep polling frame timestamps for a bounded window after every request.
    private final Runnable deadlinePollRunnable = new Runnable() {
        @Override
        public void run() {
            nativePollFrames();
            if (deadlinePolls > 0) {
                --deadlinePolls;
                handler.postDelayed(this, 4);
            }
        }
    };

    // Front-buffer drawing has no swap queue of its own, so record the vsync
    // that follows the finished GPU work. The analyzer pairs it with the
    // draw completion as the lower bound of the display time.
    private final Choreographer.FrameCallback vsyncCallback = new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long frameTimeNanos) {
            nativeRecordVsync(frameTimeNanos);
            if (surfaceReady && "front-buffer".equals(mode)) {
                Choreographer.getInstance().postFrameCallback(this);
            }
        }
    };

    private final Choreographer.FrameCallback frameCallback = new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long frameTimeNanos) {
            renderScheduled = false;
            if (!surfaceReady) {
                return;
            }
            long frameId = nativeRender();
            schedulePoll(frameId);
            finishRelease();
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        // The probe log lives under the app's external files directory. Create
        // it from the app so the directory has the app's uid; a directory made
        // by the adb shell is owned by the shell and the app cannot write it.
        File external = getExternalFilesDir(null);
        if (external != null) {
            external.mkdirs();
        }

        if (getIntent() != null) {
            String requested = getIntent().getStringExtra("mode");
            if (requested != null && requested.length() > 0) {
                mode = requested;
            }
            logPath = getIntent().getStringExtra("LIBREPAINT_LATENCY_LOG");
            checkOnly = getIntent().getBooleanExtra("check_only", false);
        }

        surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        surfaceView.setFocusable(true);
        surfaceView.setFocusableInTouchMode(true);
        surfaceView.setOnTouchListener(new View.OnTouchListener() {
            @Override
            public boolean onTouch(View view, MotionEvent event) {
                return handleTouch(event);
            }
        });
        surfaceView.setOnHoverListener(new View.OnHoverListener() {
            @Override
            public boolean onHover(View view, MotionEvent event) {
                return handleHover(event);
            }
        });
        setContentView(surfaceView);
        surfaceView.requestFocus();
        hideSystemBars();

        Log.i(TAG, "reference mode=" + mode + " log=" + logPath);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideSystemBars();
        }
    }

    private void hideSystemBars() {
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        Surface surface = holder.getSurface();
        int width = surfaceView.getWidth();
        int height = surfaceView.getHeight();
        boolean created = nativeCreate(surface, mode, logPath, width, height);
        if (!created) {
            Log.i(TAG, "reference create failed mode=" + mode);
            return;
        }
        surfaceReady = true;
        int status = nativeModeStatus();
        Log.i(TAG, "reference mode=" + mode + " supported=" + status);
        if (checkOnly) {
            Log.i(TAG, "reference check mode=" + mode + " supported=" + status);
            finish();
            return;
        }
        if (status == 0) {
            Log.i(TAG, "reference unavailable: " + mode);
            finish();
            return;
        }
        if ("swap-predicted".equals(mode)) {
            initPredictor();
        }
        if (isDeadlineMode()) {
            requestDeadlineRender();
        } else {
            long frameId = nativeRender();
            schedulePoll(frameId);
        }
        if ("front-buffer".equals(mode)) {
            Choreographer.getInstance().postFrameCallback(vsyncCallback);
        }
        Log.i(TAG, "reference ready");
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (!surfaceReady) {
            return;
        }
        nativeResize(width, height);
        if (isDeadlineMode()) {
            requestDeadlineRender();
        } else {
            long frameId = nativeRender();
            schedulePoll(frameId);
        }
        Log.i(TAG, "reference ready");
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        surfaceReady = false;
        handler.removeCallbacks(pollRunnable);
        handler.removeCallbacks(deadlinePollRunnable);
        Choreographer.getInstance().removeFrameCallback(vsyncCallback);
        nativeDestroy();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (predictor instanceof AutoCloseable) {
            try {
                ((AutoCloseable) predictor).close();
            } catch (Exception ignored) {
                // The predictor holds no state that must survive the activity.
            }
        }
    }

    private boolean isStylus(MotionEvent event) {
        int source = event.getSource();
        return (source & InputDevice.SOURCE_STYLUS) == InputDevice.SOURCE_STYLUS
                || (source & InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN
                || event.getToolType(0) == MotionEvent.TOOL_TYPE_STYLUS;
    }

    private boolean handleTouch(MotionEvent event) {
        if (!surfaceReady || !isStylus(event)) {
            return false;
        }
        int action = event.getActionMasked();
        if ("swap-predicted".equals(mode)) {
            recordPrediction(event);
        }
        if (action == MotionEvent.ACTION_DOWN) {
            surfaceView.requestUnbufferedDispatch(event);
            touching = true;
            lastX = event.getX();
            lastY = event.getY();
            nativeBeginStroke(lastX, lastY, event.getEventTimeNanos());
            requestRender();
            return true;
        }
        if (action == MotionEvent.ACTION_MOVE && touching) {
            for (int index = 0; index < event.getHistorySize(); ++index) {
                float x = event.getHistoricalX(index);
                float y = event.getHistoricalY(index);
                lastX = x;
                lastY = y;
                nativeAddPoint(x, y, event.getHistoricalEventTimeNanos(index));
            }
            lastX = event.getX();
            lastY = event.getY();
            nativeAddPoint(lastX, lastY, event.getEventTimeNanos());
            if ("swap-predicted".equals(mode)) {
                applyPrediction(event);
            }
            requestRender();
            return true;
        }
        if (action == MotionEvent.ACTION_UP && touching) {
            for (int index = 0; index < event.getHistorySize(); ++index) {
                float x = event.getHistoricalX(index);
                float y = event.getHistoricalY(index);
                lastX = x;
                lastY = y;
                nativeAddPoint(x, y, event.getHistoricalEventTimeNanos(index));
            }
            lastX = event.getX();
            lastY = event.getY();
            nativeAddPoint(lastX, lastY, event.getEventTimeNanos());
            if ("swap-predicted".equals(mode)) {
                applyPrediction(event);
            }
            pendingRelease = true;
            touching = false;
            requestRender();
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL && touching) {
            nativeEndStroke();
            pendingRelease = false;
            touching = false;
            requestRender();
            return true;
        }
        return false;
    }

    private boolean handleHover(MotionEvent event) {
        if (!surfaceReady || !isStylus(event)) {
            return false;
        }
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_HOVER_ENTER
                || action == MotionEvent.ACTION_HOVER_MOVE) {
            lastX = event.getX();
            lastY = event.getY();
            nativeHover(lastX, lastY, event.getEventTimeNanos());
            requestRender();
            return true;
        }
        if (action == MotionEvent.ACTION_HOVER_EXIT) {
            nativeHoverExit();
            requestRender();
            return true;
        }
        return false;
    }

    private void requestRender() {
        if (!surfaceReady) {
            return;
        }
        if ("swap-earliest".equals(mode)) {
            if (!renderScheduled) {
                renderScheduled = true;
                Choreographer.getInstance().postFrameCallback(frameCallback);
            }
            return;
        }
        if (isDeadlineMode()) {
            if (pendingRelease) {
                pendingRelease = false;
                nativeRequestEndStrokeAfterRender();
            }
            requestDeadlineRender();
            return;
        }
        long frameId = nativeRender();
        schedulePoll(frameId);
        finishRelease();
    }

    private boolean isDeadlineMode() {
        return "swap-deadline".equals(mode)
                || "swap-deadline-replace".equals(mode);
    }

    private void requestDeadlineRender() {
        if (!surfaceReady) {
            return;
        }
        nativeRequestDeadlineRender();
        deadlinePolls = 24;
        handler.removeCallbacks(deadlinePollRunnable);
        handler.postDelayed(deadlinePollRunnable, 4);
    }

    private void finishRelease() {
        if (pendingRelease) {
            pendingRelease = false;
            nativeEndStroke();
        }
    }

    private void schedulePoll(long frameId) {
        if (frameId != 0) {
            handler.removeCallbacks(pollRunnable);
            handler.postDelayed(pollRunnable, 4);
        }
    }

    private void initPredictor() {
        if (Build.VERSION.SDK_INT < 34) {
            Log.i(TAG, "reference unavailable: swap-predicted api=" + Build.VERSION.SDK_INT);
            return;
        }
        try {
            Class<?> cls = Class.forName("android.view.MotionPredictor");
            predictor = cls.getConstructor(Context.class).newInstance(this);
            try {
                predictMethod = cls.getMethod("predict", long.class);
                recordMethod = cls.getMethod("record", MotionEvent.class);
                predictByTime = true;
            } catch (NoSuchMethodException ignored) {
                predictMethod = cls.getMethod("predict", MotionEvent.class);
                recordMethod = null;
                predictByTime = false;
            }
            availableMethod = cls.getMethod("isPredictionAvailable", int.class, int.class);
        } catch (Throwable error) {
            predictor = null;
            Log.i(TAG, "reference unavailable: swap-predicted " + error);
            return;
        }
        int deviceId = findStylusDevice();
        if (deviceId >= 0 && availableMethod != null) {
            try {
                Object available = availableMethod.invoke(
                        predictor, deviceId, MotionEvent.TOOL_TYPE_STYLUS);
                Log.i(TAG, "reference prediction device=" + deviceId
                        + " available=" + available);
            } catch (Throwable error) {
                Log.i(TAG, "reference prediction check failed " + error);
            }
        }
    }

    private int findStylusDevice() {
        InputManager manager = (InputManager) getSystemService(Context.INPUT_SERVICE);
        if (manager == null) {
            return -1;
        }
        for (int id : manager.getInputDeviceIds()) {
            InputDevice device = manager.getInputDevice(id);
            if (device == null) {
                continue;
            }
            int sources = device.getSources();
            if ((sources & InputDevice.SOURCE_STYLUS) == InputDevice.SOURCE_STYLUS) {
                return id;
            }
        }
        return -1;
    }

    private void recordPrediction(MotionEvent event) {
        if (predictor == null || recordMethod == null) {
            return;
        }
        try {
            recordMethod.invoke(predictor, event);
        } catch (Throwable ignored) {
            // A prediction is an addition; the measured stroke is already drawn.
        }
    }

    private void applyPrediction(MotionEvent event) {
        if (predictor == null || predictMethod == null) {
            return;
        }
        if (!predictionChecked && availableMethod != null) {
            predictionChecked = true;
            try {
                Object available = availableMethod.invoke(
                        predictor, event.getDeviceId(), event.getToolType(0));
                if (!Boolean.TRUE.equals(available)) {
                    Log.i(TAG, "reference unavailable: swap-predicted");
                    predictor = null;
                    predictMethod = null;
                    return;
                }
            } catch (Throwable error) {
                predictor = null;
                predictMethod = null;
                return;
            }
        }
        try {
            Object predicted;
            if (predictByTime) {
                long predictionTimeNanos = System.nanoTime() + 8000000L;
                predicted = predictMethod.invoke(predictor, predictionTimeNanos);
            } else {
                predicted = predictMethod.invoke(predictor, event);
            }
            if (predicted == null) {
                nativeSetPredicted(new float[0], new float[0], 0);
                return;
            }
            MotionEvent predictedEvent = (MotionEvent) predicted;
            int count = predictedEvent.getHistorySize() + 1;
            float[] xs = new float[count];
            float[] ys = new float[count];
            for (int index = 0; index < predictedEvent.getHistorySize(); ++index) {
                xs[index] = predictedEvent.getHistoricalX(index);
                ys[index] = predictedEvent.getHistoricalY(index);
            }
            xs[count - 1] = predictedEvent.getX();
            ys[count - 1] = predictedEvent.getY();
            nativeSetPredicted(xs, ys, count);
            predictedEvent.recycle();
        } catch (Throwable error) {
            nativeSetPredicted(new float[0], new float[0], 0);
        }
    }

    private native boolean nativeCreate(Surface surface, String mode, String logPath,
                                        int width, int height);

    private native void nativeResize(int width, int height);

    private native void nativeDestroy();

    private native int nativeModeStatus();

    private native void nativeBeginStroke(float x, float y, long eventTimeNanos);

    private native void nativeAddPoint(float x, float y, long eventTimeNanos);

    private native void nativeHover(float x, float y, long eventTimeNanos);

    private native void nativeHoverExit();

    private native void nativeEndStroke();

    private native void nativeSetPredicted(float[] xs, float[] ys, int count);

    private native long nativeRender();

    private native int nativePollFrames();

    private native void nativeRequestDeadlineRender();

    private native void nativeRecordVsync(long frameTimeNanos);

    private native void nativeRequestEndStrokeAfterRender();
}
