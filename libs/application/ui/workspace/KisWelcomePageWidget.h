/* This file is part of the KDE project
 * SPDX-FileCopyrightText: 2018 Scott Petrovic <scottpetrovic@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#ifndef KISWELCOMEPAGEWIDGET_H
#define KISWELCOMEPAGEWIDGET_H

#include "kritaui_export.h"
#include "application/ui/workspace/KisViewManager.h"
#include <KisKineticScroller.h>

#include <QWidget>
#include "ui_KisWelcomePage.h"

#include "config-updaters.h"
#ifdef ENABLE_UPDATERS
#include <QScopedPointer>
#include "application/ui/update/KisUpdaterBase.h"
class QCheckBox;
class QFrame;
class QPushButton;
#endif

class QAction;
class KisMainWindow;

/// A widget for displaying if no documents are open. This will display in the MDI area
class KRITAUI_EXPORT KisWelcomePageWidget : public QWidget, public Ui::KisWelcomePage
{
    Q_OBJECT

    public:
    explicit KisWelcomePageWidget(QWidget *parent);
    ~KisWelcomePageWidget() override;

    void setMainWindow(KisMainWindow* m_mainWindow);

public Q_SLOTS:
    /// if a document is placed over this area, a dotted line will appear as an indicator
    /// that it is a droppable area. KisMainwindow is what triggers this
    void showDropAreaIndicator(bool show);

    void slotUpdateThemeColors();

private Q_SLOTS:
    void slotNewFileClicked();
    void slotOpenFileClicked();
    void slotPaste();

    void recentDocumentClicked(QModelIndex index);
    void slotRecentDocContextMenuRequest(const QPoint &pos);

    /**
     * Once all files in the recent documents model are checked, cleanup the UI if the model is empty
     */
    void slotRecentFilesModelIsUpToDate();

    void slotScrollerStateChanged(QScroller::State state){ KisKineticScroller::updateCursor(this, state); }

    bool isDevelopmentBuild();

#ifdef ENABLE_UPDATERS
    void slotToggleUpdateChecks(bool state);
    void slotRunVersionUpdate();
    void slotSetUpdateStatus(KisUpdaterStatus updateStatus);
    void slotShowUpdaterErrorDetails();
#endif

protected:

    // QWidget overrides
    void dragEnterEvent(QDragEnterEvent * event) override;
    void dropEvent(QDropEvent * event) override;
    void dragMoveEvent(QDragMoveEvent * event) override;
    void dragLeaveEvent(QDragLeaveEvent * event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;


private:
    void showDevVersionHighlight();

    static void updateShortcutLink(QToolButton *button, QLabel *label, QAction *action);

    KisMainWindow *m_mainWindow {nullptr};

    // keeping track of link colors with theme change
    QColor textColor;
    QColor backgroundColor;
    QColor blendedColor;
    QString blendedStyle;

#ifdef ENABLE_UPDATERS
    void setupUpdater();
    void updateVersionUpdaterFrame();

    QScopedPointer<KisUpdaterBase> m_versionUpdater;
    KisUpdaterStatus m_updaterStatus;
    bool m_updateChecksAllowed {false};

    QCheckBox *m_chkCheckForUpdates {nullptr};
    QFrame *m_updaterFrame {nullptr};
    QLabel *m_versionNotificationLabel {nullptr};
    QPushButton *m_bnVersionUpdate {nullptr};
    QPushButton *m_bnErrorDetails {nullptr};
#endif
};

#endif // KISWELCOMEPAGEWIDGET_H
