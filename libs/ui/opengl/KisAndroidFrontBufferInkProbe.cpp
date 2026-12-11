/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisAndroidFrontBufferInkProbe.h"

#ifdef Q_OS_ANDROID

#include <KisL1Switches.h>
#include <KisLatencyProbe.h>

#include <QHash>
#include <QJniEnvironment>
#include <QJniObject>
#include <QTimer>
#include <QVector>
#include <QtMath>

namespace
{
constexpr int MaxTrackedPoints = 16;
constexpr int TrackStepDevicePx = 12;
constexpr int RecentChecksPerFrame = 4;
// The baseline must be the canvas as it is just before a stroke switches the
// buffer, including the strokes drawn before it. A read on every frame that is
// not front active keeps it current; the probe runs only in the check build.
constexpr int IdleBaselineFrameInterval = 1;

struct Pending {
    enum Kind {
        TrajectoryStore,
        TrajectoryCheck,
        ForeignBaseline,
        ForeignCompare
    };
    Kind kind = TrajectoryStore;
    QPoint point;
    int expected = 0;
};

struct TrackedPoint {
    QPoint point;
    int color = 0;
    bool hadInk = false;
};

bool colorsClose(int a, int b)
{
    // The measurement brush paints an opaque colour. Allow the last bit of
    // rounding in each channel, so a GPU readback of the same pixel matches.
    for (int shift : {0, 8, 16, 24}) {
        const int channelA = (a >> shift) & 0xff;
        const int channelB = (b >> shift) & 0xff;
        if (qAbs(channelA - channelB) > 1) {
            return false;
        }
    }
    return true;
}

bool hasInk(int color)
{
    // The blank measurement canvas is white. A point of the drawn trajectory
    // has ink while its luminance stays below the white level.
    const int red = (color >> 16) & 0xff;
    const int green = (color >> 8) & 0xff;
    const int blue = color & 0xff;
    return (299 * red + 587 * green + 114 * blue) / 1000 < 240;
}

class Probe
{
public:
    bool enabled = KisL1Switches::androidFrontBufferProbe();
    QSize size;
    QVector<QPoint> foreignPoints;
    QVector<int> foreignColors;
    QVector<bool> foreignHasColor;
    QVector<TrackedPoint> tracked;
    QHash<qint64, Pending> pending;
    QTimer *timer = nullptr;
    qint64 nextRequestId = 1;
    QPoint lastTracked;
    bool hasLastTracked = false;
    bool strokeActive = false;
    bool frontWasActive = false;
    int idleFrameCounter = 0;
    int missing = 0;
    int checks = 0;
    int foreignChecks = 0;
    int foreignMismatches = 0;

    void prepare(const QSize &surfaceDeviceSize)
    {
        if (!enabled || surfaceDeviceSize.isEmpty() || surfaceDeviceSize == size) {
            return;
        }

        size = surfaceDeviceSize;
        tracked.clear();
        pending.clear();
        hasLastTracked = false;
        strokeActive = false;
        frontWasActive = false;

        // Points away from the stroke start, spread over the canvas. The first
        // front frame compares them with the canvas read before the switch.
        foreignPoints = {
            QPoint(size.width() / 6, size.height() / 6),
            QPoint(size.width() / 2, size.height() / 6),
            QPoint(size.width() * 5 / 6, size.height() / 6),
            QPoint(size.width() / 6, size.height() / 2),
            QPoint(size.width() * 5 / 6, size.height() / 2),
            QPoint(size.width() / 6, size.height() * 5 / 6),
            QPoint(size.width() / 2, size.height() * 5 / 6),
            QPoint(size.width() * 5 / 6, size.height() * 5 / 6),
        };
        foreignColors.fill(0, foreignPoints.size());
        foreignHasColor.fill(false, foreignPoints.size());
        KisLatencyProbe::mark("android_front_buffer_ink_prepare",
                              size.width(), size.height(), 1);
    }

    void beginFrame(const QPoint &posDevice, bool hasInput, bool contact)
    {
        Q_UNUSED(posDevice);
        Q_UNUSED(hasInput);
        if (!enabled || size.isEmpty()) {
            return;
        }

        poll();

        if (contact && !strokeActive) {
            strokeActive = true;
            tracked.clear();
            hasLastTracked = false;
        } else if (!contact) {
            strokeActive = false;
        }

        if (!contact && !frontWasActive &&
            idleFrameCounter++ % IdleBaselineFrameInterval == 0) {
            requestForeignBaseline();
        }
    }

