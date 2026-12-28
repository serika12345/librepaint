/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KisSafeAsserts.h>

#include <QTest>

/**
 * A failed safe assertion ends a test, so a test cannot pass over it. The
 * environment variable decides this at run time, and the source generated for
 * every test sets it before main(), also when the test runs without CTest.
 */
class KisSafeAssertsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testsCrashOnSafeAsserts();
    void followsTheEnvironment();
};

void KisSafeAssertsTest::testsCrashOnSafeAsserts()
{
    QVERIFY(kis_crash_on_safe_asserts());
}

void KisSafeAssertsTest::followsTheEnvironment()
{
    const QByteArray value = qgetenv("KRITA_CRASH_ON_SAFE_ASSERTS");
    qputenv("KRITA_CRASH_ON_SAFE_ASSERTS", "0");
    QVERIFY(!kis_crash_on_safe_asserts());
    qputenv("KRITA_CRASH_ON_SAFE_ASSERTS", value);
    QVERIFY(kis_crash_on_safe_asserts());
}

QTEST_GUILESS_MAIN(KisSafeAssertsTest)

#include "KisSafeAssertsTest.moc"
