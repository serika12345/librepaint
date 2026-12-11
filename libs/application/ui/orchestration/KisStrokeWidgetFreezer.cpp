/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokeWidgetFreezer.h"

#include "KisFramePullClock.h"

#include <QApplication>
#include <QDockWidget>
#include <QMainWindow>
#include <QStatusBar>
#include <QWidget>

KisStrokeWidgetFreezer::KisStrokeWidgetFreezer(QObject *parent)
    : QObject(parent)
{
    connect(KisFramePullClock::instance(), &KisFramePullClock::strokesBecameActive,
            this, &KisStrokeWidgetFreezer::slotStrokeStarted, Qt::QueuedConnection);
    connect(KisFramePullClock::instance(), &KisFramePullClock::strokesBecameInactive,
            this, &KisStrokeWidgetFreezer::slotStrokeEnded, Qt::QueuedConnection);
}

void KisStrokeWidgetFreezer::slotStrokeStarted()
{
    QVector<QPointer<QWidget>> widgets;

    const QWidgetList topLevelWidgets = QApplication::topLevelWidgets();
    for (QWidget *topLevelWidget : topLevelWidgets) {
        QMainWindow *mainWindow = qobject_cast<QMainWindow *>(topLevelWidget);
        if (!mainWindow) {
            continue;
        }
        if (QWidget *statusBar = mainWindow->statusBar()) {
            widgets.append(statusBar);
        }
        const QList<QDockWidget *> docks = mainWindow->findChildren<QDockWidget *>();
        for (QDockWidget *dock : docks) {
            widgets.append(dock);
        }
    }

    for (const QPointer<QWidget> &widget : widgets) {
        // Several parents may share a widget; freeze each widget once.
        bool seen = false;
        for (const FrozenWidget &frozen : m_frozenWidgets) {
            if (frozen.widget == widget) {
                seen = true;
                break;
            }
        }
        if (seen || !widget || !widget->updatesEnabled()) {
            continue;
        }

        FrozenWidget frozen;
        frozen.widget = widget;
        frozen.updatesWereEnabled = true;
        m_frozenWidgets.append(frozen);
        widget->setUpdatesEnabled(false);
    }
}

void KisStrokeWidgetFreezer::slotStrokeEnded()
{
    for (const FrozenWidget &frozen : m_frozenWidgets) {
        if (frozen.widget && frozen.updatesWereEnabled) {
            frozen.widget->setUpdatesEnabled(true);
        }
    }
    m_frozenWidgets.clear();
}
