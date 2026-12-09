/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GLES renderer and probe writer for the Android pen reference app.
 *
 * The app draws the same shapes as the desktop reference:
 * scripts/perf/pen-latency/wayland_reference_app.c. It writes the CSV marks
 * that scripts/perf/android-predict/analyze_latency.py reads, using the same
 * event names and columns as KisLatencyProbe.
 */

#include <jni.h>

#include <android/choreographer.h>
#include <android/looper.h>
#include <android/log.h>
#include <android/native_window_jni.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include <dlfcn.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define LOG_TAG "reference"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace
{

long long nowNs()
{
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return static_cast<long long>(value.tv_sec) * 1000000000LL + value.tv_nsec;
}

unsigned long long threadId()
{
    return static_cast<unsigned long long>(
               std::hash<std::thread::id>()(std::this_thread::get_id())) & 0xffff;
}

struct Entry {
    long long time;
    const char *event;
    double x;
    double y;
    long long extra;
    unsigned long long thread;
};

class Recorder
{
public:
    ~Recorder() { stop(); }

    void start(const char *path)
    {
        if (!path || !*path) {
            return;
        }
        m_file = std::fopen(path, "w");
        if (!m_file) {
            LOGI("reference cannot open the probe log %s", path);
            return;
        }
        std::fprintf(m_file, "# frequency=1000000000\n");
        std::fprintf(m_file, "time,event,x,y,extra,thread\n");
        m_enabled = true;
        m_writer = std::thread([this] { run(); });
    }

    void stop()
    {
        if (!m_enabled) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_writer.joinable()) {
            m_writer.join();
        }
        std::fclose(m_file);
        m_file = nullptr;
        m_enabled = false;
    }

    void mark(const char *event, double x = 0.0, double y = 0.0, long long extra = 0)
    {
        if (!m_enabled) {
            return;
        }
        Entry entry{nowNs(), event, x, y, extra, threadId()};
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pending.push_back(entry);
    }

private:
    void run()
    {
        std::vector<Entry> batch;
        while (true) {
            bool stop = false;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_wake.wait_for(lock, std::chrono::milliseconds(200),
                                [this] { return m_stop; });
                batch.swap(m_pending);
                stop = m_stop;
            }
            for (const Entry &entry : batch) {
                std::fprintf(m_file, "%lld,%s,%.2f,%.2f,%lld,%llu\n",
                             entry.time, entry.event, entry.x, entry.y,
                             entry.extra, entry.thread);
            }
            std::fflush(m_file);
            batch.clear();
            if (stop) {
                return;
            }
        }
    }

    bool m_enabled = false;
    bool m_stop = false;
    std::FILE *m_file = nullptr;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::vector<Entry> m_pending;
    std::thread m_writer;
};

enum class Mode {
    SwapImmediate,
    SwapEarliest,
    SwapDeadline,
    SwapDeadlineReplace,
    FrontBuffer,
    SwapPredicted,
};

Mode parseMode(const std::string &name)
{
    if (name == "swap-earliest") {
        return Mode::SwapEarliest;
    }
    if (name == "swap-deadline") {
        return Mode::SwapDeadline;
    }
    if (name == "swap-deadline-replace") {
        return Mode::SwapDeadlineReplace;
    }
    if (name == "front-buffer") {
        return Mode::FrontBuffer;
    }
    if (name == "swap-predicted") {
        return Mode::SwapPredicted;
    }
    return Mode::SwapImmediate;
}

struct Point {
    float x;
    float y;
    unsigned stroke;
};

constexpr float PEN_SQUARE = 21.0f;
constexpr float STROKE_WIDTH = 20.0f;
constexpr int TimestampCount = 7;
const EGLint TimestampNames[TimestampCount] = {
    EGL_DISPLAY_PRESENT_TIME_ANDROID,
    EGL_COMPOSITION_LATCH_TIME_ANDROID,
    EGL_FIRST_COMPOSITION_START_TIME_ANDROID,
    EGL_REQUESTED_PRESENT_TIME_ANDROID,
    EGL_RENDERING_COMPLETE_TIME_ANDROID,
    EGL_DEQUEUE_READY_TIME_ANDROID,
    EGL_FIRST_COMPOSITION_GPU_FINISHED_TIME_ANDROID,
};

bool hasTimestamp(EGLnsecsANDROID value)
{
    return value != EGL_TIMESTAMP_PENDING_ANDROID
        && value != EGL_TIMESTAMP_INVALID_ANDROID
        && value > 0;
}

class Renderer
{
public:
    ~Renderer() { destroy(); }

