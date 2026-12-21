/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QUrl>
#include <simpletest.h>

#include "utils/KisRecentDocumentsModelWrapper.h"

// The recent documents list shows a file name, never the encoded document ID
// at the end of an Android content URI. Android asks the provider first; these
// cases cover the name that remains when the provider does not answer, which
// is the only path on other platforms.
class KisRecentDocumentDisplayNameContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testName_data()
    {
        QTest::addColumn<QUrl>("url");
        QTest::addColumn<QString>("name");

        QTest::newRow("local file")
            << QUrl::fromLocalFile(QStringLiteral("/home/user/my picture.kra"))
            << QStringLiteral("my picture.kra");
        QTest::newRow("external storage")
            << QUrl::fromLocalFile(QStringLiteral(
                   "content://com.android.externalstorage.documents/document/"
                   "primary%3ADocuments%2Fv110-check.kra"))
            << QStringLiteral("v110-check.kra");
        QTest::newRow("documents provider")
            << QUrl::fromLocalFile(QStringLiteral(
                   "content://io.github.serika12345.librepaint.documents/document/"
                   "root%2FDocuments%2Frelease-check.kra"))
            << QStringLiteral("release-check.kra");
        QTest::newRow("encoded space")
            << QUrl::fromLocalFile(QStringLiteral(
                   "content://com.android.externalstorage.documents/document/"
                   "primary%3ADocuments%2Fmy%20picture.kra"))
            << QStringLiteral("my picture.kra");
        QTest::newRow("content URL")
            << QUrl(QStringLiteral(
                   "content://com.android.externalstorage.documents/document/"
                   "primary%3Aa.kra"))
            << QStringLiteral("a.kra");
    }

    void testName()
    {
        QFETCH(QUrl, url);
        QFETCH(QString, name);
        QCOMPARE(recentDocumentDisplayName(url), name);
    }
};

SIMPLE_TEST_MAIN(KisRecentDocumentDisplayNameContractTest)

#include "KisRecentDocumentDisplayNameContractTest.moc"
