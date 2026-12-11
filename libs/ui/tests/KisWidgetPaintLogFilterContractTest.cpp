/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "events/KisWidgetPaintLogFilter.h"

#include <QCoreApplication>
#include <QEvent>
#include <QFile>
#include <QScopedPointer>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

class KisWidgetPaintLogFilterContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void environmentVariableAbsentLeavesFilterUninstalled();
    void environmentVariablePresentRecordsWidgetEvents();
};

void KisWidgetPaintLogFilterContractTest::environmentVariableAbsentLeavesFilterUninstalled()
{
    qunsetenv(KisWidgetPaintLogFilter::ENVIRONMENT_VARIABLE);

    QScopedPointer<KisWidgetPaintLogFilter> filter(
        KisWidgetPaintLogFilter::createFromEnvironment());
    QVERIFY(!filter);
}

void KisWidgetPaintLogFilterContractTest::environmentVariablePresentRecordsWidgetEvents()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("paint.log"));
    qputenv(KisWidgetPaintLogFilter::ENVIRONMENT_VARIABLE, path.toLocal8Bit());

    QWidget window;
    window.setObjectName(QStringLiteral("probeWindow"));
    window.resize(100, 100);

    QWidget child(&window);
    child.setObjectName(QStringLiteral("probeChild"));
    child.setGeometry(5, 7, 20, 30);

    QScopedPointer<KisWidgetPaintLogFilter> filter(
        KisWidgetPaintLogFilter::createFromEnvironment());
    QVERIFY(filter);

    QPaintEvent paintEvent(QRect(0, 0, 20, 30));
    QVERIFY(!filter->eventFilter(&child, &paintEvent));

    QEvent updateRequest(QEvent::UpdateRequest);
    QVERIFY(!filter->eventFilter(&child, &updateRequest));

    qunsetenv(KisWidgetPaintLogFilter::ENVIRONMENT_VARIABLE);

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QList<QByteArray> lines = file.readAll().split('\n');
    int paintLines = 0;
    int updateLines = 0;
    for (const QByteArray &line : lines) {
        if (line.isEmpty()) {
            continue;
        }
        const QList<QByteArray> fields = line.split('\t');
        QCOMPARE(fields.size(), 6);
        QVERIFY(fields.at(1) == "Paint" || fields.at(1) == "UpdateRequest");
        QCOMPARE(fields.at(2), QByteArray("QWidget"));
        QCOMPARE(fields.at(3), QByteArray("probeChild"));
        QCOMPARE(fields.at(4), QByteArray("5,7,20,30"));
        QCOMPARE(fields.at(5), QByteArray("QWidget"));
        if (fields.at(1) == "Paint") {
            ++paintLines;
        } else {
            ++updateLines;
        }
    }
    QCOMPARE(paintLines, 1);
    QCOMPARE(updateLines, 1);
}

QTEST_MAIN(KisWidgetPaintLogFilterContractTest)

#include "KisWidgetPaintLogFilterContractTest.moc"
