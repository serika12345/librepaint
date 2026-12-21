/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KisLayerTouchGesture.h>

#include <QTest>

class KisLayerTouchGestureTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void recognizesGestures_data();
    void recognizesGestures();
    void aSecondFingerDoesNotInterruptScrolling();
    void aHoldKeepsTheMouseUntilTheFingersLift();
};

static QMap<int, QPointF> contacts(int count, const QPointF &offset)
{
    QMap<int, QPointF> result;
    for (int i = 0; i < count; ++i) {
        result.insert(i, QPointF(50 + 60 * i, 20) + offset);
    }
    return result;
}

void KisLayerTouchGestureTest::recognizesGestures_data()
{
    QTest::addColumn<int>("fingers");
    QTest::addColumn<QPointF>("distance");
    QTest::addColumn<int>("restMs");
    QTest::addColumn<int>("gesture");
    QTest::addColumn<bool>("takesMouse");

    using G = KisLayerTouchGesture;
    QTest::newRow("tap") << 1 << QPointF() << 0 << int(G::None) << false;
    QTest::newRow("scroll") << 1 << QPointF(5, 100) << 0 << int(G::None) << false;
    QTest::newRow("swipe right") << 1 << QPointF(100, 10) << 0 << int(G::SwipeRight) << true;
    QTest::newRow("short swipe") << 1 << QPointF(30, 0) << 0 << int(G::None) << true;
    QTest::newRow("swipe left") << 1 << QPointF(-100, 0) << 0 << int(G::None) << false;
    QTest::newRow("drag after a long press") << 1 << QPointF(100, 10) << 600 << int(G::None) << false;
    QTest::newRow("two finger tap") << 2 << QPointF(3, 3) << 0 << int(G::TwoFingerTap) << true;
    QTest::newRow("two finger swipe") << 2 << QPointF(100, 10) << 0 << int(G::TwoFingerSwipeRight) << true;
    QTest::newRow("two fingers down") << 2 << QPointF(0, 100) << 0 << int(G::None) << true;
    QTest::newRow("three fingers") << 3 << QPointF() << 0 << int(G::None) << true;
}

void KisLayerTouchGestureTest::recognizesGestures()
{
    QFETCH(int, fingers);
    QFETCH(QPointF, distance);
    QFETCH(int, restMs);
    QFETCH(int, gesture);
    QFETCH(bool, takesMouse);

    KisLayerTouchGesture recognizer;
    recognizer.begin(contacts(1, QPointF()), 0);
    recognizer.update(contacts(fingers, QPointF()), 10);
    for (int i = 1; i <= 10; ++i) {
        recognizer.update(contacts(fingers, distance * i / 10), restMs + 10 + 10 * i);
    }
    QCOMPARE(recognizer.takesMouse(), takesMouse);
    for (int left = fingers - 1; left >= 0; --left) {
        recognizer.update(contacts(left, distance), restMs + 200);
    }

    QCOMPARE(int(recognizer.result()), gesture);
}

void KisLayerTouchGestureTest::aSecondFingerDoesNotInterruptScrolling()
{
    KisLayerTouchGesture recognizer;
    recognizer.begin(contacts(1, QPointF()), 0);
    recognizer.update(contacts(1, QPointF(0, 60)), 50);
    recognizer.update(contacts(2, QPointF(0, 60)), 60);

    QVERIFY(!recognizer.takesMouse());
    QCOMPARE(int(recognizer.result()), int(KisLayerTouchGesture::None));
}

void KisLayerTouchGestureTest::aHoldKeepsTheMouseUntilTheFingersLift()
{
    KisLayerTouchGesture recognizer;
    recognizer.begin(contacts(1, QPointF()), 0);
    recognizer.update(contacts(2, QPointF()), 10);
    QVERIFY(recognizer.canHold());

    recognizer.finishHold();
    recognizer.update(contacts(2, QPointF(3, 3)), 900);
    QVERIFY(!recognizer.canHold());
    QVERIFY(recognizer.takesMouse());

    recognizer.update(contacts(0, QPointF(3, 3)), 1000);
    QCOMPARE(int(recognizer.result()), int(KisLayerTouchGesture::None));
}

QTEST_GUILESS_MAIN(KisLayerTouchGestureTest)

#include "KisLayerTouchGestureTest.moc"
