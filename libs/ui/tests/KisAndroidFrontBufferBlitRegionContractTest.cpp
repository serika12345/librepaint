/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisAndroidFrontBufferBlitRegion.h"

#include <QTest>

// The Android contact front buffer copies only the part of the intermediate
// framebuffer that the frame changed. A missing pixel keeps the previous
// content of the window, so the rounding and the margin are part of the
// contract that keeps the window and the framebuffer equal.
class KisAndroidFrontBufferBlitRegionContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void fullRedrawCopiesEverything()
    {
        const auto result = KisAndroidFrontBufferBlitRegion::region(
            QRect(), QRect(10, 20, 30, 40), QRect(0, 0, 100, 100),
            QSize(100, 100), 1.0, true);
        QVERIFY(result.full);
        QVERIFY(result.deviceRect.isEmpty());
    }

    void emptyDamageCopiesEverything()
    {
        const auto result = KisAndroidFrontBufferBlitRegion::region(
            QRect(), QRect(), QRect(0, 0, 100, 100), QSize(100, 100), 1.0,
            false);
        QVERIFY(result.full);
    }

    void unionOfUpdateAndImageRectGetsTheMargin()
    {
        const auto result = KisAndroidFrontBufferBlitRegion::region(
            QRect(10, 20, 30, 40), QRect(50, 60, 10, 10),
            QRect(0, 0, 100, 100), QSize(100, 100), 1.0, false);
        QVERIFY(!result.full);
        QCOMPARE(result.deviceRect, QRect(8, 18, 54, 54));
    }

    void imageRectAloneIsCopied()
    {
        const auto result = KisAndroidFrontBufferBlitRegion::region(
            QRect(), QRect(50, 60, 10, 10), QRect(0, 0, 100, 100),
            QSize(100, 100), 1.0, false);
        QVERIFY(!result.full);
        QCOMPARE(result.deviceRect, QRect(48, 58, 14, 14));
    }

    void fractionalRatioRoundsOutward()
    {
        const auto result = KisAndroidFrontBufferBlitRegion::region(
            QRect(10, 10, 10, 10), QRect(), QRect(0, 0, 100, 100),
            QSize(262, 262), 2.625, false);
        QVERIFY(!result.full);
        // 26.25 and 52.5 round to 26 and 53, then the margin widens by two.
        QCOMPARE(result.deviceRect, QRect(24, 24, 31, 31));
    }

    void damageAtTheEdgeIsClippedToTheDeviceRect()
    {
        const auto result = KisAndroidFrontBufferBlitRegion::region(
            QRect(0, 0, 5, 5), QRect(), QRect(0, 0, 100, 100),
            QSize(100, 100), 1.0, false);
        QVERIFY(!result.full);
        QCOMPARE(result.deviceRect, QRect(0, 0, 7, 7));
    }

    void wholeDamageCopiesEverything()
    {
        const auto result = KisAndroidFrontBufferBlitRegion::region(
            QRect(0, 0, 100, 100), QRect(), QRect(0, 0, 100, 100),
            QSize(100, 100), 1.0, false);
        QVERIFY(result.full);
    }

    void framebufferRectUsesTheBottomLeftOrigin()
    {
        QCOMPARE(KisAndroidFrontBufferBlitRegion::framebufferRect(
                     QRect(24, 24, 31, 31), 262, false),
                 QRect(24, 207, 31, 31));
        QCOMPARE(KisAndroidFrontBufferBlitRegion::framebufferRect(
                     QRect(24, 24, 31, 31), 262, true),
                 QRect(24, 24, 31, 31));
    }
};

QTEST_GUILESS_MAIN(KisAndroidFrontBufferBlitRegionContractTest)

#include "KisAndroidFrontBufferBlitRegionContractTest.moc"