    bool create(JNIEnv *env, jobject surface, const std::string &modeName,
                const std::string &logPath, int width, int height)
    {
        destroy();
        m_mode = parseMode(modeName);
        m_recorder.start(logPath.c_str());
        m_window = ANativeWindow_fromSurface(env, surface);
        if (!m_window) {
            LOGI("reference ANativeWindow_fromSurface failed");
            return false;
        }
        m_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (m_display == EGL_NO_DISPLAY || !eglInitialize(m_display, nullptr, nullptr)) {
            LOGI("reference eglInitialize failed");
            return false;
        }
        eglBindAPI(EGL_OPENGL_ES_API);
        const EGLint configAttributes[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_RED_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8,
            EGL_NONE,
        };
        EGLint configCount = 0;
        if (!eglChooseConfig(m_display, configAttributes, &m_config, 1, &configCount)
                || configCount < 1) {
            LOGI("reference eglChooseConfig failed");
            return false;
        }
        const EGLint contextAttributes[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        m_context = eglCreateContext(m_display, m_config, EGL_NO_CONTEXT,
                                     contextAttributes);
        if (m_context == EGL_NO_CONTEXT) {
            LOGI("reference eglCreateContext failed");
            return false;
        }
        m_surface = eglCreateWindowSurface(m_display, m_config, m_window, nullptr);
        if (m_surface == EGL_NO_SURFACE) {
            LOGI("reference eglCreateWindowSurface failed");
            return false;
        }
        if (!eglMakeCurrent(m_display, m_surface, m_surface, m_context)) {
            LOGI("reference eglMakeCurrent failed");
            return false;
        }
        if (m_mode == Mode::SwapDeadlineReplace) {
            // Ask BufferQueue to replace an unlatched queued buffer instead of
            // waiting for it. x is the requested interval and y is the result.
            const EGLBoolean intervalSet = eglSwapInterval(m_display, 0);
            m_recorder.mark("android_swap_interval_set", 0,
                            intervalSet == EGL_TRUE ? 1 : 0, 0);
            LOGI("reference swap_interval_set=%d",
                 intervalSet == EGL_TRUE ? 1 : 0);
        }
        if (!createProgram()) {
            return false;
        }
        m_width = width > 0 ? width : 1080;
        m_height = height > 0 ? height : 1920;
        glViewport(0, 0, m_width, m_height);
        loadVsyncApi();
        recordSettings();
        configureMode();
        clearSurface();
        if (isDeadlineMode() && m_status == 1) {
            startDeadlineThread();
        }
        return true;
    }

    void destroy()
    {
        stopDeadlineThread();
        m_endStrokeAfterRender.store(false);
        if (m_display != EGL_NO_DISPLAY) {
            if (m_surface != EGL_NO_SURFACE && m_context != EGL_NO_CONTEXT) {
                eglMakeCurrent(m_display, m_surface, m_surface, m_context);
                if (m_program) {
                    glDeleteProgram(m_program);
                    m_program = 0;
                }
                if (m_vbo) {
                    glDeleteBuffers(1, &m_vbo);
                    m_vbo = 0;
                }
                if (m_strokeVbo) {
                    glDeleteBuffers(1, &m_strokeVbo);
                    m_strokeVbo = 0;
                }
            }
            eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (m_surface != EGL_NO_SURFACE) {
                eglDestroySurface(m_display, m_surface);
            }
            if (m_context != EGL_NO_CONTEXT) {
                eglDestroyContext(m_display, m_context);
            }
            eglTerminate(m_display);
        }
        m_surface = EGL_NO_SURFACE;
        m_context = EGL_NO_CONTEXT;
        m_display = EGL_NO_DISPLAY;
        if (m_window) {
            ANativeWindow_release(m_window);
            m_window = nullptr;
        }
        m_program = 0;
        m_vbo = 0;
        m_recorder.stop();
        {
            std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
            m_points.clear();
            m_predicted.clear();
            m_strokeVertices.clear();
            m_penValid = false;
            m_squareValid = false;
            m_touching = false;
        }
        {
            std::lock_guard<std::mutex> pendingLock(m_pendingMutex);
            m_pending.clear();
        }
        {
            std::lock_guard<std::mutex> durationLock(m_durationMutex);
            m_drawDurations.clear();
        }
        m_strokeCapacity = 0;
        m_uploadedBytes = 0;
        m_frontDrawnBytes = 0;
        m_stroke = 0;
        m_forceFull = true;
        m_status = 1;
        m_settingsRecorded = false;
        m_singleBuffer = false;
    }

    void resize(int width, int height)
    {
        if (!m_display) {
            return;
        }
        std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
        m_width = width > 0 ? width : 1;
        m_height = height > 0 ? height : 1;
        if (!isDeadlineMode()) {
            // The deadline mode owns the EGL context on its render thread and
            // applies the viewport at the start of the next frame.
            glViewport(0, 0, m_width, m_height);
        }
        m_forceFull = true;
        m_frontDrawnBytes = 0;
        m_squareValid = false;
    }

    int status() const { return m_status; }

    void requestDeadlineRender()
    {
        {
            std::lock_guard<std::mutex> lock(m_deadlineMutex);
            m_deadlineRequested = true;
        }
        m_recorder.mark("android_deadline_request", 0, 0, 0);
    }

    void recordVsync(long long nanos)
    {
        m_recorder.mark("android_vsync", static_cast<double>(nanos), 0, 0);
    }

    void requestEndStrokeAfterRender()
    {
        m_endStrokeAfterRender.store(true);
    }

    void beginStroke(float x, float y, long long eventTimeNanos)
    {
        {
            std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
            ++m_stroke;
            m_touching = true;
        }
        m_recorder.mark("stroke_begin", x, y, 0);
        addPoint(x, y, eventTimeNanos);
    }

    void addPoint(float x, float y, long long eventTimeNanos)
    {
        m_recorder.mark("android_ink_input", x, y, eventTimeNanos);
        {
            std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
            m_points.push_back(Point{x, y, m_stroke});
            if (m_points.size() >= 2
                    && m_points[m_points.size() - 2].stroke == m_stroke) {
                appendSegment(m_strokeVertices, m_points[m_points.size() - 2],
                              m_points.back(), STROKE_WIDTH);
            }
            appendSquare(m_strokeVertices, x, y, STROKE_WIDTH);
            m_penX = x;
            m_penY = y;
            m_penValid = true;
        }
        m_recorder.mark("stroke_dab", x, y, 0);
        m_recorder.mark("stroke_paint", x, y, eventTimeNanos);
    }

    void hover(float x, float y, long long eventTimeNanos)
    {
        m_recorder.mark("android_hover_input", x, y, eventTimeNanos);
        m_recorder.mark("qt_tablet_move", x, y, 0);
        m_recorder.mark("outline_request", x, y, 0);
        std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
        m_penX = x;
        m_penY = y;
        m_penValid = true;
    }

    void hoverExit()
    {
        std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
        m_penValid = false;
    }

    void endStroke()
    {
        m_recorder.mark("qt_event", 4, 0, 0);
        std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
        m_touching = false;
        m_predicted.clear();
    }

    void setPredicted(const float *xs, const float *ys, int count)
    {
        std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
        m_predicted.clear();
        for (int index = 0; index < count; ++index) {
            m_predicted.push_back(Point{xs[index], ys[index], m_stroke});
        }
    }

    long long render(long long deadlineNanos = 0, long long expectedNanos = 0)
    {
        if (!m_display || m_surface == EGL_NO_SURFACE) {
            return 0;
        }
        if (!eglMakeCurrent(m_display, m_surface, m_surface, m_context)) {
            return 0;
        }
        const long long drawStart = nowNs();
        {
            std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
            glViewport(0, 0, m_width, m_height);
            if (m_touching) {
                m_recorder.mark("projection_update", 0, 0, 0);
            }
            m_recorder.mark("paintgl_begin", m_width, m_height, 0);
            if (m_mode == Mode::FrontBuffer) {
                drawFrontBuffer();
                // glFinish makes the following mark a real GPU completion
                // time, which the display-time estimate pairs with a vsync.
                glFinish();
                // x and y are the canvas position of the last input drawn,
                // so the analyzer has the display row this finish covers.
                m_recorder.mark("front_gpu_finish", m_penX, m_penY, 0);
            } else {
                drawRedraw();
            }
            m_recorder.mark("paintgl_end", m_width, m_height, 0);
            m_recorder.mark("canvas_about_to_compose", 0, 0, 0);
        }
        // The deadline render thread draws the pen release in the frame and
        // ends the contact after that frame, as the Java frame callback does
        // for swap-earliest.
        if (m_endStrokeAfterRender.exchange(false)) {
            endStroke();
        }

        EGLuint64KHR frameId = 0;
        if (m_getNextFrameId) {
            m_getNextFrameId(m_display, m_surface, &frameId);
        }
        m_recorder.mark("front_swap_begin", frameId, 0, 0);
        const EGLBoolean swapped = eglSwapBuffers(m_display, m_surface);
        m_recorder.mark("frame_swapped", swapped == EGL_TRUE ? 1 : 0, 0, 0);
        if (frameId != 0) {
            m_recorder.mark("android_frame_id", static_cast<double>(frameId), 0, 0);
            if (isDeadlineMode() && expectedNanos > 0) {
                // x = the frame whose swap landed on the chosen timeline,
                // y = the expected presentation time, extra = the deadline.
                m_recorder.mark("android_deadline_present",
                                static_cast<double>(frameId),
                                static_cast<double>(expectedNanos), deadlineNanos);
            }
            std::lock_guard<std::mutex> pendingLock(m_pendingMutex);
            m_pending.push_back(Pending{frameId, drawStart, nowNs()});
        }
        return static_cast<long long>(frameId);
    }

    int pollFrames()
    {
        if (!m_getFrameTimestamps) {
            return 0;
        }
        std::lock_guard<std::mutex> pendingLock(m_pendingMutex);
        if (m_pending.empty()) {
            return 0;
        }
        const long long current = nowNs();
        for (auto iterator = m_pending.begin(); iterator != m_pending.end();) {
            EGLnsecsANDROID values[TimestampCount] = {};
            const EGLBoolean ok = m_getFrameTimestamps(
                m_display, m_surface, iterator->frameId, TimestampCount,
                TimestampNames, values);
            if (ok == EGL_TRUE && hasTimestamp(values[0])) {
                const EGLnsecsANDROID renderComplete = values[4];
                if (hasTimestamp(renderComplete)
                        && renderComplete >= iterator->drawStart) {
                    recordDrawDuration(
                        (renderComplete - iterator->drawStart) / 1e6);
                }
                recordFrame(iterator->frameId, values);
                iterator = m_pending.erase(iterator);
                continue;
            }
            if (current - iterator->firstSeen >= 500000000LL) {
                // A swap that the compositor replaced before it reached the
                // display has no present time. Immediate mode queues more
                // frames than the display period, so this is expected and is
                // not recorded as a missing probe sample.
                iterator = m_pending.erase(iterator);
                continue;
            }
            ++iterator;
        }
        return static_cast<int>(m_pending.size());
    }

private:
    bool isDeadlineMode() const
    {
        return m_mode == Mode::SwapDeadline
            || m_mode == Mode::SwapDeadlineReplace;
    }

    struct Pending {
        EGLuint64KHR frameId;
        long long drawStart;
        long long firstSeen;
    };

    bool createProgram()
    {
        const char *vertexSource =
            "attribute vec2 aPos;\n"
            "uniform vec2 uScreen;\n"
            "void main() {\n"
            "    vec2 p = aPos / uScreen;\n"
            "    gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);\n"
            "}\n";
        const char *fragmentSource =
            "precision mediump float;\n"
            "uniform vec4 uColor;\n"
            "void main() { gl_FragColor = uColor; }\n";
        GLuint vertex = compileShader(GL_VERTEX_SHADER, vertexSource);
        GLuint fragment = compileShader(GL_FRAGMENT_SHADER, fragmentSource);
        if (!vertex || !fragment) {
            return false;
        }
        m_program = glCreateProgram();
        glAttachShader(m_program, vertex);
        glAttachShader(m_program, fragment);
        glBindAttribLocation(m_program, 0, "aPos");
        glLinkProgram(m_program);
        GLint linked = 0;
        glGetProgramiv(m_program, GL_LINK_STATUS, &linked);
        glDeleteShader(vertex);
        glDeleteShader(fragment);
        if (!linked) {
            return false;
        }
        m_screenUniform = glGetUniformLocation(m_program, "uScreen");
        m_colorUniform = glGetUniformLocation(m_program, "uColor");
        glGenBuffers(1, &m_vbo);
        glGenBuffers(1, &m_strokeVbo);
        return true;
    }

    GLuint compileShader(GLenum type, const char *source)
    {
        GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        GLint compiled = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (!compiled) {
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    using ChoreographerGetInstance = AChoreographer *(*)();
    using ChoreographerPostVsync = void (*)(AChoreographer *,
                                            AChoreographer_vsyncCallback, void *);
    using FrameTimelinesLength =
        size_t (*)(const AChoreographerFrameCallbackData *);
    using FrameTimelineDeadline =
        int64_t (*)(const AChoreographerFrameCallbackData *, size_t);
    using FrameTimelineExpected =
        int64_t (*)(const AChoreographerFrameCallbackData *, size_t);
    using PreferredTimelineIndex =
        size_t (*)(const AChoreographerFrameCallbackData *);

    void loadVsyncApi()
    {
        if (!m_vsyncLibrary) {
            m_vsyncLibrary = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        }
        if (!m_vsyncLibrary) {
            return;
        }
        m_choreographerGetInstance = reinterpret_cast<ChoreographerGetInstance>(
            dlsym(m_vsyncLibrary, "AChoreographer_getInstance"));
        m_choreographerPostVsync = reinterpret_cast<ChoreographerPostVsync>(
            dlsym(m_vsyncLibrary, "AChoreographer_postVsyncCallback"));
        m_frameTimelinesLength = reinterpret_cast<FrameTimelinesLength>(
            dlsym(m_vsyncLibrary, "AChoreographerFrameCallbackData_getFrameTimelinesLength"));
        m_frameTimelineDeadline = reinterpret_cast<FrameTimelineDeadline>(
            dlsym(m_vsyncLibrary, "AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos"));
        m_frameTimelineExpected = reinterpret_cast<FrameTimelineExpected>(
            dlsym(m_vsyncLibrary, "AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos"));
        m_preferredTimelineIndex = reinterpret_cast<PreferredTimelineIndex>(
            dlsym(m_vsyncLibrary, "AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex"));
    }

    bool hasVsyncApi() const
    {
        return m_choreographerGetInstance && m_choreographerPostVsync
            && m_frameTimelinesLength && m_frameTimelineDeadline
            && m_frameTimelineExpected;
    }

    void recordDrawDuration(double milliseconds)
    {
        std::lock_guard<std::mutex> lock(m_durationMutex);
        m_drawDurations.push_back(milliseconds);
        while (m_drawDurations.size() > 32) {
            m_drawDurations.pop_front();
        }
    }

    double drawDurationMs()
    {
        std::lock_guard<std::mutex> lock(m_durationMutex);
        if (m_drawDurations.empty()) {
            return 0.0;
        }
        std::vector<double> values(m_drawDurations.begin(), m_drawDurations.end());
        std::sort(values.begin(), values.end());
        size_t index = static_cast<size_t>(std::ceil(values.size() * 0.9));
        if (index > 0) {
            --index;
        }
        return values[std::min(index, values.size() - 1)];
    }

    void startDeadlineThread()
    {
        if (m_deadlineThread.joinable()) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_deadlineMutex);
            m_deadlineStop = false;
            m_deadlineRequested = false;
        }
        // The render thread owns the context while the mode runs.
        eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        m_deadlineThread = std::thread([this] { deadlineThreadMain(); });
    }

    void stopDeadlineThread()
    {
        if (!m_deadlineThread.joinable()) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_deadlineMutex);
            m_deadlineStop = true;
        }
        ALooper *looper = m_deadlineLooper.load();
        if (looper) {
            ALooper_wake(looper);
        }
        m_deadlineThread.join();
        std::lock_guard<std::mutex> lock(m_deadlineMutex);
        m_deadlineRequested = false;
    }

    void deadlineThreadMain()
    {
        ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
        m_deadlineLooper.store(ALooper_forThread());
        if (!eglMakeCurrent(m_display, m_surface, m_surface, m_context)) {
            LOGI("reference deadline eglMakeCurrent failed");
            m_deadlineLooper.store(nullptr);
            return;
        }
        AChoreographer *choreographer = m_choreographerGetInstance
            ? m_choreographerGetInstance() : nullptr;
        m_deadlineChoreographer.store(choreographer);
        // Keep one vsync callback armed for the whole lifetime of the mode.
        // Re-arming here and at the start of every callback lets the next
        // callback land on the next vsync; re-arming after the render missed
        // that vsync and swapped every other period.
        if (choreographer) {
            m_recorder.mark("android_deadline_post", 0, 0, 0);
            m_choreographerPostVsync(
                choreographer, &Renderer::deadlineVsyncThunk, this);
        }
        while (!m_deadlineStop.load()) {
            ALooper_pollOnce(-1, nullptr, nullptr, nullptr);
        }
        m_deadlineChoreographer.store(nullptr);
        eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        m_deadlineLooper.store(nullptr);
    }

    static void deadlineVsyncThunk(
        const AChoreographerFrameCallbackData *data, void *context)
    {
        static_cast<Renderer *>(context)->deadlineVsync(data);
    }

    void deadlineVsync(const AChoreographerFrameCallbackData *data)
    {
        if (m_deadlineStop.load()) {
            return;
        }
        const long long callbackNs = nowNs();
        m_recorder.mark("android_deadline_callback", 0, 0, 0);
        AChoreographer *choreographer = m_deadlineChoreographer.load();
        if (choreographer) {
            m_recorder.mark("android_deadline_post", 0, 0, 0);
            m_choreographerPostVsync(
                choreographer, &Renderer::deadlineVsyncThunk, this);
        }
        bool requested = false;
        {
            std::lock_guard<std::mutex> lock(m_deadlineMutex);
            requested = m_deadlineRequested;
            m_deadlineRequested = false;
        }
        if (!requested) {
            return;
        }
        const long long now = nowNs();
        long long deadline = 0;
        long long expected = 0;
        long long target = now;
        chooseTimeline(data, now, deadline, expected, target);
        m_recorder.mark("android_deadline_choose",
                        (target - now) / 1e6, (expected - now) / 1e6,
                        deadline - now);
        if (target > now) {
            std::this_thread::sleep_for(std::chrono::nanoseconds(target - now));
        }
        m_recorder.mark("android_deadline_wait_end",
                        (nowNs() - callbackNs) / 1e6, 0, 0);
        if (!m_deadlineStop.load()) {
            render(deadline, expected);
        }
    }

    void chooseTimeline(const AChoreographerFrameCallbackData *data, long long now,
                        long long &deadlineOut, long long &expectedOut,
                        long long &targetOut)
    {
        const size_t count = m_frameTimelinesLength
            ? m_frameTimelinesLength(data) : 0;
        if (count == 0) {
            return;
        }
        // The platform presents a frame that does not notify SurfaceFlinger of
        // a timeline choice on the preferred timeline, so wait until the
        // latest start that still meets that timeline's deadline.
        size_t chosen = m_preferredTimelineIndex
            ? m_preferredTimelineIndex(data) : static_cast<size_t>(0);
        if (chosen >= count) {
            chosen = 0;
        }
        const long long drawNs =
            static_cast<long long>(drawDurationMs() * 1000000.0);
        const long long margin = 1000000;
        const long long deadline = m_frameTimelineDeadline(data, chosen);
        long long target = deadline - drawNs - margin;
        if (target < now) {
            target = now;
        }
        deadlineOut = deadline;
        expectedOut = m_frameTimelineExpected(data, chosen);
        targetOut = target;
    }

    void recordSettings()
    {
        const char *extensions = eglQueryString(m_display, EGL_EXTENSIONS);
        const bool timestampExtension = extensions
            && std::strstr(extensions, "EGL_ANDROID_get_frame_timestamps");
        if (timestampExtension) {
            m_getNextFrameId = reinterpret_cast<PFNEGLGETNEXTFRAMEIDANDROIDPROC>(
                eglGetProcAddress("eglGetNextFrameIdANDROID"));
            m_getFrameTimestamps = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>(
                eglGetProcAddress("eglGetFrameTimestampsANDROID"));
            m_getTimestampSupported =
                reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC>(
                    eglGetProcAddress("eglGetFrameTimestampSupportedANDROID"));
            m_getCompositorTiming = reinterpret_cast<PFNEGLGETCOMPOSITORTIMINGANDROIDPROC>(
                eglGetProcAddress("eglGetCompositorTimingANDROID"));
        }
        const bool presentAvailable = timestampExtension
            && m_getNextFrameId && m_getFrameTimestamps;
        m_recorder.mark("android_present_available", presentAvailable ? 1 : 0, 0,
                        presentAvailable ? 1 : 0);
        if (!presentAvailable) {
            return;
        }
        EGLint width = 0;
        EGLint height = 0;
        eglQuerySurface(m_display, m_surface, EGL_WIDTH, &width);
        eglQuerySurface(m_display, m_surface, EGL_HEIGHT, &height);
        m_recorder.mark("android_egl_surface", width, height, 0);
        const EGLBoolean enabled = eglSurfaceAttrib(
            m_display, m_surface, EGL_TIMESTAMPS_ANDROID, EGL_TRUE);
        m_recorder.mark("android_timestamps_enabled", 0, 0, enabled == EGL_TRUE ? 1 : 0);
        long long supported = 0;
        if (m_getTimestampSupported) {
            for (int index = 0; index < TimestampCount; ++index) {
                if (m_getTimestampSupported(m_display, m_surface, TimestampNames[index])
                        == EGL_TRUE) {
                    supported |= 1LL << index;
                }
            }
        }
        m_recorder.mark("android_timestamp_support", 0, 0, supported);
        recordCompositorTiming();
        recordSwapInterval();
        m_recorder.mark("android_present_clock", 0, 0, CLOCK_MONOTONIC);
        m_settingsRecorded = true;
    }

    void recordCompositorTiming()
    {
        if (!m_getCompositorTiming) {
            return;
        }
        const EGLint names[] = {
            EGL_COMPOSITE_DEADLINE_ANDROID,
            EGL_COMPOSITE_INTERVAL_ANDROID,
            EGL_COMPOSITE_TO_PRESENT_LATENCY_ANDROID,
        };
        EGLnsecsANDROID values[3] = {0, 0, 0};
        const EGLBoolean ok = m_getCompositorTiming(m_display, m_surface, 3, names, values);
        m_recorder.mark("android_compositor_timing", static_cast<double>(values[1]),
                        static_cast<double>(values[2]),
                        ok == EGL_TRUE ? static_cast<long long>(values[0]) : -1);
    }

    void recordSwapInterval()
    {
        EGLint behavior = -1;
        eglQuerySurface(m_display, m_surface, EGL_SWAP_BEHAVIOR, &behavior);
        m_recorder.mark("android_swap_interval", -1, behavior, -1);
    }

    void configureMode()
    {
        m_status = 1;
        if (isDeadlineMode()) {
            m_status = hasVsyncApi() ? 1 : 0;
            m_recorder.mark("android_deadline_available", m_status, 0,
                            m_status == 1 ? 1 : 0);
            LOGI("reference deadline available=%d", m_status);
            return;
        }
        if (m_mode != Mode::FrontBuffer) {
            return;
        }
        const char *extensions = eglQueryString(m_display, EGL_EXTENSIONS);
        const bool mutableBuffer = extensions
            && std::strstr(extensions, "EGL_KHR_mutable_render_buffer");
        m_status = 0;
        if (mutableBuffer) {
            const EGLBoolean set = eglSurfaceAttrib(
                m_display, m_surface, EGL_RENDER_BUFFER, EGL_SINGLE_BUFFER);
            EGLint renderBuffer = EGL_BACK_BUFFER;
            if (set == EGL_TRUE
                    && eglQuerySurface(m_display, m_surface, EGL_RENDER_BUFFER,
                                       &renderBuffer) == EGL_TRUE
                    && renderBuffer == EGL_SINGLE_BUFFER) {
                m_status = 1;
                m_singleBuffer = true;
            }
        }
        m_recorder.mark("android_front_buffer_available", m_status, 0,
                        mutableBuffer ? 1 : 0);
        LOGI("reference front_buffer=%d mutable=%d", m_status, mutableBuffer ? 1 : 0);
    }

    void clearSurface()
    {
        glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        m_frontDrawnBytes = 0;
        m_squareValid = false;
        m_forceFull = true;
    }

    void drawRedraw()
    {
        glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        uploadStrokes();
        drawStrokeBuffer(0, m_strokeVertices.size() * sizeof(float), 0.0f, 0.0f,
                         0.0f, 1.0f);
        std::vector<float> triangles;
        appendPredicted(triangles);
        if (m_penValid) {
            appendSquare(triangles, m_penX, m_penY, PEN_SQUARE);
        }
        drawTriangles(triangles, 0.0f, 0.0f, 0.0f, 1.0f);
        m_squareValid = m_penValid;
        m_lastSquareX = m_penX;
        m_lastSquareY = m_penY;
    }

    void drawFrontBuffer()
    {
        const size_t total = m_strokeVertices.size() * sizeof(float);
        if (m_forceFull || m_frontDrawnBytes > total) {
            clearSurface();
        }
        m_forceFull = false;
        std::vector<float> triangles;
        if (m_squareValid) {
            appendSquare(triangles, m_lastSquareX, m_lastSquareY, PEN_SQUARE + 2.0f);
        }
        drawTriangles(triangles, 1.0f, 1.0f, 1.0f, 1.0f);

        uploadStrokes();
        if (total > m_frontDrawnBytes) {
            drawStrokeBuffer(m_frontDrawnBytes, total - m_frontDrawnBytes, 0.0f,
                             0.0f, 0.0f, 1.0f);
            m_frontDrawnBytes = total;
        }
        triangles.clear();
        appendPredicted(triangles);
        if (m_penValid) {
            appendSquare(triangles, m_penX, m_penY, PEN_SQUARE);
        }
        drawTriangles(triangles, 0.0f, 0.0f, 0.0f, 1.0f);
        m_squareValid = m_penValid;
        m_lastSquareX = m_penX;
        m_lastSquareY = m_penY;
        glFlush();
    }

    void uploadStrokes()
    {
        const size_t bytes = m_strokeVertices.size() * sizeof(float);
        if (bytes == m_uploadedBytes) {
            return;
        }
        glBindBuffer(GL_ARRAY_BUFFER, m_strokeVbo);
        if (bytes > m_strokeCapacity) {
            const size_t capacity = bytes * 2;
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(capacity),
                         nullptr, GL_DYNAMIC_DRAW);
            m_strokeCapacity = capacity;
            m_uploadedBytes = 0;
        }
        glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(m_uploadedBytes),
                        static_cast<GLsizeiptr>(bytes - m_uploadedBytes),
                        reinterpret_cast<const char *>(m_strokeVertices.data())
                            + m_uploadedBytes);
        m_uploadedBytes = bytes;
    }

    void drawStrokeBuffer(size_t byteOffset, size_t byteCount, float red,
                          float green, float blue, float alpha)
    {
        if (byteCount == 0) {
            return;
        }
        glUseProgram(m_program);
        glUniform2f(m_screenUniform, static_cast<float>(m_width),
                    static_cast<float>(m_height));
        glUniform4f(m_colorUniform, red, green, blue, alpha);
        glBindBuffer(GL_ARRAY_BUFFER, m_strokeVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0,
                              reinterpret_cast<const void *>(byteOffset));
        glDrawArrays(GL_TRIANGLES, 0,
                     static_cast<GLsizei>(byteCount / (2 * sizeof(float))));
        glDisableVertexAttribArray(0);
    }

    void appendPredicted(std::vector<float> &triangles) const
    {
        if (m_predicted.empty() || m_points.empty()) {
            return;
        }
        const Point &last = m_points.back();
        for (const Point &point : m_predicted) {
            appendSegment(triangles, last, point, STROKE_WIDTH);
            appendSquare(triangles, point.x, point.y, STROKE_WIDTH);
        }
    }

    static void appendSegment(std::vector<float> &triangles, const Point &a,
                              const Point &b, float width)
    {
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float length = std::sqrt(dx * dx + dy * dy);
        if (length < 0.001f) {
            return;
        }
        const float nx = -dy / length * width * 0.5f;
        const float ny = dx / length * width * 0.5f;
        appendTriangle(triangles,
                       a.x + nx, a.y + ny,
                       a.x - nx, a.y - ny,
                       b.x + nx, b.y + ny);
        appendTriangle(triangles,
                       b.x + nx, b.y + ny,
                       a.x - nx, a.y - ny,
                       b.x - nx, b.y - ny);
    }

    static void appendSquare(std::vector<float> &triangles, float x, float y,
                             float size)
    {
        const float half = size * 0.5f;
        appendTriangle(triangles,
                       x - half, y - half,
                       x + half, y - half,
                       x + half, y + half);
        appendTriangle(triangles,
                       x - half, y - half,
                       x + half, y + half,
                       x - half, y + half);
    }

    static void appendTriangle(std::vector<float> &triangles,
                               float x0, float y0, float x1, float y1,
                               float x2, float y2)
    {
        triangles.push_back(x0);
        triangles.push_back(y0);
        triangles.push_back(x1);
        triangles.push_back(y1);
        triangles.push_back(x2);
        triangles.push_back(y2);
    }

    void drawTriangles(const std::vector<float> &triangles, float red, float green,
                       float blue, float alpha)
    {
        if (triangles.empty()) {
            return;
        }
        glUseProgram(m_program);
        glUniform2f(m_screenUniform, static_cast<float>(m_width),
                    static_cast<float>(m_height));
        glUniform4f(m_colorUniform, red, green, blue, alpha);
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(triangles.size() * sizeof(float)),
                     triangles.data(), GL_STREAM_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(triangles.size() / 2));
        glDisableVertexAttribArray(0);
    }

    void recordFrame(EGLuint64KHR frameId, const EGLnsecsANDROID *values)
    {
        const EGLnsecsANDROID present = values[0];
        const EGLnsecsANDROID latch = values[1];
        const EGLnsecsANDROID composeStart = values[2];
        const EGLnsecsANDROID requestedPresent = values[3];
        const EGLnsecsANDROID renderComplete = values[4];
        const EGLnsecsANDROID dequeueReady = values[5];
        const EGLnsecsANDROID composeGpuFinished = values[6];
        m_recorder.mark("android_present", static_cast<double>(frameId),
                        static_cast<double>(present),
                        hasTimestamp(latch) ? static_cast<long long>(latch) : 0);
        if (hasTimestamp(composeStart)) {
            m_recorder.mark("android_compose_start", static_cast<double>(frameId),
                            static_cast<double>(composeStart));
        }
        if (hasTimestamp(requestedPresent)) {
            m_recorder.mark("android_requested_present", static_cast<double>(frameId),
                            static_cast<double>(requestedPresent));
        }
        if (hasTimestamp(renderComplete)) {
            m_recorder.mark("android_render_complete", static_cast<double>(frameId),
                            static_cast<double>(renderComplete));
        }
        if (hasTimestamp(dequeueReady)) {
            m_recorder.mark("android_dequeue_ready", static_cast<double>(frameId),
                            static_cast<double>(dequeueReady));
        }
        if (hasTimestamp(composeGpuFinished)) {
            m_recorder.mark("android_compose_gpu_finished",
                            static_cast<double>(frameId),
                            static_cast<double>(composeGpuFinished));
        }
    }

    Mode m_mode = Mode::SwapImmediate;
    Recorder m_recorder;
    ANativeWindow *m_window = nullptr;
    EGLDisplay m_display = EGL_NO_DISPLAY;
    EGLSurface m_surface = EGL_NO_SURFACE;
    EGLContext m_context = EGL_NO_CONTEXT;
    EGLConfig m_config = nullptr;
    GLuint m_program = 0;
    GLuint m_vbo = 0;
    GLint m_screenUniform = -1;
    GLint m_colorUniform = -1;
    int m_width = 0;
    int m_height = 0;
    int m_status = 1;
    bool m_settingsRecorded = false;
    bool m_singleBuffer = false;
    bool m_touching = false;
    bool m_penValid = false;
    bool m_squareValid = false;
    bool m_forceFull = true;
    float m_penX = 0.0f;
    float m_penY = 0.0f;
    float m_lastSquareX = 0.0f;
    float m_lastSquareY = 0.0f;
    unsigned m_stroke = 0;
    size_t m_frontDrawnBytes = 0;
    std::vector<Point> m_points;
    std::vector<Point> m_predicted;
    std::vector<float> m_strokeVertices;
    GLuint m_strokeVbo = 0;
    size_t m_strokeCapacity = 0;
    size_t m_uploadedBytes = 0;
    std::deque<Pending> m_pending;
    PFNEGLGETNEXTFRAMEIDANDROIDPROC m_getNextFrameId = nullptr;
    PFNEGLGETFRAMETIMESTAMPSANDROIDPROC m_getFrameTimestamps = nullptr;
    PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC m_getTimestampSupported = nullptr;
    PFNEGLGETCOMPOSITORTIMINGANDROIDPROC m_getCompositorTiming = nullptr;

    std::mutex m_sceneMutex;
    std::mutex m_pendingMutex;
    std::mutex m_durationMutex;
    std::deque<double> m_drawDurations;

    void *m_vsyncLibrary = nullptr;
    ChoreographerGetInstance m_choreographerGetInstance = nullptr;
    ChoreographerPostVsync m_choreographerPostVsync = nullptr;
    FrameTimelinesLength m_frameTimelinesLength = nullptr;
    FrameTimelineDeadline m_frameTimelineDeadline = nullptr;
    FrameTimelineExpected m_frameTimelineExpected = nullptr;
    PreferredTimelineIndex m_preferredTimelineIndex = nullptr;
    std::thread m_deadlineThread;
    std::mutex m_deadlineMutex;
    std::atomic<ALooper *> m_deadlineLooper{nullptr};
    std::atomic<AChoreographer *> m_deadlineChoreographer{nullptr};
    std::atomic<bool> m_deadlineStop{false};
    std::atomic<bool> m_endStrokeAfterRender{false};
    bool m_deadlineRequested = false;
};

