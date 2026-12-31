/*
 * This file is part of the KDE project
 * SPDX-FileCopyrightText: 2019 Sharaf Zaman <sharafzaz121@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

package org.krita.android;

import android.annotation.SuppressLint;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.app.ApplicationExitInfo;
import android.app.ForegroundServiceStartNotAllowedException;
import android.app.ServiceStartNotAllowedException;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.MotionPredictor;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;

import androidx.annotation.RequiresApi;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import java.util.List;

import org.krita.R;
import org.libsdl.app.SDLAudioManager;
import org.qtproject.qt.android.bindings.QtActivity;

import java.util.function.Consumer;

public class MainActivity extends QtActivity {

    private static final String TAG = "krita.MainActivity";
    private static volatile MainActivity currentActivity = null;
    private static boolean applicationLoaded = false;
    private static String applicationLoadingText = "";
    private boolean haveLibsLoaded = false;
    private boolean serviceStarted = false;
    private boolean inFullScreen = false;
    private boolean stallLoopStarted = false;
    private static final long STALL_THRESHOLD_NANOS = 4_000_000L;
    private SplashDialog mSplashDialog = null;
    private OsPrediction mOsPrediction = null;
    private QuickShapeTouchOverlay mQuickShapeTouchOverlay = null;
    private boolean mStylusDown = false;
    private boolean mForwardedStylus = false;
    private int mLoggedPredictionAvailability = -1;
    private static final long predictionHorizonNanos = 16_700_000L;

    @Override
    public void onCreate(Bundle savedInstanceState) {
        // The Qt Android platform library can abort while creating a second
        // OpenGL-backed top-level surface if its accessibility bridge is
        // waiting for the Qt event loop. This upstream defect is tracked by
        // QTBUG-140490; QTBUG-140674 addressed only an earlier path. Keep this
        // workaround before QtActivity initializes the bridge. The R5
        // accessibility gate owns removal after the root fix ships in the
        // minimum Qt version and passes physical-device verification.
        try {
            Os.setenv("QT_ANDROID_DISABLE_ACCESSIBILITY", "1", true);
        } catch (ErrnoException error) {
            throw new IllegalStateException(
                    "Unable to apply the Qt Android accessibility workaround", error);
        }

        // The device check starts a debuggable APK with its environment
        // switches as LIBREPAINT_* intent extras. MainActivity is exported, so
        // it applies those extras to the process environment only when the
        // application is debuggable; a release build ignores them.
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
            copyLibrepaintEnvironment(getIntent());
        }

        // The native child-window canvas needs its own Android SurfaceView so
        // that the canvas presents as its own SurfaceFlinger layer instead of
        // through Qt's backing-store composition. Qt 6.12 selects a
        // TextureView for every window after the first top-level window, and a
        // TextureView surface does not present the app's direct EGL frames.
        // The child window canvas is the Android default; only
        // LIBREPAINT_CANVAS_CHILD_WINDOW=0 selects the QOpenGLWidget path.
        // TODO(perf): Remove this when Qt selects a SurfaceView for child
        // windows (see QAndroidPlatformWindow::initialize).
        if (!"0".equals(System.getenv("LIBREPAINT_CANVAS_CHILD_WINDOW"))) {
            try {
                Os.setenv("QT_ANDROID_SURFACE_CONTAINER_TYPE", "0", true);
            } catch (ErrnoException error) {
                throw new IllegalStateException(
                        "Unable to select the SurfaceView canvas container", error);
            }
        }

        currentActivity = this;

        // we have to do this before loading main()
        Intent i = getIntent();
        String uri = getUri(i);
        if (uri != null) {
            // this will be passed as a command line argument to main()
            i.putExtra("applicationArguments", uri);
        }

        SDLAudioManager.initialize();
        SDLAudioManager.setContext(this);
        SDLAudioManager.nativeSetupJNI();

        super.onCreate(savedInstanceState);
        // The prediction check pushes its document into the app-specific
        // external directory, which exists once this call has created it.
        getExternalFilesDir(null);
        Log.i(TAG, "TouchSlop: " + ViewConfiguration.get(this).getScaledTouchSlop());
        Log.i(TAG, "LibsLoaded");
        haveLibsLoaded = true;
    }

    private static void copyLibrepaintEnvironment(Intent intent) {
        if (intent == null) {
            return;
        }
        Bundle extras = intent.getExtras();
        if (extras == null) {
            return;
        }
        for (String name : extras.keySet()) {
            if (!name.startsWith("LIBREPAINT_")) {
                continue;
            }
            Object value = extras.get(name);
            if (!(value instanceof String)) {
                continue;
            }
            try {
                Os.setenv(name, (String) value, true);
            } catch (ErrnoException error) {
                Log.e(TAG, "Unable to set " + name + " from the intent", error);
            }
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (haveLibsLoaded) {
            recordPrediction(event);
            recordStylusEventTime(event);
            requestUnbufferedInput(event);
            trackStylusContact(event);
        }
        final boolean handled = super.dispatchTouchEvent(event);
        if (haveLibsLoaded) {
            recordDispatchedEvent(event);
        }
        return handled;
    }

    /**
     * Takes the quick shape touch overlay away as soon as the stylus lifts,
     * before Qt handles the lift, so that the next stroke starts on the canvas.
     */
    private void trackStylusContact(MotionEvent event) {
        final int tool = event.getToolType(0);
        if (tool != MotionEvent.TOOL_TYPE_STYLUS && tool != MotionEvent.TOOL_TYPE_ERASER) {
            return;
        }
        final int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            mStylusDown = true;
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            mStylusDown = false;
            hideOverlay();
        }
    }

    /** Handles a stylus event that landed in the quick shape touch overlay. */
    void dispatchForwardedStylus(MotionEvent event) {
        mForwardedStylus = true;
        try {
            dispatchTouchEvent(event);
        } finally {
            mForwardedStylus = false;
        }
    }

    private void hideOverlay() {
        if (mQuickShapeTouchOverlay != null) {
            mQuickShapeTouchOverlay.hide();
        }
    }

    /** Called from the Qt thread when the user starts to edit a shape. */
    public static void showQuickShapeTouchOverlay(int serial) {
        final MainActivity activity = currentActivity;
        // Earlier releases drop or cancel one of two simultaneous devices even
        // when they touch different windows.
        if (activity == null || Build.VERSION.SDK_INT < 35) {
            return;
        }
        activity.runOnUiThread(() -> {
            if (!activity.mStylusDown) {
                return;
            }
            if (activity.mQuickShapeTouchOverlay == null) {
                activity.mQuickShapeTouchOverlay = new QuickShapeTouchOverlay(activity);
            }
            activity.mQuickShapeTouchOverlay.show(serial);
        });
    }

    /** Called from the Qt thread when the shape is finished or dropped. */
    public static void hideQuickShapeTouchOverlay() {
        final MainActivity activity = currentActivity;
        if (activity != null) {
            activity.runOnUiThread(activity::hideOverlay);
        }
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (haveLibsLoaded) {
            // Stylus hover enter and move reach the activity as generic motion
            // events, before Qt's own generic motion listener sees them.
            requestUnbufferedInput(event);
        }
        return super.dispatchGenericMotionEvent(event);
    }

    /**
     * Asks the platform to deliver the stylus events of an interaction as soon
     * as they arrive instead of batching them to the display period. The
     * MotionEvent overload accepts only ACTION_DOWN and ACTION_MOVE, so it
     * ignores the hover events that reach the activity as generic motion. The
     * source overload holds the request until it is cleared, so the activity
     * sets it when a stylus interaction starts and clears it when that
     * interaction ends. View.requestUnbufferedDispatch needs API 30.
     */
    private void requestUnbufferedInput(MotionEvent event) {
        if (Build.VERSION.SDK_INT < 30 || event.getPointerCount() == 0) {
            return;
        }
        final int tool = event.getToolType(0);
        if (tool != MotionEvent.TOOL_TYPE_STYLUS && tool != MotionEvent.TOOL_TYPE_ERASER) {
            return;
        }
        final int action = event.getActionMasked();
        final boolean start = action == MotionEvent.ACTION_DOWN
                || action == MotionEvent.ACTION_HOVER_ENTER;
        final boolean end = action == MotionEvent.ACTION_UP
                || action == MotionEvent.ACTION_CANCEL
                || action == MotionEvent.ACTION_HOVER_EXIT;
        if (!start && !end) {
            return;
        }
        if (!JNIWrappers.androidUnbufferedInputEnabled()) {
            return;
        }
        final View target = qtTouchView();
        if (target != null) {
            target.requestUnbufferedDispatch(
                    start ? InputDevice.SOURCE_STYLUS : InputDevice.SOURCE_CLASS_NONE);
        }
    }

    /**
     * Returns the view that Qt installs for its window under the activity's
     * content frame, which receives the stylus touches and hovers.
     */
    private View qtTouchView() {
        View decor = getWindow().getDecorView();
        if (!(decor instanceof ViewGroup)) {
            return decor;
        }
        View content = decor.findViewById(android.R.id.content);
        if (content instanceof ViewGroup) {
            final ViewGroup group = (ViewGroup) content;
            if (group.getChildCount() > 0) {
                return group.getChildAt(0);
            }
        }
        return content != null ? content : decor;
    }

    /**
     * Passes the nanosecond event time of a stylus touch to the latency probe.
     * Qt's tablet event only carries MotionEvent.getEventTime() (milliseconds),
     * so the probe reads the matching nanosecond time from this record. The
     * history point count tells how many older samples the event carries.
     */
    private void recordStylusEventTime(MotionEvent event) {
        if (event.getPointerCount() == 0) {
            return;
        }
        final int tool = event.getToolType(0);
        if (tool == MotionEvent.TOOL_TYPE_STYLUS || tool == MotionEvent.TOOL_TYPE_ERASER) {
            JNIWrappers.recordStylusEventTime(event.getEventTime(), event.getEventTimeNanos(),
                    event.getHistorySize());
            startStallLoop();
        }
    }

    /**
     * Marks the end of the Activity's dispatch of a stylus touch. The Activity
     * hands the event to Qt's view inside that call, so this instant bounds
     * the append to Qt's window system event queue from above.
     */
    private void recordDispatchedEvent(MotionEvent event) {
        if (event.getPointerCount() == 0) {
            return;
        }
        final int tool = event.getToolType(0);
        if (tool == MotionEvent.TOOL_TYPE_STYLUS || tool == MotionEvent.TOOL_TYPE_ERASER) {
            JNIWrappers.recordDispatchedEvent(event.getEventTimeNanos());
        }
    }

    /**
     * Starts the 1 ms tick that reports a stall of the Android UI thread as a
     * pair of latency probe marks. The loop runs only when the probe names an
     * output file, so a normal session has no extra messages on this thread.
     */
    private void startStallLoop() {
        if (stallLoopStarted || !JNIWrappers.latencyProbeEnabled()) {
            return;
        }
        stallLoopStarted = true;
        final Handler handler = new Handler(Looper.getMainLooper());
        handler.post(new Runnable() {
            private long last = System.nanoTime();

            @Override
            public void run() {
                final long now = System.nanoTime();
                final long gap = now - last;
                last = now;
                if (gap >= STALL_THRESHOLD_NANOS) {
                    JNIWrappers.recordUiStall(gap);
                }
                handler.postDelayed(this, 1);
            }
        });
    }

    private void recordPrediction(MotionEvent event) {
        final boolean stylus = event.getPointerCount() > 0
                && event.getToolType(0) == MotionEvent.TOOL_TYPE_STYLUS;
        // The overlay window receives resampled events, whose times make the
        // metrics code of the OS predictor abort the process. A forwarded
        // stroke uses the app's own predictor instead.
        final boolean supported = stylus && Build.VERSION.SDK_INT >= 34 && !mForwardedStylus;

        // The OS predictor records metrics for every recorded event, and its
        // metrics code has aborted in libinput on this device (LineageOS
        // userdebug UBSan). The app only uses those predictions when stroke
        // prediction is on, so do not feed the predictor in a run that turns
        // the setting off.
        if (!osPredictionEnabled()) {
            return;
        }

        if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
            boolean available = false;
            if (supported) {
                available = osPrediction().isAvailable(event);
                logPredictionAvailability(available);
            }
            // Written before super dispatches the press to Qt, so the
            // predictor factory reads the availability of this stroke.
            JNIWrappers.setPredictionAvailable(available);
        }

        if (!supported) {
            return;
        }
        pushOsPrediction(event);
    }

    /**
     * Android records into the OS predictor only while stroke prediction is
     * on. The C++ side combines LIBREPAINT_STROKE_PREDICTION with the setting
     * and returns the result; the environment overrides the setting, and the
     * setting defaults to on when neither is set.
     */
    private static boolean osPredictionEnabled() {
        return JNIWrappers.strokePredictionEnabled();
    }

    /**
     * Records the event in the OS predictor and pushes its prediction. The
     * caller has checked that the event is a stylus event of API 34 or later,
     * so the nanosecond event times are available.
     */
    @RequiresApi(api = 34)
    private void pushOsPrediction(MotionEvent event) {
        final int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            // MotionPredictor needs the end of the gesture, but predicting
            // after the pen lift would push points after the stroke ended.
            try {
                osPrediction().record(event);
            } catch (IllegalArgumentException error) {
                Log.w(TAG, "MotionPredictor rejected the stroke end", error);
            }
            return;
        }

        final MotionEvent predicted;
        try {
            predicted = osPrediction().recordAndPredict(event);
        } catch (IllegalArgumentException error) {
            // MotionPredictor rejects a stream that mixes input devices or
            // pointers; the app's own predictor still handles the stroke.
            Log.w(TAG, "MotionPredictor rejected an event", error);
            return;
        }
        if (predicted == null) {
            return;
        }

        final int history = predicted.getHistorySize();
        final int count = history + 1;
        final int[] dx = new int[count];
        final int[] dy = new int[count];
        final float[] dtMs = new float[count];
        final float baseX = event.getX();
        final float baseY = event.getY();
        final long baseTime = event.getEventTime();
        final long baseTimeNanos = event.getEventTimeNanos();

        // History first and then the current sample, so the prediction grows
        // from the oldest predicted point to the newest. The predictor needs
        // sub-millisecond offsets: the horizon is only a few frames long.
        for (int i = 0; i < history; ++i) {
            dx[i] = Math.round(predicted.getHistoricalX(i) - baseX);
            dy[i] = Math.round(predicted.getHistoricalY(i) - baseY);
            dtMs[i] = (predicted.getHistoricalEventTimeNanos(i) - baseTimeNanos)
                    / 1_000_000.0f;
        }
        dx[history] = Math.round(predicted.getX() - baseX);
        dy[history] = Math.round(predicted.getY() - baseY);
        dtMs[history] = (predicted.getEventTimeNanos() - baseTimeNanos) / 1_000_000.0f;

        // Qt's tablet path keys the event with getEventTime() in milliseconds
        // and sends only the latest point, so coalescedCount is 1.
        JNIWrappers.pushPredictedPoints(baseTime, dx, dy, dtMs);
    }

    /**
     * Logs the OS prediction state of a stylus press when it differs from the
     * last logged state, so a normal launch shows in logcat whether strokes
     * use the OS predictor or the app's own predictor.
     */
    private void logPredictionAvailability(boolean available) {
        final int state = available ? 1 : 0;
        if (state == mLoggedPredictionAvailability) {
            return;
        }
        mLoggedPredictionAvailability = state;
        Log.i(TAG, available
                ? "OS motion prediction is available for the stylus; strokes use it"
                : "OS motion prediction is unavailable for the stylus; strokes use the app predictor");
    }

    @RequiresApi(api = 34)
    private OsPrediction osPrediction() {
        if (mOsPrediction == null) {
            mOsPrediction = new OsPrediction(this);
        }
        return mOsPrediction;
    }

    /**
     * Holds android.view.MotionPredictor behind an API 34 class, so the class
     * of MainActivity loads on the API 28 minimum. The methods run only after
     * the SDK_INT check in recordPrediction().
     */
    @RequiresApi(api = 34)
    private static final class OsPrediction {
        private final android.content.Context mContext;
        private MotionPredictor mPredictor;
        private int mDeviceId = -1;

        OsPrediction(android.content.Context context) {
            mContext = context;
        }

        // MotionPredictor expects the gestures of one input device at a time.
        private void useDeviceOf(MotionEvent event) {
            if (event.getDeviceId() != mDeviceId) {
                mPredictor = new MotionPredictor(mContext);
                mDeviceId = event.getDeviceId();
            }
        }

        boolean isAvailable(MotionEvent event) {
            useDeviceOf(event);
            return mPredictor.isPredictionAvailable(event.getDeviceId(), event.getSource());
        }

        void record(MotionEvent event) {
            useDeviceOf(event);
            mPredictor.record(event);
        }

        MotionEvent recordAndPredict(MotionEvent event) {
            record(event);
            return mPredictor.predict(event.getEventTimeNanos() + predictionHorizonNanos);
        }
    }

    @Override
    public void onStart() {
        super.onStart();

        // unlike onCreate where we did this before, this method is called several times throughout the
        // lifecycle of our app, but we intend to run this method only once (and in "Foreground").
        if (!serviceStarted) {
            serviceStarted  = true;
            // Full-screening the application here instead of after the main window is shown avoids
            // some ugly flicker as the Qt UI resizes itself.
            trySetFullScreen(true);
            // Keep the service started so in an unfortunate case where we're not allowed to start a
            // foreground service, we can try to continue without it.
            Intent docSaverServiceIntent = new Intent(this, DocumentSaverService.class);
            try {
                startService(docSaverServiceIntent);
            } catch (IllegalStateException e) {
                // Android 8 and later refuse to start a service while the app
                // is in the background, which happens when the Activity is
                // recreated with the screen off. Saving starts the service on
                // demand in onPause, so retry here on the next onStart.
                Log.w(TAG, "Could not start the document saver service: " + e);
                serviceStarted = false;
            }
        }
    }

    @SuppressLint("MissingSuperCall")
    @Override
    protected void onNewIntent (Intent intent) {
        // LibrePaint owns launcher and document intents. Keep the Activity's
        // current intent in sync without forwarding it to Qt's native intent
        // listeners, whose platform-service lifetime can end on an Activity
        // configuration change.
        setIntent(intent);

        String uri = getUri(intent);
        if (uri != null) {
            JNIWrappers.openFileFromIntent(uri);
        }
    }

    private String getUri(Intent intent) {
        if (intent != null) {
            Uri fileUri = intent.getData();
            if (fileUri != null) {
                return fileUri.toString();
            }
        }
        return null;
    }

    @Override
    public void onPause() {
        super.onPause();
        mStylusDown = false;
        if (mQuickShapeTouchOverlay != null) {
            mQuickShapeTouchOverlay.remove();
        }
        // onPause() _is_ called when the app starts. If the native lib
        // isn't loaded, it crashes.
        if (haveLibsLoaded) {
            synchronized(this) {
                startServiceGeneric(DocumentSaverService.START_SAVING);
            }
        }
    }

    void startServiceGeneric(final String action) {
        Intent intent = new Intent(this, DocumentSaverService.class);
        intent.putExtra(action, true);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            startForegroundServiceS(intent);
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(intent);
        } else {
            startService(intent);
        }
    }

    @RequiresApi(api = Build.VERSION_CODES.S)
    void startForegroundServiceS(Intent intent) {
        try {
            try {
                startForegroundService(intent);
            } catch (ForegroundServiceStartNotAllowedException e) {
                Log.w(TAG, "ForegroundServiceStartNotAllowedException: " + e);

                // The service is already running, so maybe try saving without trying to put it in
                // foreground. According to docs we should have a couple of minutes of runtime.
                startService(intent);
            }
        } catch (ServiceStartNotAllowedException e) {
            // We may not be allowed to start a background service either,
            // probably because onPause is called on an already-paused
            // application that is beyond the "couple of minutes" cutoff.
            Log.w(TAG, "ServiceStartNotAllowedException: " + e);
        }
    }

    @Override
    public void onDestroy() {
        // Docs say: this method will not be called if the activity's hosting process
        // is killed. This means, for us that the service has been stopped.

        Log.i(TAG, "[onDestroy]");
        startServiceGeneric(DocumentSaverService.KILL_PROCESS);

        super.onDestroy();
        if (currentActivity == this) {
            currentActivity = null;
        }
    }

    @Override
    public boolean onKeyUp(final int keyCode, final KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_BACK) {
            if (!JNIWrappers.hasMainWindowLoaded()) {
                // back button was pressed during splash screen, letting this
                // propagate leaves native side in an undefined state. So, it's
                // best we finish the activity here.
                finish();
            }
        }

        return super.onKeyUp(keyCode, event);
    }

    public void onUserInteraction() {
    }

    public void copyAssets() {
        new ConfigsManager(this).handleAssets();
    }

    public boolean isInFullScreen() {
        return inFullScreen;
    }

    public void setFullScreenOnUiThread(boolean fullScreen) {
        if (fullScreen != inFullScreen) {
            runOnUiThread(() -> trySetFullScreen(fullScreen));
        }
    }

    private void trySetFullScreen(boolean fullScreen) {
        try {
            View decorView = getWindow().getDecorView();
            WindowInsetsControllerCompat controller =
                    WindowCompat.getInsetsController(getWindow(), decorView);
            if (fullScreen) {
                WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
                controller.setSystemBarsBehavior(
                        WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsetsCompat.Type.systemBars());
            } else {
                controller.show(WindowInsetsCompat.Type.systemBars());
                WindowCompat.setDecorFitsSystemWindows(getWindow(), true);
            }
            inFullScreen = fullScreen;
        } catch (Exception | UnsatisfiedLinkError e) {
            Log.e(TAG, "Failed to set fullscreen " + fullScreen, e);
        }
    }

    public static int getLongPressTimeout() {
        try {
            MainActivity activity = currentActivity;
            return activity == null ? 500 : ViewConfiguration.get(activity).getLongPressTimeout();
        } catch (Exception|UnsatisfiedLinkError e) {
            Log.e(TAG, "Exception getting long press timeout", e);
            return 500;
        }
    }

    public static boolean looksLikeXiaomiDevice() {
        return containsXiaomi(Build.BRAND) || containsXiaomi(Build.MANUFACTURER);
    }

    private static boolean containsXiaomi(String s) {
        return s != null && s.toLowerCase().contains("xiaomi");
    }

    public ApplicationExitInfo getLastApplicationExitInfo() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                ActivityManager activityManager = getSystemService(ActivityManager.class);
                if (activityManager != null) {
                    List<ApplicationExitInfo> exitReasons =
                        activityManager.getHistoricalProcessExitReasons(null, 0, 1);
                    if (exitReasons != null && !exitReasons.isEmpty()) {
                        return exitReasons.get(0);
                    }
                }
            } catch (Exception e) {
                Log.e(TAG, "Exception getting last application exit info", e);
            }
        }
        return null;
    }

    public static boolean isLowMemoryKillReportSupported() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                return ActivityManager.isLowMemoryKillReportSupported();
            } catch (Exception e) {
                Log.e(TAG, "Exception getting low memory kill report support", e);
            }
        }
        return false;
    }

    @SuppressWarnings("unused")
    public static void showSplashDialog(byte[] splashBytes, String splashVersion) {
        Log.d(TAG, "showSplashDialog");
        try {
            MainActivity activity = currentActivity;
            if (activity != null) {
                activity.showSplashDialogInternal(splashBytes, splashVersion);
            } else {
                Log.e(TAG, "showSplashDialog: the LibrePaint activity is unavailable");
            }
        } catch (Exception e) {
            Log.e(TAG, "Exception dispatching splash dialog", e);
        }
    }

    private void showSplashDialogInternal(byte[] splashBytes, String splashVersion) {
        runOnUiThread(() -> {
            if (mSplashDialog == null) {
                try {
                    mSplashDialog = new SplashDialog(MainActivity.this);
                    AlertDialog alertDialog = mSplashDialog.getAlertDialog();
                    alertDialog.setOnDismissListener(dialogInterface -> {
                        JNIWrappers.onSplashDialogDismissed();
                        if (mSplashDialog != null) {
                            if (dialogInterface == mSplashDialog.getAlertDialog()) {
                                Log.d(TAG, "Splash dialog dismissed, clearing");
                                mSplashDialog = null;
                            } else {
                                Log.w(TAG, "Unknown splash dialog dismissed, not clearing it");
                            }
                        }
                    });
                    alertDialog.show();

                    Bitmap bitmap = loadSplashImageBitmap(splashBytes);
                    if (bitmap != null) {
                        mSplashDialog.setSplashContents(bitmap, splashVersion);
                    }
                    updateSplashDialogInternal();
                } catch (Exception e) {
                    Log.e(TAG, "Exception showing splash dialog", e);
                }
            } else {
                Log.w(TAG, "Splash dialog requested while already shown");
            }
        });
    }

    private static Bitmap loadSplashImageBitmap(byte[] splashBytes) {
        if (splashBytes == null || splashBytes.length == 0) {
            Log.d(TAG, "No splash image data given");
            return null;
        }

        Bitmap bitmap;
        try {
            Log.d(TAG, "Loading splash image bitmap");
            bitmap = BitmapFactory.decodeByteArray(splashBytes, 0, splashBytes.length);
        } catch (Exception e) {
            Log.d(TAG, "Exception loading splash image bitmap", e);
            return null;
        }

        if (bitmap == null) {
            Log.w(TAG, "Null splash image bitmap loaded");
            return null;
        }

        Log.d(TAG, "Loaded splash image bitmap");
        return bitmap;
    }

    @SuppressWarnings("unused")
    public static void setLoaded(boolean loaded) {
        Log.d(TAG, "setLoaded " + loaded);
        applicationLoaded = loaded;
        updateSplashDialog();
    }

    @SuppressWarnings("unused")
    public static void setLoadingText(String loadingText) {
        Log.d(TAG, "setLoadingText " + loadingText);
        applicationLoadingText = loadingText;
        updateSplashDialog();
    }

    private static void updateSplashDialog() {
        doWithMainActivity(MainActivity::updateSplashDialogInternal);
    }

    private void updateSplashDialogInternal() {
        runOnUiThread(() -> {
            if (mSplashDialog == null) {
                Log.d(TAG, "Splash dialog not set, not updating it");
                return;
            }

            mSplashDialog.setLoadingText(getLoadingText());
            mSplashDialog.setLoading(!applicationLoaded);
        });
    }

    private String getLoadingText() {
        if (applicationLoaded) {
            return getString(R.string.splash_dialog_loaded);
        } else if (applicationLoadingText == null || applicationLoadingText.isEmpty()) {
            return getString(R.string.splash_dialog_loading);
        } else {
            return applicationLoadingText;
        }
    }

    public static void doWithMainActivity(Consumer<MainActivity> consumer) {
        try {
            MainActivity activity = currentActivity;
            if (activity != null) {
                consumer.accept(activity);
            } else {
                Log.e(TAG, "doWithMainActivity: the LibrePaint activity is unavailable");
            }
        } catch (Exception e) {
            Log.e(TAG, "Exception in doWithMainActivity", e);
        }
    }

    public void showScalingDialog(double currentScale, double defaultScale, boolean showOnStartup, boolean canShowOnStartup) {
        runOnUiThread(() -> {
            ScalingDialog scalingDialog = new ScalingDialog(this, currentScale, defaultScale, showOnStartup, canShowOnStartup);
            scalingDialog.show();
        });
    }
}
