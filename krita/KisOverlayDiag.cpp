/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisOverlayDiag.h"

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMetaObject>
#include <QTimer>
#include <QWidget>
#include <klocalizedstring.h>

#include <application/ui/orchestration/KisPart.h>
#include <application/ui/workspace/KisMainWindow.h>
#include <application/ui/workspace/KisView.h>
#include <application/ui/workspace/KisViewManager.h>
#include <canvas/kis_canvas2.h>
#include <kactioncollection.h>

#ifdef Q_OS_ANDROID
#include <android/log.h>
#endif

namespace
{

void diagLog(const QString &message)
{
#ifdef Q_OS_ANDROID
    __android_log_print(ANDROID_LOG_INFO, "LibrePaintDiag", "%s", qUtf8Printable(message));
#else
    qInfo().noquote() << "[overlay-diag]" << message;
#endif
}

QString describe(QWidget *widget)
{
    if (!widget) {
        return QStringLiteral("none");
    }
    const QPoint origin = widget->mapToGlobal(QPoint(0, 0));
    return QStringLiteral("%1,%2 %3x%4 visible=%5")
        .arg(origin.x())
        .arg(origin.y())
        .arg(widget->width())
        .arg(widget->height())
        .arg(widget->isVisible() ? 1 : 0);
}

QString parentClass(QWidget *widget)
{
    QWidget *parent = widget ? widget->parentWidget() : nullptr;
    return parent ? QString::fromLatin1(parent->metaObject()->className())
                  : QStringLiteral("none");
}

QWidget *findOverlay(QWidget *root, const char *className)
{
    if (!root) {
        return nullptr;
    }
    const QList<QWidget *> widgets = root->findChildren<QWidget *>();
    for (QWidget *candidate : widgets) {
        if (qstrcmp(candidate->metaObject()->className(), className) == 0) {
            return candidate;
        }
    }
    return nullptr;
}

class OverlayDiag : public QObject
{
public:
    explicit OverlayDiag(const QString &state)
        : m_state(state)
    {
        m_timer.setInterval(500);
        connect(&m_timer, &QTimer::timeout, this, [this] { poll(); });
        m_timer.start();
    }

private:
    void poll()
    {
        if (!KisPart::exists()) {
            return;
        }

        KisMainWindow *window = KisPart::instance()->currentMainwindow();
        if (!window || !window->isVisible()) {
            return;
        }

        KisView *view = window->activeView();
        if (!view || !view->document() || !view->canvasBase()) {
            return;
        }

        KisCanvas2 *canvas = view->canvasBase();
        QWidget *canvasWidget = canvas ? canvas->canvasWidget() : nullptr;
        if (!canvasWidget || !canvasWidget->isVisible()) {
            return;
        }

        m_timer.stop();
        // Wait for the document load and the first frames to settle so that
        // the component's own update is visible in the layer counters.
        QTimer::singleShot(5000, this, [this, window, canvasWidget] {
            run(window, canvasWidget);
        });
    }

    void run(KisMainWindow *window, QWidget *canvasWidget)
    {
        diagLog(QStringLiteral("state=%1 canvas=%2").arg(m_state, describe(canvasWidget)));

        if (m_state == QLatin1String("palette")) {
            openPalette(window, canvasWidget);
        } else if (m_state == QLatin1String("preset")) {
            openPresetPopup(window);
        } else if (m_state == QLatin1String("selection")) {
            openSelectionPanel(window);
        } else if (m_state == QLatin1String("menu")) {
            openMenu(window);
        } else if (m_state == QLatin1String("dialog")) {
            openDialog(window);
        } else {
            diagLog(QStringLiteral("unknown state"));
        }
    }

