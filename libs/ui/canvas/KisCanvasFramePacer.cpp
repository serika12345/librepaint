/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisCanvasFramePacer.h"

#include <KisFramePullClock.h>
#include <KisL1Switches.h>
#include <KisLatencyProbe.h>

#include <QAbstractEventDispatcher>

#include <algorithm>
#include <chrono>
#include <utility>

#if defined(Q_OS_IOS) || defined(Q_OS_MACOS)
#include "KisAppleDisplayTiming.h"
#endif
#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

namespace
{
// Before the first measurements: a light frame on the base machine paints
// in about 2 ms and a light stroke reaches the projection in about 1 ms.
constexpr qint64 initialPaintBudgetNs = 3'000'000;
constexpr qint64 initialStrokeBudgetNs = 2'000'000;
constexpr qint64 minimumBudgetNs = 500'000;
constexpr int sampleWindow = 32;
// The pull and the issue budgets take the 90th percentile of the recent
// samples, so one slow frame in ten may miss its refresh.
constexpr double budgetQuantile = 0.9;
// Default distance between the expected end of the paint and the vertical
// blank. The margin stays fixed at 1 ms: learning it from late frames raised
// the hover median by 2.4 ms and the ink median by 4.2 ms on the Surface
// (DECISIONS.md, 2026-12-04). Removing the fixed margin belongs to phase L4,
// "固定値の整理", of Issue #108, after the delay work is verified in every
// environment; this change keeps the value and the method.
// LIBREPAINT_FRAME_PACING_MARGIN_US overrides it for measurements.
constexpr qint64 defaultMarginNs = 1'000'000;
// A pull that wakes this much later than planned may no longer leave the
// stroke update its budget before the issue; record it for the measurement.
constexpr qint64 latePullThresholdNs = 500'000;
// The pull is planned earlier by the 90th percentile of its recent wake
// lateness so the timer's own delay does not eat the stroke budget. A wake
// later than this is not timer lateness but GUI work before the pull.
constexpr qint64 maximumPullLeadNs = 2'000'000;
// The interop lock of the flip back buffer took P50 2.27 ms on the Surface
// (2026-12-07 audit), so the preparation wake that locks it is planned this
// long before the issue. The lock itself falls back into the issue when the
// preparation wake was too late, so a short lead costs a frame none.
// TODO(perf): replace the fixed lead with the upper quantile of the measured
// lock duration once dxgi_lock records the early and the in-issue cases
// separately in the measurement logs.
constexpr qint64 prepareLeadNs = 3'000'000;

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

KisDisplayTiming::~KisDisplayTiming() = default;

bool KisDisplayTiming::allowsMultiplePresentsPerVBlank() const
{
    return false;
}

std::unique_ptr<KisDisplayTiming> KisDisplayTiming::createForPlatform()
{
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
            KisAppleDisplayTiming::create({})) {
        return timing;
    }
#endif
    // Other platforms keep the unpaced canvas.
    return nullptr;
}

KisCanvasFramePacer::KisCanvasFramePacer(std::unique_ptr<KisDisplayTiming> timing,
                                         qint64 marginNs,
                                         QObject *parent)
    : QObject(parent)
    , m_timing(std::move(timing))
    , m_marginNs(marginNs)
    , m_onsetBudgetEnabled(
          qEnvironmentVariableIntValue("LIBREPAINT_PACER_ONSET_BUDGET") == 1)
{
    for (QTimer *timer : {&m_pullTimer, &m_issueTimer, &m_prepareTimer}) {
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
    }
    m_pickupTimer.setSingleShot(true);
    m_pickupTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_pullTimer, &QTimer::timeout, this, &KisCanvasFramePacer::onPullTimer);
    connect(&m_issueTimer, &QTimer::timeout, this, &KisCanvasFramePacer::onIssueTimer);
    connect(&m_pickupTimer, &QTimer::timeout, this, &KisCanvasFramePacer::onPickupTimer);
    connect(&m_prepareTimer, &QTimer::timeout, this, &KisCanvasFramePacer::onPrepareTimer);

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
}