Renderer &renderer()
{
    static Renderer instance;
    return instance;
}

std::string toString(JNIEnv *env, jstring value)
{
    if (!value) {
        return std::string();
    }
    const char *chars = env->GetStringUTFChars(value, nullptr);
    std::string result = chars ? chars : "";
    if (chars) {
        env->ReleaseStringUTFChars(value, chars);
    }
    return result;
}

} // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeCreate(
    JNIEnv *env, jobject, jobject surface, jstring mode, jstring logPath, jint width,
    jint height)
{
    const bool created = renderer().create(env, surface, toString(env, mode),
                                           toString(env, logPath), width, height);
    return created ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeResize(
    JNIEnv *, jobject, jint width, jint height)
{
    renderer().resize(width, height);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeDestroy(
    JNIEnv *, jobject)
{
    renderer().destroy();
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeModeStatus(
    JNIEnv *, jobject)
{
    return renderer().status();
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeBeginStroke(
    JNIEnv *, jobject, jfloat x, jfloat y, jlong eventTimeNanos)
{
    renderer().beginStroke(x, y, eventTimeNanos);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeAddPoint(
    JNIEnv *, jobject, jfloat x, jfloat y, jlong eventTimeNanos)
{
    renderer().addPoint(x, y, eventTimeNanos);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeHover(
    JNIEnv *, jobject, jfloat x, jfloat y, jlong eventTimeNanos)
{
    renderer().hover(x, y, eventTimeNanos);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeHoverExit(
    JNIEnv *, jobject)
{
    renderer().hoverExit();
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeEndStroke(
    JNIEnv *, jobject)
{
    renderer().endStroke();
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeSetPredicted(
    JNIEnv *env, jobject, jfloatArray xs, jfloatArray ys, jint count)
{
    if (!xs || !ys || count <= 0) {
        renderer().setPredicted(nullptr, nullptr, 0);
        return;
    }
    jfloat *xValues = env->GetFloatArrayElements(xs, nullptr);
    jfloat *yValues = env->GetFloatArrayElements(ys, nullptr);
    if (xValues && yValues) {
        renderer().setPredicted(xValues, yValues, count);
    }
    if (xValues) {
        env->ReleaseFloatArrayElements(xs, xValues, JNI_ABORT);
    }
    if (yValues) {
        env->ReleaseFloatArrayElements(ys, yValues, JNI_ABORT);
    }
}

extern "C" JNIEXPORT jlong JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeRender(
    JNIEnv *, jobject)
{
    return renderer().render();
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeRequestDeadlineRender(
    JNIEnv *, jobject)
{
    renderer().requestDeadlineRender();
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeRecordVsync(
    JNIEnv *, jobject, jlong frameTimeNanos)
{
    renderer().recordVsync(static_cast<long long>(frameTimeNanos));
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativeRequestEndStrokeAfterRender(
    JNIEnv *, jobject)
{
    renderer().requestEndStrokeAfterRender();
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_serika12345_librepaint_reference_ReferenceActivity_nativePollFrames(
    JNIEnv *, jobject)
{
    return renderer().pollFrames();
}