    void endFrame(const QPoint &posDevice, bool hasInput, bool contact,
                  bool frontActive)
    {
        if (!enabled || size.isEmpty()) {
            return;
        }

        if (frontActive && !frontWasActive) {
            // The frame that switched the surface was drawn. Compare the
            // points away from the stroke with the canvas before the switch.
            requestForeignCompare(posDevice, hasInput);
        }

        if (frontActive && contact && hasInput) {
            const bool moveEnough =
                !hasLastTracked
                || (posDevice - lastTracked).manhattanLength() >= TrackStepDevicePx;
            if (moveEnough) {
                request(posDevice, Pending::TrajectoryStore, 0);
                lastTracked = posDevice;
                hasLastTracked = true;
            }
            const int first =
                qMax(0, tracked.size() - RecentChecksPerFrame);
            for (int index = first; index < tracked.size(); ++index) {
                request(tracked.at(index).point, Pending::TrajectoryCheck,
                        tracked.at(index).color);
            }
        }

        if (!frontActive && frontWasActive) {
            // The brush line ended and the canvas returned to the back buffer.
            // Every recorded point must still have its ink.
            for (const TrackedPoint &point : tracked) {
                request(point.point, Pending::TrajectoryCheck, point.color);
            }
            KisLatencyProbe::mark("android_front_buffer_ink_summary",
                                  missing, checks, foreignMismatches);
            KisLatencyProbe::mark("android_front_buffer_ink_foreign_summary",
                                  foreignChecks, foreignMismatches, 0);
        }

        frontWasActive = frontActive;
    }

    void poll()
    {
        if (pending.isEmpty()) {
            stopTimer();
            return;
        }

        QVector<qint64> done;
        for (auto it = pending.constBegin(); it != pending.constEnd(); ++it) {
            const qint64 id = it.key();
            const jlong packed = QJniObject::callStaticMethod<jlong>(
                "org/krita/android/CanvasInkProbe", "poll", "(J)J", id);
            QJniEnvironment environment;
            environment.checkAndClearExceptions();
            if (packed == -1) {
                continue;
            }
            done.append(id);
            handleResult(it.value(), quint32(packed >> 32), int(packed & 0xffffffff));
        }
        for (qint64 id : done) {
            pending.remove(id);
        }
        if (pending.isEmpty()) {
            stopTimer();
        }
    }

private:
    void requestForeignBaseline()
    {
        for (int index = 0; index < foreignPoints.size(); ++index) {
            request(foreignPoints.at(index), Pending::ForeignBaseline, index);
        }
    }

    void requestForeignCompare(const QPoint &posDevice, bool hasInput)
    {
        Q_UNUSED(posDevice);
        Q_UNUSED(hasInput);
        int requested = 0;
        for (int index = 0; index < foreignPoints.size(); ++index) {
            if (!foreignHasColor.at(index)) {
                continue;
            }
            request(foreignPoints.at(index), Pending::ForeignCompare,
                    foreignColors.at(index));
            ++requested;
        }
        KisLatencyProbe::mark("android_front_buffer_ink_foreign_checked",
                              requested, foreignPoints.size(), 0);
    }

    void request(const QPoint &point, Pending::Kind kind, int expected)
    {
        if (point.x() < 0 || point.y() < 0
            || point.x() >= size.width() || point.y() >= size.height()) {
            return;
        }

        // One read per point at a time: two PixelCopy requests issued in the
        // same frame can capture different buffers around a swap.
        for (const Pending &request : pending) {
            if (request.point == point) {
                return;
            }
        }

        const QJniObject decor = decorView();
        if (!decor.isValid()) {
            KisLatencyProbe::mark("android_front_buffer_ink_copy", -2,
                                  point.x(), point.y());
            return;
        }

        const qint64 id = nextRequestId++;
        const jboolean posted = QJniObject::callStaticMethod<jboolean>(
            "org/krita/android/CanvasInkProbe", "request",
            "(Landroid/view/View;IIIIJ)Z", decor.object(), size.width(),
            size.height(), point.x(), point.y(), id);
        QJniEnvironment environment;
        environment.checkAndClearExceptions();
        if (posted != JNI_TRUE) {
            KisLatencyProbe::mark("android_front_buffer_ink_copy", -1,
                                  point.x(), point.y());
            return;
        }

        pending.insert(id, Pending{kind, point, expected});
        ensureTimer();
    }

