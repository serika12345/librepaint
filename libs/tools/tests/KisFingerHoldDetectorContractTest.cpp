/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QTest>

#include <KisFingerHoldDetector.h>

using Contact = KisTouchContact;

class KisFingerHoldDetectorContractTest : public QObject
{
    Q_OBJECT

private:
    static Contact contact(Contact::Phase phase, int id, qreal majorAxis)
    {
        Contact result;
        result.phase = phase;
        result.id = id;
        result.majorAxis = majorAxis;
        return result;
    }

private Q_SLOTS:
    void fingerIsHeldFromTouchToLift()
    {
        KisFingerHoldDetector detector;
        QVERIFY(detector.feed(contact(Contact::Press, 1, 6.5)));
        QVERIFY(detector.feed(contact(Contact::Move, 1, 9.0)));
        QVERIFY(!detector.feed(contact(Contact::Release, 1, 4.0)));
        QVERIFY(detector.feed(contact(Contact::Press, 1, 6.5)));
        QVERIFY(!detector.feed(contact(Contact::Cancel, 1, 6.5)));
    }

    void palmIsIgnored()
    {
        KisFingerHoldDetector detector;
        QVERIFY(!detector.feed(contact(Contact::Press, 1, 10.0)));
        QVERIFY(!detector.feed(contact(Contact::Move, 1, 7.0)));
        QVERIFY(detector.feed(contact(Contact::Press, 2, 6.0)));
        QVERIFY(detector.feed(contact(Contact::Release, 1, 7.0)));
        QVERIFY(!detector.feed(contact(Contact::Release, 2, 6.0)));
    }

    void contactBesideTheFingerIsIgnored()
    {
        KisFingerHoldDetector detector;
        QVERIFY(detector.feed(contact(Contact::Press, 1, 6.0)));
        QVERIFY(detector.feed(contact(Contact::Press, 2, 4.0)));
        QVERIFY(detector.feed(contact(Contact::Release, 2, 3.0)));
        QVERIFY(detector.feed(contact(Contact::Press, 2, 4.0)));
        QVERIFY(!detector.feed(contact(Contact::Release, 1, 6.0)));
        QVERIFY(!detector.feed(contact(Contact::Release, 2, 4.0)));
    }

    void unreportedSizeCountsAsAFinger()
    {
        KisFingerHoldDetector detector;
        QVERIFY(detector.feed(contact(Contact::Press, 1, 0.0)));
    }

    void resetSetsTheFingerSize()
    {
        KisFingerHoldDetector detector;
        detector.reset(40.0);
        QVERIFY(!detector.feed(contact(Contact::Press, 1, 41.0)));
        QVERIFY(detector.feed(contact(Contact::Press, 2, 40.0)));
    }

    void resetForgetsTheFinger()
    {
        KisFingerHoldDetector detector;
        QVERIFY(detector.feed(contact(Contact::Press, 1, 6.0)));
        detector.reset();
        QVERIFY(!detector.feed(contact(Contact::Move, 1, 6.0)));
        QVERIFY(detector.feed(contact(Contact::Press, 2, 6.0)));
        QVERIFY(detector.feed(contact(Contact::Release, 1, 6.0)));
    }
};

QTEST_GUILESS_MAIN(KisFingerHoldDetectorContractTest)

#include "KisFingerHoldDetectorContractTest.moc"