KisCanvasFramePacer::~KisCanvasFramePacer()
{
    KisFramePullClock::instance()->removePacingCanvas();
}

std::unique_ptr<KisCanvasFramePacer> KisCanvasFramePacer::createForPlatform()
{
    if (KisL1Switches::framePacing() == 0) return nullptr;

    std::unique_ptr<KisDisplayTiming> timing =
        KisDisplayTiming::createForPlatform();
    if (!timing) return nullptr;

    const int marginUs = KisL1Switches::framePacingMarginUs();
    const qint64 marginNs = marginUs >= 0 ? qint64(marginUs) * 1000 : defaultMarginNs;
    return std::make_unique<KisCanvasFramePacer>(std::move(timing), marginNs);
}

void KisCanvasFramePacer::requestFrame()
{
    m_pending = true;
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

void KisCanvasFramePacer::setIssuePreparationHandler(std::function<void()> handler)
{
    m_issuePreparationHandler = std::move(handler);
    if (!m_issuePreparationHandler) {
        m_prepareTimer.stop();
    }
}

void KisCanvasFramePacer::notifyProjectionUpdated()
{
    if (!m_pullTimeNs) return;

    // The time from the pull to the projection is the stroke budget, whichever
    // pickup found the update. A wait of a full refresh or more means the pull
    // missed this frame and must not inflate the budget.
    const qint64 now = m_timing->nowNs();
    const qint64 elapsed = now - m_pullTimeNs;
    const bool onset = m_pullPendingOnset;
    m_pullTimeNs = 0;
    m_pullUpdated = true;
    if (m_periodNs <= 0 || elapsed < m_periodNs) {
        // While the switch is off every update feeds the stroke budget, as
        // before it. With it on, the onset's cost stays in its own window and
        // does not raise the budget of the mid-stroke pulls.
        if (onset && m_onsetBudgetEnabled) {
            addSample(m_onsetSamples, elapsed);
        } else {
            addSample(m_strokeSamples, elapsed);
        }
    }

    if (m_pending && m_pulledForNs == m_targetVBlankNs && m_issuedForNs != m_targetVBlankNs) {
        issue(ProjectionAfterPull);
    }
}

void KisCanvasFramePacer::notifyFrameComposing()
{
    if (!m_issueTimeNs) return;

    const qint64 elapsed = m_timing->nowNs() - m_issueTimeNs;
    m_issueTimeNs = 0;
    if (m_periodNs <= 0 || elapsed < m_periodNs) {
        addSample(m_paintSamples, elapsed);
    }

    // The flip path reports the GPU completion after this call. When that
    // stops arriving, two composing frames mean the session fell back to WGL
    // and the composing samples describe the paint again.
    if (++m_composingSinceGpu >= 2) {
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
    // The flip path's GPU completion includes the unlock, the present and the
    // GPU work that the composing sample misses.
    if (!m_gpuSamples.isEmpty()) {
        return upperSample(m_gpuSamples, initialPaintBudgetNs, minimumBudgetNs);
    }
    return upperSample(m_paintSamples, initialPaintBudgetNs, minimumBudgetNs);
}

qint64 KisCanvasFramePacer::strokeBudgetNs() const
{
    return upperSample(m_strokeSamples, initialStrokeBudgetNs, minimumBudgetNs);
}

qint64 KisCanvasFramePacer::onsetBudgetNs() const
{
    // No onset sample yet leaves the decision to the stroke budget.
    return upperSample(m_onsetSamples, 0, 0);
}

qint64 KisCanvasFramePacer::nextPullBudgetNs(qint64 periodNs) const
{
    const qint64 stroke = std::min(strokeBudgetNs(), periodNs / 2);
    if (!m_onsetBudgetEnabled || m_pullUpdated) return stroke;
    const qint64 onset = onsetBudgetNs();
    if (onset <= 0) return stroke;
    return std::min(std::max(onset, stroke), periodNs / 2);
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
}

void KisCanvasFramePacer::noteEventLoopWoke()
{
    // The dispatcher also emits awake at the start of every processEvents
    // call; keep the first awake after a block as the wait's end.
    if (m_loopBlockedAtNs != 0 && m_loopWokeAtNs == 0) {
        m_loopWokeAtNs = m_timing->nowNs();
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
        const qint64 armedStrokeBudget = nextPullBudgetNs(m_periodNs);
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
                m_pullBudgetAppliedNs = armedStrokeBudget;
                pullFrame(true);
                return;
            }
            m_issueTimer.stop();
            m_prepareTimer.stop();
        } else {
            m_pullPlannedNs = plannedPullAt;
            m_pullDeadlineNs = now + pullDelayMs * 1'000'000;
            m_pullLeadAppliedNs = pullLead;
            m_pullBudgetAppliedNs = armedStrokeBudget;
            markArm(now, -1);
            armTimer(m_pullTimer, m_pullDeadlineNs, now);
            return;
        }
    }

    qint64 lastVBlank = 0;
    qint64 period = 0;
    if (!m_timing->vblank(&lastVBlank, &period)) {
        if (m_pending) issue(NoDisplayTiming);
        return;
    }
    m_periodNs = period;

    const qint64 paintBudget = std::min(paintBudgetNs(), period * 3 / 4);
    const qint64 strokeBudget = nextPullBudgetNs(period);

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
        m_pullBudgetAppliedNs = strokeBudget;
        armTimer(m_pullTimer, m_pullDeadlineNs, now);
    }
    armTimer(m_issueTimer, issueAt, now);
    armPrepareTimer(issueAt, now);
}

