/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisCanvasFramePacer.h"

#include <KisFramePullClock.h>
#include <KisL1Switches.h>
#include <KisLatencyProbe.h>

#include <QAbstractEventDispatcher>
#include <QDebug>
#include <QVarLengthArray>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>

#if defined(Q_OS_IOS) || defined(Q_OS_MACOS)
#include "KisAppleDisplayTiming.h"
#endif

#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

#ifdef Q_OS_ANDROID
#include <android/choreographer.h>
#include <android/looper.h>
#include <dlfcn.h>
#include <time.h>

#include "opengl/KisAndroidPresentationProbe.h"
#endif

namespace
{
// Before the first measurements: a light frame on the base machine paints
// in about 2 ms and a light stroke reaches the projection in about 1 ms.
constexpr qint64 initialPaintBudgetNs = 3'000'000;
constexpr qint64 initialStrokeBudgetNs = 2'000'000;
constexpr qint64 minimumBudgetNs = 500'000;
constexpr int sampleWindow = 32;
// The startup line reports the median distance from the frame time to the
// compositor deadline once this many frames have reported both.
constexpr int deadlineLeadSamples = 16;
// The pull and the issue budgets take the 90th percentile of the recent
// samples, so one slow frame in ten may miss its refresh.
constexpr double budgetQuantile = 0.9;
// Default distance between the expected end of the paint and the vertical
// blank. The margin stays fixed at 1 ms: learning it from late frames raised
// the hover median by 2.4 ms and the ink median by 4.2 ms on the Surface
// (DECISIONS.md, 2026-12-04). Removing the fixed margin belongs to phase L4,
// "fixed value cleanup", of Issue #108, after the delay work is verified in
// every environment; this change keeps the value and the method.
// LIBREPAINT_FRAME_PACING_MARGIN_US overrides it for measurements.
// TODO(perf): The 1 ms margin is a fixed value measured on one Surface Pro 7;
// it leaves 8-15 % of the frames one refresh late.
// Replace the fixed margin with the upper quantile of the measured
// present-to-target distance once the probe reports the display time of a
// presented frame in process; PresentMon reports it only outside the app.
constexpr qint64 defaultMarginNs = 1'000'000;
// A pull that wakes this much later than planned may no longer leave the
// stroke update its budget before the issue; record it for the measurement.
constexpr qint64 latePullThresholdNs = 500'000;
// The pull is planned earlier by the 90th percentile of its recent wake
// lateness so the timer's own delay does not eat the stroke budget. A wake
// later than this is not timer lateness but GUI work before the pull.
constexpr qint64 maximumPullLeadNs = 2'000'000;
// The number of recent issued frames whose deadlines the pacer keeps for the
// latch times that arrive one or two refreshes later.
constexpr int frameDeadlineWindow = 32;

// armTimer() counts whole milliseconds and drops the remainder of the wait.
// The pull and the issue must be planned on that same grid.
qint64 floorMs(qint64 ns)
{
    return ns >= 0 ? ns / 1'000'000 : -((-ns + 999'999) / 1'000'000);
}

qint64 ceilMs(qint64 ns)
{
    return (ns + 999'999) / 1'000'000;
}

#ifdef Q_OS_WIN
// Windows reads the vertical blank and the refresh period from DWM. The
// presentation feedback that would report a compositor lead is not available
// there, and pace1 showed that a longer compositor lead did not reduce the
// frames that miss their vertical blank (DECISIONS.md 2026-12-04).
class WindowsDisplayTiming : public KisDisplayTiming
{
public:
    WindowsDisplayTiming()
    {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        m_frequency = frequency.QuadPart;
    }

    qint64 nowNs() const override
    {
        LARGE_INTEGER value;
        QueryPerformanceCounter(&value);
        return toNs(value.QuadPart);
    }

    bool vblank(qint64 *lastVBlankNs, qint64 *periodNs) const override
    {
        DWM_TIMING_INFO info;
        ZeroMemory(&info, sizeof(info));
        info.cbSize = sizeof(info);
        // A null window asks for the timing of the desktop composition,
        // which is the only form Windows 8 and later accept.
        if (FAILED(DwmGetCompositionTimingInfo(nullptr, &info))) return false;
        if (info.qpcRefreshPeriod == 0 || info.qpcVBlank == 0) return false;
        *lastVBlankNs = toNs(static_cast<qint64>(info.qpcVBlank));
        *periodNs = toNs(static_cast<qint64>(info.qpcRefreshPeriod));
        // x = the latest composition after the reported vertical blank and
        // y = the time since that vertical blank (negative when the report
        // names the next one), both in microseconds;
        // extra = the composition count. The measurement checks whether the
        // compositor takes frames at the vertical blank.
        KisLatencyProbe::mark("dwm_timing",
                              double(toNs(static_cast<qint64>(info.qpcCompose)) - *lastVBlankNs) / 1000.0,
                              double(nowNs() - *lastVBlankNs) / 1000.0,
                              static_cast<qint64>(info.cFrame));
        return *periodNs > 0;
    }

private:
    qint64 toNs(qint64 ticks) const
    {
        return (ticks / m_frequency) * 1'000'000'000LL +
               (ticks % m_frequency) * 1'000'000'000LL / m_frequency;
    }

    qint64 m_frequency = 1;
};
#endif

#ifdef Q_OS_ANDROID
// Android reports every vertical blank to a choreographer callback on the
// thread that posted it. A dedicated thread prepares a looper, posts a
// callback that re-posts itself, and waits on the looper; the GUI thread only
// reads the frame times. Both the callback time and nowNs() are
// CLOCK_MONOTONIC, the clock that the EGL frame timestamps use as well.
//
// API 33 and later report the compositor's deadline for the frame along with
// its frame time. The compositor takes a frame only when it is handed over
// before that deadline, which is earlier than the vertical blank; pacing to
// the blank made a late frame wait a whole refresh. The timeline functions are
// looked up at run time because the minimum SDK is 28; a device without them
// keeps the frame-time path.
class AndroidDisplayTiming : public KisDisplayTiming
{
public:
    AndroidDisplayTiming()
        : m_thread([this] { run(); })
    {
    }

    ~AndroidDisplayTiming() override
    {
        m_stop.store(true);
        if (ALooper *looper = m_looper.load()) {
            ALooper_wake(looper);
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    qint64 nowNs() const override
    {
        timespec time;
        clock_gettime(CLOCK_MONOTONIC, &time);
        return qint64(time.tv_sec) * 1'000'000'000LL + time.tv_nsec;
    }

    bool vblank(qint64 *lastVBlankNs, qint64 *periodNs) const override
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        qint64 gridNs = 0;
        qint64 period = 0;
        if (!m_tracker.nextVBlankNs(nowNs(), &gridNs, &period)) {
            *lastVBlankNs = 0;
            *periodNs = 0;
            return false;
        }
        // The compositor's deadline replaces the vertical blank as the target
        // while the period still comes from the frame times. The pacer rounds
        // the target up its own grid, so the latest deadline anchors it.
        *lastVBlankNs = m_deadlineNs != 0 ? m_deadlineNs : gridNs;
        *periodNs = period;
        return true;
    }

    void setPaceLeadNs(qint64 leadNs) override
    {
        m_paceLeadNs.store(leadNs);
    }

private:
    using PostVsyncCallback =
        void (*)(AChoreographer *, AChoreographer_vsyncCallback, void *);
    using FrameTimeNanos = int64_t (*)(const AChoreographerFrameCallbackData *);
    using PreferredTimelineIndex = size_t (*)(const AChoreographerFrameCallbackData *);
    using TimelineDeadlineNanos =
        int64_t (*)(const AChoreographerFrameCallbackData *, size_t);
    using TimelineCount = size_t (*)(const AChoreographerFrameCallbackData *);
    using TimelineExpectedPresentationNanos =
        int64_t (*)(const AChoreographerFrameCallbackData *, size_t);

    // The frame time is nanoseconds on CLOCK_MONOTONIC. The 64-bit callback
    // entry point needs API 29, while the application still runs on API 28.
    // The older entry point takes a long, which is 64 bits on the arm64-v8a
    // and x86_64 ABIs that this build ships, so the time keeps its width there.
#if __ANDROID_API__ >= 29
    using FrameTime = int64_t;
    static constexpr auto postFrameCallback = AChoreographer_postFrameCallback64;
#else
    using FrameTime = long;
    static constexpr auto postFrameCallback = AChoreographer_postFrameCallback;
#endif

    static void frameCallback(FrameTime frameTimeNanos, void *data)
    {
        auto *self = static_cast<AndroidDisplayTiming *>(data);
        // x = the Choreographer frame time (a vertical blank) in nanoseconds,
        // the clock that the display timestamps and the ink probe use.
        KisLatencyProbe::mark("android_vsync", double(frameTimeNanos), 0, 0);
        {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            self->m_tracker.addFrameTimeNs(frameTimeNanos);
        }
        if (!self->m_stop.load()) {
            postFrameCallback(self->m_choreographer, frameCallback, self);
        }
    }

    static qint64 medianNs(QVector<qint64> samples)
    {
        const int index = samples.size() / 2;
        std::nth_element(samples.begin(), samples.begin() + index, samples.end());
        return samples.at(index);
    }

    static void vsyncCallback(const AChoreographerFrameCallbackData *callbackData,
                              void *data)
    {
        auto *self = static_cast<AndroidDisplayTiming *>(data);
        const int64_t frameTimeNs = self->m_frameTimeNanos(callbackData);
        size_t index = self->m_preferredTimelineIndex(callbackData);
        if (self->m_earliestTimeline && self->m_timelineCount) {
            // A frame can still meet a deadline that is at least the paint
            // budget and the margin after now. Choreographer reports several
            // timelines; taking the earliest of those deadlines targets the
            // refresh one period before the preferred one when the preferred
            // deadline is still out of reach.
            const size_t count = self->m_timelineCount(callbackData);
            QVarLengthArray<qint64, 8> deadlines(static_cast<int>(count));
            for (size_t timeline = 0; timeline < count; ++timeline) {
                deadlines[int(timeline)] =
                    self->m_timelineDeadlineNanos(callbackData, timeline);
            }
            const qint64 readyNs = self->nowNs() + self->m_paceLeadNs.load();
            index = size_t(earliestDeadlineIndex(deadlines.constData(), int(count),
                                                 readyNs, int(index)));
        }
        const int64_t deadlineNs = self->m_timelineDeadlineNanos(callbackData, index);
        const int64_t expectedNs = self->m_timelineExpectedNanos
            ? self->m_timelineExpectedNanos(callbackData, index)
            : 0;
        // x = the chosen timeline index, y = its deadline and extra = its
        // expected presentation time, both in nanoseconds.
        KisLatencyProbe::mark("android_frame_timeline", double(index),
                              double(deadlineNs), expectedNs);
        // x = the Choreographer frame time (a vertical blank) in nanoseconds,
        // the clock that the front-buffer scan estimate reads.
        KisLatencyProbe::mark("android_vsync", double(frameTimeNs), 0, 0);
        bool logLead = false;
        qint64 leadNs = 0;
        {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            self->m_tracker.addFrameTimeNs(frameTimeNs);
            if (deadlineNs > frameTimeNs) {
                self->m_deadlineNs = deadlineNs;
                if (!self->m_deadlineLeadLogged) {
                    self->m_deadlineLeads.append(deadlineNs - frameTimeNs);
                    if (self->m_deadlineLeads.size() >= deadlineLeadSamples) {
                        leadNs = medianNs(self->m_deadlineLeads);
                        self->m_deadlineLeadLogged = true;
                        logLead = true;
                    }
                }
            }
        }
        if (logLead) {
            qInfo().noquote()
                << QStringLiteral("Canvas pacer deadline lead: %1 ms")
                       .arg(double(leadNs) / 1'000'000.0, 0, 'f', 2);
        }
        if (!self->m_stop.load()) {
            self->m_postVsyncCallback(self->m_choreographer, vsyncCallback, self);
        }
    }

    void run()
    {
        ALooper *looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
        m_looper.store(looper);
        if (!looper || m_stop.load()) return;

        m_choreographer = AChoreographer_getInstance();
        if (!m_choreographer || m_stop.load()) return;

        m_postVsyncCallback = reinterpret_cast<PostVsyncCallback>(
            dlsym(RTLD_DEFAULT, "AChoreographer_postVsyncCallback"));
        m_frameTimeNanos = reinterpret_cast<FrameTimeNanos>(
            dlsym(RTLD_DEFAULT, "AChoreographerFrameCallbackData_getFrameTimeNanos"));
        m_preferredTimelineIndex = reinterpret_cast<PreferredTimelineIndex>(
            dlsym(RTLD_DEFAULT,
                  "AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex"));
        m_timelineDeadlineNanos = reinterpret_cast<TimelineDeadlineNanos>(
            dlsym(RTLD_DEFAULT,
                  "AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos"));
        m_timelineCount = reinterpret_cast<TimelineCount>(
            dlsym(RTLD_DEFAULT,
                  "AChoreographerFrameCallbackData_getFrameTimelinesLength"));
        m_timelineExpectedNanos = reinterpret_cast<TimelineExpectedPresentationNanos>(
            dlsym(RTLD_DEFAULT,
                  "AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos"));
        m_earliestTimeline =
            KisL1Switches::androidFrameTimeline() == QLatin1String("earliest");

        if (m_postVsyncCallback && m_frameTimeNanos && m_preferredTimelineIndex &&
            m_timelineDeadlineNanos) {
            m_postVsyncCallback(m_choreographer, vsyncCallback, this);
        } else {
            postFrameCallback(m_choreographer, frameCallback, this);
        }
        while (!m_stop.load()) {
            ALooper_pollOnce(-1, nullptr, nullptr, nullptr);
        }
    }

    // Declared before m_thread: the thread reads them from its first turn.
    std::atomic<bool> m_stop{false};
    std::atomic<ALooper *> m_looper{nullptr};
    // The paint budget and margin that the pacer must leave before a target.
    // The GUI thread updates it; the callback thread reads it.
    std::atomic<qint64> m_paceLeadNs{0};
    AChoreographer *m_choreographer = nullptr;
    // Set by run() on the callback thread before the first callback.
    PostVsyncCallback m_postVsyncCallback = nullptr;
    FrameTimeNanos m_frameTimeNanos = nullptr;
    PreferredTimelineIndex m_preferredTimelineIndex = nullptr;
    TimelineDeadlineNanos m_timelineDeadlineNanos = nullptr;
    TimelineCount m_timelineCount = nullptr;
    TimelineExpectedPresentationNanos m_timelineExpectedNanos = nullptr;
    bool m_earliestTimeline = false;
    mutable std::mutex m_mutex;
    KisFramePeriodTracker m_tracker;
    qint64 m_deadlineNs = 0;
    QVector<qint64> m_deadlineLeads;
    bool m_deadlineLeadLogged = false;
    std::thread m_thread;
};
#endif

// A refresh grid with the period from LIBREPAINT_FRAME_PACING_TEST_PERIOD_US
// on the steady clock. Memory checkers on the development host use it to cover
// the paced canvas on platforms whose display timing is not read yet. Remove
// it when every platform reads its display timing.
class TestDisplayTiming : public KisDisplayTiming
{
public:
    explicit TestDisplayTiming(qint64 periodNs)
        : m_periodNs(periodNs)
    {
    }

    qint64 nowNs() const override
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    bool vblank(qint64 *lastVBlankNs, qint64 *periodNs) const override
    {
        const qint64 now = nowNs();
        *lastVBlankNs = now - now % m_periodNs + m_periodNs;
        *periodNs = m_periodNs;
        return true;
    }

private:
    const qint64 m_periodNs;
};
}

int earliestDeadlineIndex(const qint64 *deadlineNs, int count, qint64 readyNs,
                          int fallback)
{
    int chosen = -1;
    for (int index = 0; index < count; ++index) {
        if (deadlineNs[index] <= readyNs) continue;
        if (chosen < 0 || deadlineNs[index] < deadlineNs[chosen]) chosen = index;
    }
    return chosen >= 0 ? chosen : fallback;
}

LatchBacklogDecision judgeLatchBacklog(qint64 latchNs, qint64 deadlineNs,
                                       qint64 periodNs)
{
    LatchBacklogDecision decision;
    decision.delayNs = latchNs - deadlineNs;
    decision.backlog = periodNs > 0 && decision.delayNs * 2 > periodNs;
    return decision;
}

void KisFramePeriodTracker::addFrameTimeNs(qint64 frameTimeNs)
{
    if (m_hasFrame) {
        const qint64 difference = frameTimeNs - m_lastFrameNs;
        if (difference > 0) {
            const qint64 median = medianPeriodNs();
            if (m_periods.isEmpty() || difference * 2 <= median * 3) {
                if (m_periods.size() >= SampleWindow) m_periods.removeFirst();
                m_periods.append(difference);
            }
        }
    }
    // A skipped frame's time is still a vertical blank, so the phase follows
    // the newest callback even when its difference stays out of the median.
    m_lastFrameNs = frameTimeNs;
    m_hasFrame = true;
}

bool KisFramePeriodTracker::nextVBlankNs(qint64 nowNs, qint64 *vBlankNs,
                                         qint64 *periodNs) const
{
    if (m_periods.size() < MinimumSamples) return false;
    const qint64 period = medianPeriodNs();
    if (period <= 0) return false;

    qint64 steps = 0;
    if (nowNs > m_lastFrameNs) {
        const qint64 distance = nowNs - m_lastFrameNs;
        steps = distance / period;
        if (steps * period < distance) steps++;
    }
    *vBlankNs = m_lastFrameNs + steps * period;
    *periodNs = period;
    return true;
}

int KisFramePeriodTracker::sampleCount() const
{
    return m_periods.size();
}

qint64 KisFramePeriodTracker::medianPeriodNs() const
{
    if (m_periods.isEmpty()) return 0;
    QVector<qint64> sorted = m_periods;
    const int index = sorted.size() / 2;
    std::nth_element(sorted.begin(), sorted.begin() + index, sorted.end());
    return sorted.at(index);
}

KisDisplayTiming::~KisDisplayTiming() = default;

bool KisDisplayTiming::allowsMultiplePresentsPerVBlank() const
{
    return false;
}

std::unique_ptr<KisDisplayTiming> KisDisplayTiming::createForPlatform(
    std::function<QWindow *()> window)
{
    Q_UNUSED(window);
    const int testPeriodUs = qEnvironmentVariableIntValue("LIBREPAINT_FRAME_PACING_TEST_PERIOD_US");
    if (testPeriodUs > 0) {
        return std::make_unique<TestDisplayTiming>(qint64(testPeriodUs) * 1000);
    }
#ifdef Q_OS_WIN
    std::unique_ptr<KisDisplayTiming> timing(new WindowsDisplayTiming());
    qint64 vblank = 0;
    qint64 period = 0;
    if (timing->vblank(&vblank, &period)) return timing;
#elif defined(Q_OS_IOS) || defined(Q_OS_MACOS)
    if (std::unique_ptr<KisDisplayTiming> timing =
            KisAppleDisplayTiming::create(std::move(window))) {
        return timing;
    }
#endif
#ifdef Q_OS_ANDROID
    // AChoreographer callbacks arrive after the first frames, so the pacer
    // draws unpaced until the tracker names a grid.
    return std::make_unique<AndroidDisplayTiming>();
#endif
    // The remaining platforms keep the unpaced canvas until their display
    // timing is read (Core Video display link). Linux Wayland keeps it
    // unpaced: waiting for the compositor's frame callback or pacer target
    // added about one refresh (Issue #108, 2026-12-07), and drawing as soon
    // as input arrives is the fastest path there.
    return nullptr;
}

KisCanvasFramePacer::KisCanvasFramePacer(std::unique_ptr<KisDisplayTiming> timing,
                                         qint64 marginNs,
                                         bool eagerStroke,
                                         bool strokeKeepAlive,
                                         QObject *parent)
    : QObject(parent)
    , m_timing(std::move(timing))
    , m_marginNs(marginNs)
    , m_eagerStroke(eagerStroke)
    , m_strokeKeepAlive(strokeKeepAlive)
#ifdef Q_OS_ANDROID
    , m_frontBuffer(KisL1Switches::androidFrontBuffer())
#else
    // The front buffer issues the canvas update from the brush line itself.
    // Android's switch defaults to on; the other builds keep the deadline
    // path so that their drawing stays as it was before the switch.
    , m_frontBuffer(false)
#endif
{
    for (QTimer *timer : {&m_pullTimer, &m_issueTimer}) {
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
    }
    m_pickupTimer.setSingleShot(true);
    m_pickupTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_pullTimer, &QTimer::timeout, this, &KisCanvasFramePacer::onPullTimer);
    connect(&m_issueTimer, &QTimer::timeout, this, &KisCanvasFramePacer::onIssueTimer);
    connect(&m_pickupTimer, &QTimer::timeout, this, &KisCanvasFramePacer::onPickupTimer);

    // A pull wake is timer lateness only when the GUI thread was idle in the
    // event loop at the pull's deadline. The dispatcher brackets its wait with
    // aboutToBlock and awake on Windows, glib and CoreFoundation, so two
    // timestamps tell whether the thread was waiting at the deadline and
    // whether any event processing ran between the deadline and the wake.
    // The timestamps cost one clock read per event loop turn; the recorded
    // latency marks are present only in measurement builds, and the thread's
    // CPU time needs an OS call per check.
    if (QAbstractEventDispatcher *dispatcher = QAbstractEventDispatcher::instance()) {
        connect(dispatcher, &QAbstractEventDispatcher::aboutToBlock, this,
                &KisCanvasFramePacer::noteEventLoopBlocked);
        connect(dispatcher, &QAbstractEventDispatcher::awake, this,
                &KisCanvasFramePacer::noteEventLoopWoke);
    }

    KisFramePullClock *clock = KisFramePullClock::instance();
    clock->addPacingCanvas();
    connect(clock, &KisFramePullClock::strokesBecameActive, this, &KisCanvasFramePacer::schedule);
    connect(clock, &KisFramePullClock::eagerPullRequested, this,
            &KisCanvasFramePacer::onEagerPullRequested);
    // With the front buffer, the end of a brush line must paint the canvas
    // back into the back buffer even when the stroke left no pending update.
    // The other builds take their frames from the deadline path alone.
    connect(clock, &KisFramePullClock::brushStrokesBecameInactive, this,
            [this] {
                if (!m_frontBuffer) return;
                requestFrame();
            });
#ifdef Q_OS_ANDROID
    // The compositor reports the latch time through
    // eglGetFrameTimestampsANDROID one or two refreshes after the swap. The
    // pacer learns the frame id when the canvas composes and judges the latch
    // afterwards from that reported time.
    m_composingFrameIdHandler = &KisAndroidPresentationProbe::reservedFrameId;
    m_latchSampleHandler = [](LatchSample *sample) {
        KisAndroidPresentationProbe::LatchTime latch;
        if (!KisAndroidPresentationProbe::latestLatchTime(&latch)) return false;
        sample->frameId = latch.frameId;
        sample->latchNs = latch.latchNs;
        return true;
    };
    m_gpuBudget = true;
    m_renderCompleteSampleHandler = [](RenderCompleteSample *sample) {
        KisAndroidPresentationProbe::RenderComplete complete;
        if (!KisAndroidPresentationProbe::latestRenderComplete(&complete)) {
            return false;
        }
        sample->frameId = complete.frameId;
        sample->renderCompleteNs = complete.renderCompleteNs;
        return true;
    };
#endif
}

KisCanvasFramePacer::~KisCanvasFramePacer()
{
    KisFramePullClock::instance()->removePacingCanvas();
}

std::unique_ptr<KisCanvasFramePacer> KisCanvasFramePacer::createForPlatform(
    std::function<QWindow *()> window)
{
    if (KisL1Switches::framePacing() == 0) return nullptr;

    std::unique_ptr<KisDisplayTiming> timing =
        KisDisplayTiming::createForPlatform(std::move(window));
    if (!timing) return nullptr;

    const int marginUs = KisL1Switches::framePacingMarginUs();
    const qint64 marginNs = marginUs >= 0 ? qint64(marginUs) * 1000 : defaultMarginNs;
    return std::make_unique<KisCanvasFramePacer>(std::move(timing), marginNs,
                                                 KisL1Switches::framePacingEagerStroke(),
                                                 KisL1Switches::strokeKeepAlive());
}

void KisCanvasFramePacer::requestFrame()
{
    m_pending = true;
    if (m_frontBuffer && KisFramePullClock::instance()->brushStrokes() > 0) {
        issueFrontBufferFrame();
        return;
    }
    schedule();
}

void KisCanvasFramePacer::requestProjectionPickup()
{
    if (!m_projectionPickupHandler) return;
    if (m_pickupTimer.isActive()) return;
    m_pickupTimer.start(0);
}

void KisCanvasFramePacer::setProjectionPickupHandler(std::function<bool()> handler)
{
    m_projectionPickupHandler = std::move(handler);
}

void KisCanvasFramePacer::setLatchSampleHandler(
    std::function<bool(LatchSample *)> handler)
{
    m_latchSampleHandler = std::move(handler);
}

void KisCanvasFramePacer::setComposingFrameIdHandler(
    std::function<quint64()> handler)
{
    m_composingFrameIdHandler = std::move(handler);
}

void KisCanvasFramePacer::setRenderCompleteSampleHandler(
    std::function<bool(RenderCompleteSample *)> handler)
{
    m_renderCompleteSampleHandler = std::move(handler);
}

void KisCanvasFramePacer::setGpuBudgetForTest(bool enabled)
{
    m_gpuBudget = enabled;
}

void KisCanvasFramePacer::setFrontBufferForTest(bool enabled)
{
    m_frontBuffer = enabled;
}

void KisCanvasFramePacer::notifyProjectionUpdated()
{
    if (!m_pullTimeNs) return;

    // The time from the pull to the projection is the stroke budget, whichever
    // pickup found the update. A wait of a full refresh or more means the pull
    // missed this frame and must not inflate the budget.
    const qint64 now = m_timing->nowNs();
    const qint64 elapsed = now - m_pullTimeNs;
    m_pullTimeNs = 0;
    if (m_periodNs <= 0 || elapsed < m_periodNs) {
        addSample(m_strokeSamples, elapsed);
    }

    // An eager pull wrote its dabs before the pull timer. The frame keeps the
    // issue time that the schedule chose; issuing here would put two frames
    // into one refresh.
    const bool eagerPull = m_pullIsEager;
    m_pullIsEager = false;

    if (!eagerPull && m_pending && m_pulledForNs == m_targetVBlankNs &&
        m_issuedForNs != m_targetVBlankNs) {
        issue(ProjectionAfterPull);
    }

    if (m_eagerPending) {
        // Points that arrived while this update ran get one update after it,
        // outside the pickup that delivered this one.
        QTimer::singleShot(0, this, &KisCanvasFramePacer::startPendingEager);
    }
}

void KisCanvasFramePacer::notifyFrameComposing()
{
    if (!m_issueTimeNs) return;

    const qint64 now = m_timing->nowNs();
    const qint64 elapsed = now - m_issueTimeNs;
    const qint64 issueNs = m_issueTimeNs;
    m_issueTimeNs = 0;
    // The compositor latches this frame at the FrameTimeline deadline it aimed
    // at, or later when the swap came after it. Keep the deadline under the
    // frame id; the probe reports the latch time one or two refreshes later.
    if (m_composingFrameIdHandler) {
        const quint64 frameId = m_composingFrameIdHandler();
        if (frameId != 0) {
            m_lastComposedFrameId = frameId;
            recordFrameTiming(frameId, m_issueDeadlineNs, issueNs);
        }
    }
    if (m_periodNs <= 0 || elapsed < m_periodNs) {
        addSample(m_paintSamples, elapsed);
    }

    // The flip path reports the GPU completion after this call. When that
    // stops arriving, two composing frames mean the session fell back to WGL
    // and the composing samples describe the paint again. The Android GPU
    // budget takes its samples from the presentation probe, so the composing
    // frames do not mean that the samples stopped.
    if (!m_gpuBudget && ++m_composingSinceGpu >= 2) {
        m_gpuSamples.clear();
    }
}

void KisCanvasFramePacer::notifyFrameSkipped()
{
    // The issued frame was not shown. Keep the update for a later blank;
    // no paint sample is due for a frame that the display never took.
    m_pending = true;
    m_issueTimeNs = 0;
    if (m_issuing) {
        // issue() re-plans after the issueRequested handlers return.
        return;
    }
    schedule();
}

void KisCanvasFramePacer::notifyFrameGpuDone(qint64 ns)
{
    m_composingSinceGpu = 0;
    if (ns <= 0) return;
    if (m_periodNs > 0 && ns >= m_periodNs) return;
    addSample(m_gpuSamples, ns);
}

qint64 KisCanvasFramePacer::paintBudgetNs() const
{
    // A GPU completion includes the work after the composing sample, so once
    // these samples exist they replace the composing samples as the budget.
    if (!m_gpuSamples.isEmpty()) {
        return upperSample(m_gpuSamples, initialPaintBudgetNs, minimumBudgetNs);
    }
    return upperSample(m_paintSamples, initialPaintBudgetNs, minimumBudgetNs);
}

qint64 KisCanvasFramePacer::strokeBudgetNs() const
{
    return upperSample(m_strokeSamples, initialStrokeBudgetNs, minimumBudgetNs);
}

qint64 KisCanvasFramePacer::pullLeadNs() const
{
    // The samples are clamped at zero: an early wake shortens no budget. A
    // wake with GUI work at the deadline (2026-12-07 inkana1: P90 1.60 ms
    // against 0.72 ms for timer-only wakes) measures that work, not the
    // timer, and would hold the pull earlier than the timer needs.
    QVector<qint64> timerOnly;
    timerOnly.reserve(m_pullWakeSamples.size());
    for (const PullWakeSample &sample : m_pullWakeSamples) {
        if (sample.timerOnly) timerOnly.append(sample.latenessNs);
    }
    if (timerOnly.isEmpty()) return 0;
    const int index = std::min<int>(timerOnly.size() - 1,
                                    int(timerOnly.size() * budgetQuantile));
    std::nth_element(timerOnly.begin(), timerOnly.begin() + index,
                     timerOnly.end());
    return std::min(maximumPullLeadNs, timerOnly.at(index));
}

int KisCanvasFramePacer::pullLeadSamples() const
{
    return timerOnlySampleCount();
}

int KisCanvasFramePacer::timerOnlySampleCount() const
{
    return int(std::count_if(m_pullWakeSamples.cbegin(), m_pullWakeSamples.cend(),
                             [](const PullWakeSample &sample) {
                                 return sample.timerOnly;
                             }));
}

void KisCanvasFramePacer::addPullWakeSample(qint64 latenessNs, bool timerOnly)
{
    if (m_pullWakeSamples.size() >= sampleWindow) m_pullWakeSamples.removeFirst();
    m_pullWakeSamples.append({latenessNs, timerOnly});
}

void KisCanvasFramePacer::noteEventLoopBlocked()
{
    m_loopBlockedAtNs = m_timing->nowNs();
    m_loopWokeAtNs = 0;
    KisLatencyProbe::mark("event_loop_blocked", 0, 0, 0);
}

void KisCanvasFramePacer::noteEventLoopWoke()
{
    // The dispatcher also emits awake at the start of every processEvents
    // call; keep the first awake after a block as the wait's end.
    if (m_loopBlockedAtNs != 0 && m_loopWokeAtNs == 0) {
        m_loopWokeAtNs = m_timing->nowNs();
        KisLatencyProbe::mark("event_loop_woke",
                              double(m_loopWokeAtNs - m_loopBlockedAtNs) / 1'000'000.0,
                              0, 0);
    }
}

bool KisCanvasFramePacer::eventLoopIdleAt(qint64 deadlineNs) const
{
    if (m_loopBlockedAtNs == 0 || deadlineNs < m_loopBlockedAtNs) return false;
    // A dispatcher that reports the end of its wait also tells that GUI work
    // ran between the deadline and the wake (Windows, glib, CoreFoundation).
    // The plain UNIX dispatcher emits awake only before its wait, so there the
    // wait start alone decides.
    if (m_loopWokeAtNs != 0 && m_loopWokeAtNs < deadlineNs) return false;
    return true;
}

qint64 KisCanvasFramePacer::lastIssuedVBlankNs() const
{
    return m_issuedForNs;
}

qint64 KisCanvasFramePacer::frameDeadlineNs(quint64 frameId) const
{
    for (auto it = m_frameDeadlines.crbegin(); it != m_frameDeadlines.crend(); ++it) {
        if (it->frameId == frameId) return it->deadlineNs;
        if (it->frameId < frameId) break;
    }
    return 0;
}

void KisCanvasFramePacer::recordFrameTiming(quint64 frameId, qint64 deadlineNs,
                                           qint64 issueNs)
{
    if (m_frameDeadlines.size() >= frameDeadlineWindow) {
        m_frameDeadlines.removeFirst();
    }
    m_frameDeadlines.append(FrameDeadline{frameId, deadlineNs, issueNs});
}

qint64 KisCanvasFramePacer::frameIssueNs(quint64 frameId) const
{
    for (auto it = m_frameDeadlines.crbegin(); it != m_frameDeadlines.crend(); ++it) {
        if (it->frameId == frameId) return it->issueNs;
        if (it->frameId < frameId) break;
    }
    return 0;
}

void KisCanvasFramePacer::sampleRenderComplete()
{
    if (!m_gpuBudget || !m_renderCompleteSampleHandler) return;

    RenderCompleteSample sample;
    if (!m_renderCompleteSampleHandler(&sample)) return;
    if (sample.frameId == 0 || sample.frameId <= m_lastRenderCompleteFrameId) return;

    const qint64 issueNs = frameIssueNs(sample.frameId);
    if (issueNs <= 0) return;
    const qint64 elapsed = sample.renderCompleteNs - issueNs;
    if (elapsed < 0) return;
    m_lastRenderCompleteFrameId = sample.frameId;
    if (m_periodNs > 0 && elapsed >= m_periodNs) return;
    addSample(m_gpuSamples, elapsed);
    m_composingSinceGpu = 0;
}

bool KisCanvasFramePacer::judgeNewestLatch(quint64 *frameId, qint64 *delayNs,
                                           bool *backlog)
{
    if (!m_latchSampleHandler || m_periodNs <= 0) return false;

    LatchSample sample;
    if (!m_latchSampleHandler(&sample)) return false;
    if (sample.frameId == 0 || sample.frameId <= m_lastJudgedFrameId) {
        return false;
    }
    const qint64 deadlineNs = frameDeadlineNs(sample.frameId);
    if (deadlineNs <= 0) return false;

    const LatchBacklogDecision decision =
        judgeLatchBacklog(sample.latchNs, deadlineNs, m_periodNs);
    m_lastJudgedFrameId = sample.frameId;
    *frameId = sample.frameId;
    *delayNs = decision.delayNs;
    *backlog = decision.backlog;
    return true;
}

qint64 KisCanvasFramePacer::lastPullPlannedNs() const
{
    return m_pullTimer.isActive() ? m_pullDeadlineNs : 0;
}

qint64 KisCanvasFramePacer::planPullDelayMs(qint64 issueFireNs, qint64 nowNs,
                                            qint64 strokeBudgetNs, qint64 leadNs)
{
    // The issue timer also drops the sub-millisecond remainder of its wait, so
    // plan the pull from the time the issue really fires. A negative delay
    // means that fire leaves too few whole milliseconds for the budget and the
    // lead, so the target must move.
    return floorMs(issueFireNs - nowNs - strokeBudgetNs - leadNs);
}

qint64 KisCanvasFramePacer::planPullNs(qint64 issueFireNs, qint64 nowNs,
                                       qint64 strokeBudgetNs, qint64 leadNs)
{
    const qint64 delayMs =
        planPullDelayMs(issueFireNs, nowNs, strokeBudgetNs, leadNs);
    // The target selection keeps the issue far enough ahead for the budget and
    // the lead; the re-plan path moves the target when the delay goes below 0.
    Q_ASSERT(delayMs >= 0);
    return nowNs + delayMs * 1'000'000;
}

void KisCanvasFramePacer::schedule()
{
    const bool strokesActive = KisFramePullClock::instance()->activeStrokes() > 0;
    if (!m_pending && !strokesActive) return;

    sampleRenderComplete();

    const qint64 now = m_timing->nowNs();
    const qint64 pullLead = pullLeadNs();

    // On a platform that takes several presents within one refresh, a hover
    // frame does not wait for the vertical blank or for the blank's review of
    // an earlier issue: it goes out at once and is still recorded for the
    // blank ahead, so a stroke starting in the same refresh does not issue
    // twice for it. Windows keeps the one-issue-per-refresh plan below.
    if (!strokesActive && m_pending &&
        m_timing->allowsMultiplePresentsPerVBlank()) {
        qint64 lastVBlank = 0;
        qint64 period = 0;
        if (!m_timing->vblank(&lastVBlank, &period)) {
            issue(NoDisplayTiming);
            return;
        }
        m_periodNs = period;
        const qint64 distance = now - lastVBlank;
        qint64 steps = distance / period;
        if (steps * period <= distance) steps++;
        m_targetVBlankNs = lastVBlank + steps * period;
        m_issueAtNs = now;
        m_issueFireNs = now;
        markArm(now, steps);
        issue(NoActiveStroke);
        return;
    }

    // The issue may already be armed for a blank chosen while no stroke was
    // active, or while the stroke budget was smaller. Keep that target only
    // when its pull still leaves the budget on the timers' whole-millisecond
    // grid; otherwise arm the pull now, and move the target to the next blank
    // when the issue has too few whole milliseconds left for the budget. One
    // refresh still gets at most one issue.
    if (m_issueTimer.isActive()) {
        if (!strokesActive || m_pulledForNs == m_targetVBlankNs) return;
        const qint64 armedStrokeBudget =
            std::min(strokeBudgetNs(), m_periodNs / 2);
        const qint64 pullDelayMs = planPullDelayMs(m_issueFireNs, now,
                                                   armedStrokeBudget, pullLead);
        const qint64 plannedPullAt = m_issueAtNs - armedStrokeBudget - pullLead;
        if (m_pullTimer.isActive() && pullDelayMs >= 0 &&
            plannedPullAt >= m_pullPlannedNs) {
            return;
        }
        if (pullDelayMs < 0) {
            if (m_issueFireNs > now) {
                // The pull's deadline has passed but the issue still fires
                // ahead. Pull now and keep the armed target: an input that
                // runs schedule() after the deadline would otherwise move the
                // target on every arrival, and a stream of them would keep
                // both the pull and the issue from firing (2026-12-09,
                // ipadstall1). The iPad measured no 50 to 1000 ms gap in the
                // issue stream with this path and 138 such gaps without it
                // (2026-12-10, ipadstall5).
                m_pullTimer.stop();
                pullFrame(true);
                return;
            }
            m_issueTimer.stop();
        } else {
            m_pullPlannedNs = plannedPullAt;
            m_pullDeadlineNs = now + pullDelayMs * 1'000'000;
            m_pullLeadAppliedNs = pullLead;
            markArm(now, -1);
            armTimer(m_pullTimer, m_pullDeadlineNs, now);
            return;
        }
    }

    // The pacer reserves the paint budget and the margin before its target.
    // Android reads several compositor deadlines per callback and targets the
    // earliest one that still leaves this time. The period from the previous
    // schedule bounds the paint budget as below.
    const qint64 paintFitNs = m_periodNs > 0
        ? std::min(paintBudgetNs(), m_periodNs * 3 / 4)
        : paintBudgetNs();
    m_timing->setPaceLeadNs(paintFitNs + m_marginNs);

    qint64 lastVBlank = 0;
    qint64 period = 0;
    if (!m_timing->vblank(&lastVBlank, &period)) {
        if (m_pending) issue(NoDisplayTiming);
        return;
    }
    m_periodNs = period;

    const qint64 paintBudget = std::min(paintBudgetNs(), period * 3 / 4);
    const qint64 strokeBudget = std::min(strokeBudgetNs(), period / 2);

    // The first vertical blank that leaves time for the paint and the margin,
    // and never a second update for a refresh that already has one. While a
    // stroke is active, the chosen blank must also leave the stroke update its
    // budget and the pull its recent timer lateness before the issue: a
    // schedule that runs late in a refresh would otherwise target a blank
    // whose pull time is already past, and the pull would fire just before
    // the issue (2026-12-06: 72.5 % of the remaining late ink frames). The
    // timers drop the sub-millisecond remainder of the pull's and the issue's
    // waits, so the blank must leave the budget and the lead rounded up to
    // whole milliseconds.
    qint64 earliest = now + paintBudget + m_marginNs;
    if (m_skippedBlankNs) {
        // The held update stays pending; its previous buffer is consumed at
        // the blank whose issue was held, so the update aims at the following
        // blank.
        earliest = std::max(earliest, m_skippedBlankNs + period);
        m_skippedBlankNs = 0;
    }
    if (strokesActive) {
        earliest += ceilMs(strokeBudget + pullLead) * 1'000'000;
    }
    if (m_issuedForNs) {
        earliest = std::max(earliest, m_issuedForNs + period / 2);
    }
    // The reported vertical blank is a point on the refresh grid; on
    // Windows it is usually the next one, ahead of now (2026-12-03 Surface
    // record: 1.8 to 14 ms ahead). Round up to the first grid point at or
    // after the earliest possible time.
    const qint64 distance = earliest - lastVBlank;
    qint64 steps = distance / period;
    if (steps * period < distance) steps++;
    m_targetVBlankNs = lastVBlank + steps * period;

    const qint64 issueAt = m_targetVBlankNs - paintBudget - m_marginNs;
    m_issueAtNs = issueAt;
    // armTimer() counts whole milliseconds, so the issue really fires at this
    // rounded time; the pull must leave its budget before that time.
    m_issueFireNs = now + floorMs(issueAt - now) * 1'000'000;
    markArm(now, steps);
    if (strokesActive && m_pulledForNs != m_targetVBlankNs) {
        m_pullPlannedNs = issueAt - strokeBudget - pullLead;
        m_pullDeadlineNs = planPullNs(m_issueFireNs, now, strokeBudget, pullLead);
        m_pullLeadAppliedNs = pullLead;
        armTimer(m_pullTimer, m_pullDeadlineNs, now);
    }
    armTimer(m_issueTimer, issueAt, now);
}

void KisCanvasFramePacer::onPullTimer()
{
    pullFrame(false);
}

void KisCanvasFramePacer::pullFrame(bool fromSchedule)
{
    if (KisFramePullClock::instance()->activeStrokes() <= 0) return;

    const qint64 now = m_timing->nowNs();
    m_pulledForNs = m_targetVBlankNs;
    m_pullTimeNs = now;
    m_pullIsEager = false;
    // A pull that wakes after its timer deadline leaves less than the
    // measured stroke budget before the issue; x = microseconds late and
    // extra = 1 when the GUI thread was busy at the deadline rather than
    // waiting for the timer. A pull that schedule() takes after the deadline
    // is always late, so it is recorded whatever the delay.
    const qint64 late = now - m_pullDeadlineNs;
    const bool guiBusy = late > 0 && !eventLoopIdleAt(m_pullDeadlineNs);
    // The timer-only samples this pull was planned with, before its own wake
    // adds one.
    const int leadSamples = timerOnlySampleCount();
    // Every pull feeds the lead of the next one, even when it woke early; the
    // GUI-busy ones are kept in the window for the count only.
    addPullWakeSample(std::max<qint64>(0, late), !guiBusy);
    if (fromSchedule || late > latePullThresholdNs) {
        KisLatencyProbe::mark("pacer_pull_late", double(late) / 1000.0, 0,
                              guiBusy ? 1 : 0);
    }
    // x = microseconds of the recent timer-only wake lateness this pull was
    // planned before, y = the timer-only lateness samples behind it.
    // pacer_pull keeps x, y and extra for the target distance, the paint
    // budget and the stroke budget.
    KisLatencyProbe::mark("pacer_pull_lead",
                          double(m_pullLeadAppliedNs) / 1000.0,
                          leadSamples, 0);
    // x = microseconds until the vertical blank, y = the paint budget and
    // extra = the stroke budget, both in microseconds.
    KisLatencyProbe::mark("pacer_pull",
                          double(m_targetVBlankNs - now) / 1000.0,
                          double(paintBudgetNs()) / 1000.0,
                          strokeBudgetNs() / 1000);
    KisFramePullClock::instance()->requestPull();
}

void KisCanvasFramePacer::onEagerPullRequested()
{
    if (!m_eagerStroke) return;
    if (KisFramePullClock::instance()->activeStrokes() <= 0) return;

    // The stroke start normally armed the issue. A point that arrives before
    // any frame is planned arms it now, so the deadline below is known.
    if (m_issueAtNs == 0) schedule();
    if (m_issueAtNs == 0) return;

    const qint64 now = m_timing->nowNs();
    const qint64 budget = strokeBudgetNs();
    const qint64 deadline = m_issueAtNs - budget;
    if (now > deadline) {
        // The issue is too close for the stroke update. The pull before the
        // issue takes these points, as it did before this switch.
        KisLatencyProbe::mark("pacer_eager_deferred",
                              double(now - deadline) / 1000.0,
                              double(budget) / 1000.0, 0);
        return;
    }

    if (m_pullTimeNs != 0) {
        // The projection update is still running; start one update after it.
        m_eagerPending = true;
        return;
    }

    startEagerPull(now);
}

void KisCanvasFramePacer::startPendingEager()
{
    if (!m_eagerPending) return;
    m_eagerPending = false;
    onEagerPullRequested();
}

void KisCanvasFramePacer::startEagerPull(qint64 nowNs)
{
    m_pulledForNs = m_targetVBlankNs;
    m_pullTimeNs = nowNs;
    m_pullIsEager = true;
    // x = microseconds until the target vertical blank, y = the stroke budget
    // in microseconds, both for the ink chain.
    KisLatencyProbe::mark("pacer_eager_stroke",
                          double(m_targetVBlankNs - nowNs) / 1000.0,
                          double(strokeBudgetNs()) / 1000.0, 0);
    KisFramePullClock::instance()->requestPull();
}

void KisCanvasFramePacer::onIssueTimer()
{
    if (m_pending && m_issuedForNs != m_targetVBlankNs) {
        issue(DeadlineReached);
        return;
    }
    // With the keep-alive switch on, a stroke that waits for the next input
    // still issues its current projection for the armed blank, so the display
    // path presents a frame every refresh and the next input meets a path that
    // never went idle. One refresh still gets at most one issue.
    if (m_strokeKeepAlive && m_issuedForNs != m_targetVBlankNs &&
        KisFramePullClock::instance()->activeStrokes() > 0) {
        issue(StrokeKeepAlive);
        return;
    }
    schedule();
}

bool KisCanvasFramePacer::pickupProjection(qint64 markExtra)
{
    if (!m_projectionPickupHandler) return false;
    if (!m_projectionPickupHandler()) return false;

    // extra tells where the update was taken: 0 at the event loop turn that
    // coalesces the notifications, 1 just before a frame is issued.
    KisLatencyProbe::mark("projection_pickup", 0, 0, markExtra);
    return true;
}

void KisCanvasFramePacer::onPickupTimer()
{
    if (!pickupProjection(0)) return;

    requestFrame();
    notifyProjectionUpdated();
}

void KisCanvasFramePacer::issueFrontBufferFrame()
{
    // andfront7: the update arrives while a brush stroke touches the canvas.
    // The front buffer shows what the GPU writes, so the wait for the display
    // deadline adds only delay. Take the projection that is already queued,
    // issue now, and keep the pull armed for the next refresh.
    m_issueTimer.stop();
    m_pickupTimer.stop();

    const bool tookProjection = pickupProjection(1);
    const qint64 now = m_timing->nowNs();
    m_issueDeadlineNs = 0;
    m_issueTimeNs = now;
    m_pending = false;

    if (tookProjection) {
        notifyProjectionUpdated();
    }

    // x = microseconds from now to the vertical blank the pacer was aiming
    // at, so the deadline the issue skipped stays in the record.
    KisLatencyProbe::mark("pacer_front_buffer_issue",
                          double(m_targetVBlankNs - now) / 1000.0, 0, 0);
    m_issuing = true;
    Q_EMIT issueRequested(FrontBufferContact);
    m_issuing = false;

    schedule();
}

void KisCanvasFramePacer::issue(IssueReason reason)
{
    // The presentation probe reports the composition latch time one or two
    // refreshes after the swap. Compare the newest reported latch time with
    // the FrameTimeline deadline that frame aimed at. A delay over half a
    // refresh period means the compositor still had that frame queued, so one
    // more frame leaves two buffers waiting and the next swap waits a whole
    // refresh. Hold this update for one blank, then wait for the latch time
    // of a frame swapped after the hold before holding again.
    quint64 judgedFrameId = 0;
    qint64 latchDelayNs = 0;
    bool backlog = false;
    bool judged = false;
    if (reason != NoDisplayTiming && KisL1Switches::androidLatchGate()) {
        judged = judgeNewestLatch(&judgedFrameId, &latchDelayNs, &backlog);
    }
    const bool swappedAfterHold = judgedFrameId > m_skipFrameIdFloor;
    if (judged && backlog && swappedAfterHold) {
        ++m_unlatchedSkips;
        // x = the consecutive hold this issue is, y = the issue reason,
        // extra = the latch delay of the frame that showed the backlog.
        KisLatencyProbe::mark("pacer_skip_unlatched", double(m_unlatchedSkips),
                              double(reason), latchDelayNs);
        m_skipFrameIdFloor = m_lastComposedFrameId;
        m_issueTimer.stop();
        m_pending = true;
        m_skippedBlankNs = m_targetVBlankNs;
        schedule();
        return;
    }
    m_unlatchedSkips = 0;
    m_issueTimer.stop();

    // A projection update may have reached the canvas queue after the pull
    // and before this frame; its notification may still be queued for the GUI
    // thread. Take the queue now, so the frame carries what is already there.
    m_pickupTimer.stop();
    const bool tookProjection = pickupProjection(1);

    const qint64 now = m_timing->nowNs();
    m_issueDeadlineNs = reason != NoDisplayTiming ? m_targetVBlankNs : 0;
    if (reason != NoDisplayTiming) {
        m_issuedForNs = m_targetVBlankNs;
    }
    m_issueTimeNs = now;
    m_pending = false;

    // The pre-issue pickup ends the pull wait the same way the event loop
    // pickup does, so the late update still adds its stroke budget sample.
    if (tookProjection) {
        notifyProjectionUpdated();
    }

    // x = microseconds until the vertical blank the update is meant for,
    // y = the frame id used for the latch judgement (0 when none), extra =
    // that frame's latch delay in nanoseconds (0 when none).
    KisLatencyProbe::mark("pacer_issue",
                          double(m_targetVBlankNs - now) / 1000.0,
                          judged ? double(judgedFrameId) : 0.0,
                          judged ? latchDelayNs : 0);
    m_issuing = true;
    Q_EMIT issueRequested(reason);
    m_issuing = false;

    schedule();
}

void KisCanvasFramePacer::markArm(qint64 nowNs, qint64 steps)
{
    // x = microseconds from now to the planned issue, y = to the target
    // vertical blank; extra = refreshes from the latest vertical blank, or -1
    // when the mark re-plans an issue that was already armed.
    KisLatencyProbe::mark("pacer_arm",
                          double(m_issueAtNs - nowNs) / 1000.0,
                          double(m_targetVBlankNs - nowNs) / 1000.0,
                          steps);
}

void KisCanvasFramePacer::armTimer(QTimer &timer, qint64 atNs, qint64 nowNs)
{
    // Qt timers count whole milliseconds; rounding down fires up to 1 ms
    // early, which only shortens the wait.
    const qint64 delayMs = std::max<qint64>(0, (atNs - nowNs) / 1'000'000);
    timer.start(std::chrono::milliseconds(delayMs));
}

void KisCanvasFramePacer::addSample(QVector<qint64> &samples, qint64 value)
{
    if (value < 0) return;
    if (samples.size() >= sampleWindow) samples.removeFirst();
    samples.append(value);
}

qint64 KisCanvasFramePacer::upperSample(const QVector<qint64> &samples,
                                        qint64 fallback,
                                        qint64 minimum)
{
    if (samples.isEmpty()) return fallback;
    QVector<qint64> sorted = samples;
    const int index = std::min<int>(sorted.size() - 1, int(sorted.size() * budgetQuantile));
    std::nth_element(sorted.begin(), sorted.begin() + index, sorted.end());
    return std::max(sorted[index], minimum);
}
