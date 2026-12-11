/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISSTROKEWIDGETFREEZER_H
#define KISSTROKEWIDGETFREEZER_H

#include <QObject>
#include <QPointer>
#include <QVector>

class QWidget;

/**
 * Stops the updates of the status bar and the docks of every main window
 * while a stroke runs.
 *
 * The andwid1 measurement found paint and update requests of the main window
 * inside the stroke stalls. This diagnostic switches those updates off between
 * strokesBecameActive() and strokesBecameInactive() so that a measurement can
 * show whether they cause the stalls (Issue #108). The application creates the
 * freezer only when LIBREPAINT_STROKE_FREEZE_WIDGETS is 1, and the connections
 * are queued so the stroke path does not touch the widgets.
 *
 * A widget that had its updates disabled before the stroke keeps them disabled,
 * and the freezer itself is the only owner of the widgets it stopped.
 */
class KisStrokeWidgetFreezer : public QObject
{
    Q_OBJECT

public:
    explicit KisStrokeWidgetFreezer(QObject *parent = nullptr);

private Q_SLOTS:
    void slotStrokeStarted();
    void slotStrokeEnded();

private:
    struct FrozenWidget {
        QPointer<QWidget> widget;
        bool updatesWereEnabled {false};
    };

    QVector<FrozenWidget> m_frozenWidgets;
};

#endif // KISSTROKEWIDGETFREEZER_H