void KisCanvasFramePacer::armPrepareTimer(qint64 issueAtNs, qint64 nowNs)
{
    if (!m_issuePreparationHandler) {
        m_prepareTimer.stop();
        return;
    }
    const qint64 prepareAtNs = issueAtNs - prepareLeadNs;
    if (prepareAtNs <= nowNs) {
        // The issue is too close for a separate preparation wake; the canvas
        // locks inside the issue instead.
        m_prepareTimer.stop();
        return;
    }
    armTimer(m_prepareTimer, prepareAtNs, nowNs);
}

void KisCanvasFramePacer::onPrepareTimer()
{
    if (m_issuePreparationHandler) {
        m_issuePreparationHandler();
    }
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
    // An onset pull follows a pull that brought no stroke update. Whether this
    // pull really carries an update is known when the update arrives; the
    // mark records the candidate so the measurement can pair the two.
    m_pullPendingOnset = !m_pullUpdated;
    m_pullUpdated = false;
    if (m_pullBudgetAppliedNs <= 0) {
        m_pullBudgetAppliedNs = m_periodNs > 0
            ? std::min(strokeBudgetNs(), m_periodNs / 2)
            : strokeBudgetNs();
    }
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
    // x = 1 when this pull follows a pull without a stroke update, so the
    // update it brings is an onset; y = the budget that planned this pull in
    // microseconds and extra = the onset window's upper sample, 0 while the
    // window is empty or the onset budget switch is off.
    KisLatencyProbe::mark("pacer_pull_onset",
                          m_pullPendingOnset ? 1.0 : 0.0,
                          double(m_pullBudgetAppliedNs) / 1000.0,
                          onsetBudgetNs() / 1000);
    KisFramePullClock::instance()->requestPull();
}

void KisCanvasFramePacer::onIssueTimer()
{
    if (m_pending && m_issuedForNs != m_targetVBlankNs) {
        issue(DeadlineReached);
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

void KisCanvasFramePacer::issue(IssueReason reason)
{
    m_issueTimer.stop();
    m_prepareTimer.stop();

    // A projection update may have reached the canvas queue after the pull
    // and before this frame; its notification may still be queued for the GUI
    // thread. Take the queue now, so the frame carries what is already there.
    m_pickupTimer.stop();
    const bool tookProjection = pickupProjection(1);

    const qint64 now = m_timing->nowNs();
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

    // x = microseconds until the vertical blank the update is meant for.
    KisLatencyProbe::mark("pacer_issue",
                          double(m_targetVBlankNs - now) / 1000.0, 0, reason);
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
