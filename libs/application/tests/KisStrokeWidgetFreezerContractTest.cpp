/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "ui/orchestration/KisStrokeWidgetFreezer.h"

#include "KisFramePullClock.h"

#include <QDockWidget>
#include <QMainWindow>
#include <QStatusBar>
#include <QTest>
#include <QWidget>

class KisStrokeWidgetFreezerContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void strokeStopsAndRestoresWidgetUpdates();
};

void KisStrokeWidgetFreezerContractTest::strokeStopsAndRestoresWidgetUpdates()
{
    QMainWindow window;

    QWidget *centralWidget = new QWidget(&window);
    window.setCentralWidget(centralWidget);

    QDockWidget *freezingDock = new QDockWidget(QStringLiteral("freezingDock"), &window);
    freezingDock->setWidget(new QWidget(freezingDock));
    window.addDockWidget(Qt::LeftDockWidgetArea, freezingDock);

    QDockWidget *disabledDock = new QDockWidget(QStringLiteral("disabledDock"), &window);
    disabledDock->setWidget(new QWidget(disabledDock));
    window.addDockWidget(Qt::RightDockWidgetArea, disabledDock);
    disabledDock->setUpdatesEnabled(false);

    QStatusBar *statusBar = window.statusBar();
    QVERIFY(statusBar);
    QVERIFY(statusBar->updatesEnabled());
    QVERIFY(freezingDock->updatesEnabled());

    KisStrokeWidgetFreezer freezer;

    KisFramePullClock::instance()->strokeStarted();
    QTRY_VERIFY(!statusBar->updatesEnabled());
    QVERIFY(!freezingDock->updatesEnabled());
    QVERIFY(!disabledDock->updatesEnabled());

    KisFramePullClock::instance()->strokeEnded();
    QTRY_VERIFY(statusBar->updatesEnabled());
    QVERIFY(freezingDock->updatesEnabled());
    QVERIFY(!disabledDock->updatesEnabled());
}

QTEST_MAIN(KisStrokeWidgetFreezerContractTest)

#include "KisStrokeWidgetFreezerContractTest.moc"