    QJniObject decorView() const
    {
        const QJniObject activity = QJniObject::callStaticObjectMethod(
            "org/qtproject/qt/android/QtNative", "activity",
            "()Landroid/app/Activity;");
        if (!activity.isValid()) {
            return QJniObject();
        }
        const QJniObject window = activity.callObjectMethod(
            "getWindow", "()Landroid/view/Window;");
        if (!window.isValid()) {
            return QJniObject();
        }
        return window.callObjectMethod("getDecorView", "()Landroid/view/View;");
    }

    void handleResult(const Pending &request, quint32 status, int color)
    {
        if (status != 0) {
            KisLatencyProbe::mark("android_front_buffer_ink_copy", status,
                                  request.point.x(), request.point.y());
            return;
        }

        KisLatencyProbe::mark("android_front_buffer_ink_read",
                              request.point.x(), request.point.y(), color);

        switch (request.kind) {
        case Pending::TrajectoryStore:
            storePoint(request.point, color);
            break;
        case Pending::TrajectoryCheck:
            ++checks;
            checkPoint(request.point, color);
            break;
        case Pending::ForeignBaseline: {
            const int index = request.expected;
            if (index >= 0 && index < foreignColors.size()) {
                foreignColors[index] = color;
                foreignHasColor[index] = true;
            }
            break;
        }
        case Pending::ForeignCompare: {
            ++foreignChecks;
            if (!colorsClose(color, request.expected)) {
                ++foreignMismatches;
                KisLatencyProbe::mark(
                    "android_front_buffer_ink_foreign", request.point.x(),
                    request.point.y(), foreignMismatches);
            }
            break;
        }
        }
    }

    void storePoint(const QPoint &point, int color)
    {
        if (findTracked(point)) {
            checkPoint(point, color);
            return;
        }
        tracked.append(TrackedPoint{point, color, hasInk(color)});
        if (tracked.size() > MaxTrackedPoints) {
            tracked.removeFirst();
        }
    }

    void checkPoint(const QPoint &point, int color)
    {
        TrackedPoint *trackedPoint = findTracked(point);
        if (!trackedPoint) {
            return;
        }
        const bool ink = hasInk(color);
        if (trackedPoint->hadInk && !ink) {
            // The point had ink in the previous read and the canvas no longer
            // shows it.
            ++missing;
            KisLatencyProbe::mark("android_front_buffer_ink_missing",
                                  point.x(), point.y(), missing);
        }
        if (ink) {
            trackedPoint->hadInk = true;
            trackedPoint->color = color;
        }
    }

    TrackedPoint *findTracked(const QPoint &point)
    {
        for (TrackedPoint &trackedPoint : tracked) {
            if (trackedPoint.point == point) {
                return &trackedPoint;
            }
        }
        return nullptr;
    }

    void ensureTimer()
    {
        if (timer) {
            if (!timer->isActive()) {
                timer->start();
            }
            return;
        }
        timer = new QTimer();
        timer->setInterval(4);
        QObject::connect(timer, &QTimer::timeout, timer, [this] { poll(); });
        timer->start();
    }

    void stopTimer()
    {
        if (timer) {
            timer->stop();
        }
    }
};

Probe &probe()
{
    static Probe instance;
    return instance;
}
} // namespace

namespace KisAndroidFrontBufferInkProbe
{
void prepare(const QSize &surfaceDeviceSize)
{
    probe().prepare(surfaceDeviceSize);
}

void beginFrame(const QPoint &posDevice, bool hasInput, bool contact)
{
    probe().beginFrame(posDevice, hasInput, contact);
}

void endFrame(const QPoint &posDevice, bool hasInput, bool contact,
              bool frontActive)
{
    probe().endFrame(posDevice, hasInput, contact, frontActive);
}

void poll()
{
    probe().poll();
}
}

#endif // Q_OS_ANDROID
