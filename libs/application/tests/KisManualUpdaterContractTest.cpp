/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QSignalSpy>
#include <QTest>

#include <application/ui/update/KisManualUpdater.h>

class KisManualUpdaterContractTest : public QObject
{
    Q_OBJECT

private:
    // The documents are written with single quotes to keep them readable.
    static QByteArray json(const char *text)
    {
        return QByteArray(text).replace('\'', '"');
    }

    static KisUpdaterStatus check(const QString &current, const QByteArray &document)
    {
        KisManualUpdater updater(current);
        QSignalSpy spy(&updater, SIGNAL(sigUpdateCheckStateChange(KisUpdaterStatus)));
        updater.processReleaseDocument(document);
        if (spy.count() != 1) {
            return KisUpdaterStatus();
        }
        return spy.first().first().value<KisUpdaterStatus>();
    }

private Q_SLOTS:
    void newerReleaseIsReportedWithItsPage()
    {
        // Operation: read the latest-release document of a newer version.
        KisUpdaterStatus status = check(
            QStringLiteral("1.0.3"),
            json("{'tag_name':'v1.1.0','html_url':'https://github.com/serika12345/librepaint/releases/tag/v1.1.0'}"));
        QCOMPARE(status.status(), UpdaterStatus::StatusID::UPDATE_AVAILABLE);
        QCOMPARE(status.availableVersion(), QStringLiteral("1.1.0"));
        QCOMPARE(status.downloadLink(), QStringLiteral("https://github.com/serika12345/librepaint/releases/tag/v1.1.0"));
    }

    void sameOrOlderReleaseIsUpToDate()
    {
        const QByteArray same = json("{'tag_name':'v1.0.3','html_url':'https://example.invalid/r'}");
        QCOMPARE(check(QStringLiteral("1.0.3"), same).status(), UpdaterStatus::StatusID::UPTODATE);
        QCOMPARE(check(QStringLiteral("1.2.0"), same).status(), UpdaterStatus::StatusID::UPTODATE);
    }

    void prereleaseOfTheSameVersionIsOlderThanTheFinal()
    {
        const QByteArray final = json("{'tag_name':'v1.0.3','html_url':'https://example.invalid/r'}");
        QCOMPARE(check(QStringLiteral("1.0.3-beta1"), final).status(), UpdaterStatus::StatusID::UPDATE_AVAILABLE);
    }

    void documentWithoutAReleaseIsACheckError()
    {
        QCOMPARE(check(QStringLiteral("1.0.3"), json("{'message':'Not Found'}")).status(),
                 UpdaterStatus::StatusID::CHECK_ERROR);
        QCOMPARE(check(QStringLiteral("1.0.3"), QByteArray("not json")).status(), UpdaterStatus::StatusID::CHECK_ERROR);
    }
};

QTEST_GUILESS_MAIN(KisManualUpdaterContractTest)

#include "KisManualUpdaterContractTest.moc"
