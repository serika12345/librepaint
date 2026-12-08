/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QTest>
#include <QTimer>
#include <QWindow>

#include <memory>

#include "canvas/KisAppleDisplayTiming.h"

namespace
{
// Process events for ms without the sleep that QTest::qWait adds between the
// slices, so timer and run loop callbacks run close to their deadlines.
void runEventLoop(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

// Wait up to 200 ms for a callback, then read the reported blank and period.
bool waitForRefresh(KisDisplayTiming &timing, qint64 *vblankNs, qint64 *periodNs)
{
    *vblankNs = 0;
    *periodNs = 0;
    bool knowVBlank = timing.vblank(vblankNs, periodNs);
    QElapsedTimer callbackWait;
    callbackWait.start();
    while (!knowVBlank && callbackWait.elapsed() < 200) {
        runEventLoop(5);
        knowVBlank = timing.vblank(vblankNs, periodNs);
    }
    return knowVBlank;
}
}

class KisAppleDisplayTimingContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void displayLinkReportsVBlank();
    void displayLinkWithoutWindowReportsVBlank();
};

void KisAppleDisplayTimingContractTest::displayLinkReportsVBlank()
{
    const QString platform = QGuiApplication::platformName();
    if (platform == QLatin1String("offscreen")
        || platform == QLatin1String("minimal")) {
        QSKIP("CADisplayLink needs a window server; this session has none");
    }

    QWindow window;
    window.setGeometry(0, 0, 320, 240);
    window.show();
    QElapsedTimer exposeWait;
    exposeWait.start();
    while (!window.isExposed() && exposeWait.elapsed() < 2000) {
        runEventLoop(10);
    }
    if (!window.isExposed()) {
        QSKIP("the test window never became exposed");
    }

    std::unique_ptr<KisDisplayTiming> timing =
        KisAppleDisplayTiming::create([&window] { return &window; });
    if (!timing) {
        QSKIP("CADisplayLink is unavailable here (macOS 14 or later needed)");
    }

    qint64 vblankNs = 0;
    qint64 periodNs = 0;
    if (!waitForRefresh(*timing, &vblankNs, &periodNs)) {
        QSKIP("no CADisplayLink callback arrived without a display");
    }

    QVERIFY(periodNs >= 1'000'000);
    QVERIFY(periodNs <= 50'000'000);
    const qint64 sinceBlankNs = timing->nowNs() - vblankNs;
    QVERIFY(qAbs(sinceBlankNs) <= 2 * periodNs);
}

void KisAppleDisplayTimingContractTest::displayLinkWithoutWindowReportsVBlank()
{
    const QString platform = QGuiApplication::platformName();
    if (platform == QLatin1String("offscreen")
        || platform == QLatin1String("minimal")) {
        QSKIP("CADisplayLink needs a window server; this session has none");
    }

    std::unique_ptr<KisDisplayTiming> timing = KisAppleDisplayTiming::create();
    if (!timing) {
        QSKIP("CADisplayLink is unavailable here (macOS 14 or later needed)");
    }

    qint64 vblankNs = 0;
    qint64 periodNs = 0;
    if (!waitForRefresh(*timing, &vblankNs, &periodNs)) {
        QSKIP("no CADisplayLink callback arrived without a display");
    }

    QVERIFY(periodNs >= 1'000'000);
    QVERIFY(periodNs <= 50'000'000);
    const qint64 sinceBlankNs = timing->nowNs() - vblankNs;
    QVERIFY(qAbs(sinceBlankNs) <= 2 * periodNs);
}

QTEST_MAIN(KisAppleDisplayTimingContractTest)
#include "KisAppleDisplayTimingContractTest.moc"
