/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QTest>

#include <KisTapDetector.h>

using Contact = KisTouchContact;

class KisTapDetectorContractTest : public QObject
{
    Q_OBJECT

private:
    static Contact contact(Contact::Phase phase, int id, qreal x, qint64 timeMs)
    {
        Contact result;
        result.phase = phase;
        result.id = id;
        result.position = QPointF(x, 100);
        result.timeMs = timeMs;
        return result;
    }

private Q_SLOTS:
    void shortStillContactIsATap()
    {
        KisTapDetector detector;
        // Duration and travel of the taps recorded on the SM-T970.
        QVERIFY(!detector.feed(contact(Contact::Press, 1, 100, 1000)));
        QVERIFY(!detector.feed(contact(Contact::Move, 1, 108, 1040)));
        QVERIFY(detector.feed(contact(Contact::Release, 1, 109, 1084)));
        QVERIFY(!detector.feed(contact(Contact::Press, 2, 100, 1300)));
        QVERIFY(detector.feed(contact(Contact::Release, 2, 100, 1358)));
    }

    void restingContactIsNotATap()
    {
        KisTapDetector detector;
        detector.feed(contact(Contact::Press, 1, 100, 1000));
        QVERIFY(!detector.feed(contact(Contact::Release, 1, 100, 1000 + KisTapDetector::MaxDurationMs + 1)));
    }

    void movingContactIsNotATap()
    {
        KisTapDetector detector;
        detector.feed(contact(Contact::Press, 1, 100, 1000));
        detector.feed(contact(Contact::Move, 1, 100 + KisTapDetector::MaxTravel + 1, 1030));
        QVERIFY(!detector.feed(contact(Contact::Release, 1, 100, 1060)));
    }

    void severalContactsAreRejectedUntilAllLift()
    {
        KisTapDetector detector;
        detector.feed(contact(Contact::Press, 1, 100, 1000));
        detector.feed(contact(Contact::Press, 2, 200, 1010));
        QVERIFY(!detector.feed(contact(Contact::Release, 1, 100, 1050)));
        detector.feed(contact(Contact::Press, 3, 100, 1060));
        QVERIFY(!detector.feed(contact(Contact::Release, 3, 100, 1080)));
        QVERIFY(!detector.feed(contact(Contact::Release, 2, 200, 1090)));

        detector.feed(contact(Contact::Press, 4, 100, 1200));
        QVERIFY(detector.feed(contact(Contact::Release, 4, 100, 1260)));
    }

    void cancelledContactIsNotATap()
    {
        KisTapDetector detector;
        detector.feed(contact(Contact::Press, 1, 100, 1000));
        QVERIFY(!detector.feed(contact(Contact::Cancel, 1, 100, 1050)));
        QVERIFY(!detector.feed(contact(Contact::Release, 1, 100, 1060)));
    }

    void contactFromBeforeTheResetIsIgnored()
    {
        KisTapDetector detector;
        detector.feed(contact(Contact::Press, 1, 100, 1000));
        detector.reset();
        QVERIFY(!detector.feed(contact(Contact::Press, 2, 300, 1050)));
        QVERIFY(!detector.feed(contact(Contact::Move, 1, 100, 1060)));
        QVERIFY(detector.feed(contact(Contact::Release, 2, 300, 1110)));
        QVERIFY(!detector.feed(contact(Contact::Release, 1, 100, 1120)));
    }
};

QTEST_GUILESS_MAIN(KisTapDetectorContractTest)

#include "KisTapDetectorContractTest.moc"
