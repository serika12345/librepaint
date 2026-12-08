/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisAndroidFrontBufferGeometry.h"

#include <QTest>

// The front buffer prototype (build/agent-loop/andfb0-spec.md) must allocate
// its buffer with the usage that makes the compositor show the writes, and
// the pen square must stay inside the buffer. Both are checked on the host;
// the device run only shows whether the display follows the writes.
class KisAndroidFrontBufferGeometryContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void usageCombinesCpuWriteOverlayAndFrontBuffer();
    void squareIsCenteredOnThePosition();
    void squareStaysInsideTheBuffer();
};

void KisAndroidFrontBufferGeometryContractTest::usageCombinesCpuWriteOverlayAndFrontBuffer()
{
    // android/hardware_buffer.h: CPU_WRITE_OFTEN = 1 << 4,
    // COMPOSER_OVERLAY = 1 << 11, FRONT_BUFFER = 1ULL << 32.
    QCOMPARE(KisAndroidFrontBuffer::UsageCpuWriteOften, quint64(1) << 4);
    QCOMPARE(KisAndroidFrontBuffer::UsageComposerOverlay, quint64(1) << 11);
    QCOMPARE(KisAndroidFrontBuffer::UsageFrontBuffer, quint64(1) << 32);
    QCOMPARE(KisAndroidFrontBuffer::Usage,
             (quint64(1) << 4) | (quint64(1) << 11) | (quint64(1) << 32));
    // The three bits are disjoint, so the sum names the same combination.
    QCOMPARE(KisAndroidFrontBuffer::Usage,
             KisAndroidFrontBuffer::UsageCpuWriteOften +
                 KisAndroidFrontBuffer::UsageComposerOverlay +
                 KisAndroidFrontBuffer::UsageFrontBuffer);
}

void KisAndroidFrontBufferGeometryContractTest::squareIsCenteredOnThePosition()
{
    const QSize buffer(200, 100);
    // The 8 x 8 square starts 4 pixels before the position.
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(100.0, 50.0), buffer),
             QPoint(96, 46));
    // Fractional logical positions are rounded to the nearest pixel.
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(100.4, 50.4), buffer),
             QPoint(96, 46));
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(100.6, 50.6), buffer),
             QPoint(97, 47));
}

void KisAndroidFrontBufferGeometryContractTest::squareStaysInsideTheBuffer()
{
    const QSize buffer(200, 100);
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(-50.0, -50.0), buffer),
             QPoint(0, 0));
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(199.0, 99.0), buffer),
             QPoint(192, 92));
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(1000.0, 1000.0), buffer),
             QPoint(192, 92));

    // A buffer smaller than the square keeps the square at its origin.
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(2.0, 2.0), QSize(4, 4)),
             QPoint(0, 0));
    QCOMPARE(KisAndroidFrontBuffer::squareTopLeft(QPointF(2.0, 2.0), QSize()),
             QPoint(0, 0));
}

QTEST_GUILESS_MAIN(KisAndroidFrontBufferGeometryContractTest)

#include "KisAndroidFrontBufferGeometryContractTest.moc"