    void openPalette(KisMainWindow *window, QWidget *canvasWidget)
    {
        // The palette is a child widget of the canvas, so the class name finds
        // it without including the popup interface header that only the input
        // library exports.
        QWidget *palette = findOverlay(canvasWidget, "KisPopupPalette");
        if (!palette) {
            palette = findOverlay(window, "KisPopupPalette");
        }
        if (!palette) {
            diagLog(QStringLiteral("palette missing"));
            return;
        }
        palette->adjustSize();
        const QSize size = palette->size();
        QWidget *parent = palette->parentWidget();
        const QPoint globalCentre = canvasWidget->mapToGlobal(canvasWidget->rect().center());
        const QPoint topLeft = globalCentre - QPoint(size.width() / 2, size.height() / 2);
        palette->move(parent ? parent->mapFromGlobal(topLeft) : topLeft);
        palette->show();
        palette->raise();
        diagLog(QStringLiteral("palette=%1 parent=%2")
                    .arg(describe(palette), parentClass(palette)));
    }

    void openPresetPopup(KisMainWindow *window)
    {
        const QString tooltip = i18n("Choose brush preset");
        QWidget *button = nullptr;
        const QList<QWidget *> widgets = window->findChildren<QWidget *>();
        for (QWidget *candidate : widgets) {
            if (candidate->toolTip() == tooltip) {
                button = candidate;
                break;
            }
        }
        if (!button) {
            diagLog(QStringLiteral("preset button missing"));
            return;
        }
        QMetaObject::invokeMethod(button, "showPopupWidget");
        diagLog(QStringLiteral("preset_button=%1").arg(describe(button)));
        QTimer::singleShot(1000, this, [this] { logTopLevelWindows(); });
    }

    void openSelectionPanel(KisMainWindow *window)
    {
        KisKActionCollection *actions = window->viewManager()->actionCollection();
        QAction *enable = actions ? actions->action(QStringLiteral("enable_sap")) : nullptr;
        QAction *selectAll = actions ? actions->action(QStringLiteral("select_all")) : nullptr;
        if (enable && !enable->isChecked()) {
            enable->trigger();
        }
        if (selectAll) {
            selectAll->trigger();
        }
        diagLog(QStringLiteral("selection enable=%1 select_all=%2")
                    .arg(enable ? (enable->isChecked() ? 1 : 0) : -1)
                    .arg(selectAll ? 1 : 0));
    }

    void openMenu(KisMainWindow *window)
    {
        QMenuBar *menuBar = window->menuBar();
        QMenu *menu = nullptr;
        if (menuBar) {
            const QList<QAction *> actions = menuBar->actions();
            for (QAction *action : actions) {
                if (action->menu() && !action->menu()->isEmpty()) {
                    menu = action->menu();
                    break;
                }
            }
        }
        if (!menu) {
            diagLog(QStringLiteral("menu missing"));
            return;
        }
        menu->popup(menuBar->mapToGlobal(QPoint(20, 20)));
        diagLog(QStringLiteral("menu=%1 actions=%2")
                    .arg(describe(menu))
                    .arg(menu->actions().size()));
        QTimer::singleShot(1000, this, [this] { logTopLevelWindows(); });
    }

    void openDialog(KisMainWindow *window)
    {
        KisKActionCollection *actions = window->viewManager()->actionCollection();
        QAction *configure = actions ? actions->action(QStringLiteral("options_configure")) : nullptr;
        diagLog(QStringLiteral("dialog action=%1").arg(configure ? 1 : 0));
        if (configure) {
            // The configuration dialog runs a modal loop. The host reads the
            // layers from outside while the dialog is open.
            QTimer::singleShot(0, configure, [configure] { configure->trigger(); });
        }
        QTimer::singleShot(1000, this, [this] { logTopLevelWindows(); });
    }

    void logTopLevelWindows()
    {
        const QList<QWidget *> windows = QApplication::topLevelWidgets();
        for (QWidget *widget : windows) {
            if (!widget->isVisible()) {
                continue;
            }
            diagLog(QStringLiteral("window class=%1 rect=%2 flags=%3")
                        .arg(QString::fromLatin1(widget->metaObject()->className()),
                             describe(widget))
                        .arg(quint32(widget->windowFlags())));
        }
    }

    QString m_state;
    QTimer m_timer;
};

} // namespace

void startOverlayDiagnostics()
{
    const QString state = qEnvironmentVariable("LIBREPAINT_UI_OVERLAY_DIAG");
    if (state.isEmpty()) {
        return;
    }
    // The object has no parent so that it lives until the application exits.
    new OverlayDiag(state);
}
