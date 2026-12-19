/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KisTouchStrokeRecognizer.h>

#include <QTest>

class KisTouchStrokeRecognizerContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void tellsStrokesApart_data();
    void tellsStrokesApart();
    void fingersMayLandAndLiftOneByOne();
    void fingersThatSpreadAreNoStroke();
    void aFingerMayDropOutForAMoment();
};

static QMap<int, QPointF> fingers(int count, const QPointF &offset)
{
    QMap<int, QPointF> result;
    for (int i = 0; i < count; ++i) {
        result.insert(i, QPointF(100 + 80 * i, 300) + offset);
    }
    return result;
}

static void moveTo(KisTouchStrokeRecognizer &recognizer, QPointF &from, const QPointF &to)
{
    const int steps = 10;
    for (int i = 1; i <= steps; ++i) {
        recognizer.update(fingers(3, from + (to - from) * i / steps));
    }
    from = to;
}

void KisTouchStrokeRecognizerContractTest::tellsStrokesApart_data()
{
    QTest::addColumn<QVector<QPointF>>("path");
    QTest::addColumn<int>("type");

    using Type = KisTouchGestureType;
    QTest::newRow("scrub") << QVector<QPointF>{{80, 5}, {-60, 0}, {70, 8}} << int(Type::Scrub);
    QTest::newRow("scrub from the right") << QVector<QPointF>{{-80, 5}, {60, 0}, {-70, 8}} << int(Type::Scrub);
    QTest::newRow("one way and back") << QVector<QPointF>{{80, 0}, {0, 0}} << int(Type::Unsupported);
    QTest::newRow("small wobble") << QVector<QPointF>{{10, 0}, {-10, 0}, {10, 0}, {-10, 0}} << int(Type::Unsupported);
    QTest::newRow("swipe down") << QVector<QPointF>{{10, 150}} << int(Type::SwipeDown);
    QTest::newRow("short swipe down") << QVector<QPointF>{{0, 40}} << int(Type::Unsupported);
    QTest::newRow("down and up") << QVector<QPointF>{{0, 150}, {0, 80}} << int(Type::Unsupported);
    QTest::newRow("swipe up") << QVector<QPointF>{{0, -150}} << int(Type::Unsupported);
    QTest::newRow("diagonal") << QVector<QPointF>{{120, 120}} << int(Type::Unsupported);
    QTest::newRow("up and down") << QVector<QPointF>{{0, 120}, {0, -20}, {0, 120}} << int(Type::Unsupported);
}

void KisTouchStrokeRecognizerContractTest::tellsStrokesApart()
{
    QFETCH(QVector<QPointF>, path);
    QFETCH(int, type);

    KisTouchStrokeRecognizer recognizer;
    recognizer.begin();
    QPointF position;
    recognizer.update(fingers(3, position));
    for (const QPointF &point : path) {
        moveTo(recognizer, position, point);
    }

    QCOMPARE(int(recognizer.type()), type);
    QCOMPARE(recognizer.fingerCount(), 3);
}

void KisTouchStrokeRecognizerContractTest::fingersMayLandAndLiftOneByOne()
{
    KisTouchStrokeRecognizer recognizer;
    recognizer.begin();
    recognizer.update(fingers(1, QPointF()));
    recognizer.update(fingers(2, QPointF(30, 0)));
    recognizer.update(fingers(3, QPointF()));
    QPointF position;
    moveTo(recognizer, position, QPointF(0, 120));
    recognizer.update(fingers(2, QPointF(0, 120)));
    recognizer.update(fingers(1, QPointF(90, 0)));

    QCOMPARE(recognizer.type(), KisTouchGestureType::SwipeDown);
    QCOMPARE(recognizer.fingerCount(), 3);
}

void KisTouchStrokeRecognizerContractTest::fingersThatSpreadAreNoStroke()
{
    KisTouchStrokeRecognizer recognizer;
    recognizer.begin();
    for (int i = 0; i < 20; ++i) {
        recognizer.update({{0, QPointF(100 - 5 * i, 300)},
                           {1, QPointF(200, 300)},
                           {2, QPointF(300 + 5 * i, 300)}});
    }

    QCOMPARE(recognizer.type(), KisTouchGestureType::Unsupported);
}

void KisTouchStrokeRecognizerContractTest::aFingerMayDropOutForAMoment()
{
    KisTouchStrokeRecognizer recognizer;
    recognizer.begin();
    int id = 10;
    for (int i = 0; i < 60; ++i) {
        const qreal x = 80.0 * (i / 15 % 2 ? 15 - i % 15 : i % 15) / 15;
        QMap<int, QPointF> contacts = fingers(2, QPointF(x, 0));
        if (i % 7 < 4) {
            contacts.insert(id, QPointF(260 + x, 300));
        } else {
            ++id;
        }
        recognizer.update(contacts);
    }

    QCOMPARE(recognizer.type(), KisTouchGestureType::Scrub);
    QCOMPARE(recognizer.fingerCount(), 3);
}

QTEST_GUILESS_MAIN(KisTouchStrokeRecognizerContractTest)

#include "KisTouchStrokeRecognizerContractTest.moc"
