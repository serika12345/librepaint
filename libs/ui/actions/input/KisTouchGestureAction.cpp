/*
 * SPDX-FileCopyrightText: 2022 Sharaf Zaman <shzam@sdf.org>
 *
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "KisTouchGestureAction.h"
#include "KisResourceTypes.h"
#include <klocalizedstring.h>
#include "kis_abstract_input_action.h"
#include <application/ui/workspace/KisMainWindow.h>
#include <application/ui/orchestration/KisPart.h>
#include <QAction>
#include <QCursor>
#include <QMenu>
#include <QTouchEvent>
#include <kactioncollection.h>
#include <qhash.h>
#include <qhashfunctions.h>
#include <qlogging.h>
#include <QtGlobal>

namespace {
constexpr int RepeatIntervalMs = 150;

QPoint globalCenter(QEvent *event)
{
    const auto *touchEvent = dynamic_cast<QTouchEvent *>(event);
    if (!touchEvent || touchEvent->touchPoints().isEmpty()) {
        return QCursor::pos();
    }
    QPointF sum;
    for (const QTouchEvent::TouchPoint &point : touchEvent->touchPoints()) {
        sum += point.screenPos();
    }
    return (sum / touchEvent->touchPoints().size()).toPoint();
}
}

KisTouchGestureAction::KisTouchGestureAction()
    : KisAbstractInputAction("Touch Gestures")
{
    setName(i18n("Touch Gestures"));
    setDescription(i18n("The Touch Gestures actions launch a single action for the specified gesture"));

    QHash<QString, int> shortcuts;
    shortcuts.insert(i18n("Undo"), UndoActionShortcut);
    shortcuts.insert(i18n("Redo"), RedoActionShortcut);
    shortcuts.insert(i18n("Toggle Canvas Only Mode"), ToggleCanvasOnlyShortcut);
    shortcuts.insert(i18n("Toggle Eraser"), ToggleEraserMode);
    shortcuts.insert(i18n("Toggle Eraser Preset"), ToggleEraserPreset);
    shortcuts.insert(i18n("Reset Display"), ResetDisplay);
    shortcuts.insert(i18n("Toggle Previous Brush Preset"), PreviousPresetShortcut);
    shortcuts.insert(i18n("Color Sampler"), ColorSampler);
    shortcuts.insert(i18n("Deselect"), Deselect);
    shortcuts.insert(i18n("Activate Next Layer"), NextLayer);
    shortcuts.insert(i18n("Activate Previous Layer"), PreviousLayer);
    shortcuts.insert(i18n("Activate Freehand Brush Tool"), FreehandBrush);
    shortcuts.insert(i18n("Freehand Selection Tool"), KisToolSelectContiguous);
    shortcuts.insert(i18n("Activate Move Tool"), KisToolMove);
    shortcuts.insert(i18n("Activate Transform Tool"), KisToolTransform);
    shortcuts.insert(i18n("Clear Layer"), ClearLayer);
    shortcuts.insert(i18n("Cut, Copy and Paste Menu"), CopyPasteMenu);
    shortcuts.insert(i18n("Undo Repeatedly While Held"), RepeatUndo);
    shortcuts.insert(i18n("Redo Repeatedly While Held"), RepeatRedo);
    setShortcutIndexes(shortcuts);

    m_repeatTimer.setInterval(RepeatIntervalMs);
    QObject::connect(&m_repeatTimer, &QTimer::timeout, &m_repeatTimer, [this]() {
        trigger(m_shortcut == RepeatUndo ? QStringLiteral("edit_undo") : QStringLiteral("edit_redo"));
    });
}

void KisTouchGestureAction::begin(int shortcut, QEvent *event)
{
    m_shortcut = shortcut;
    m_globalPosition = globalCenter(event);

    if (shortcut == RepeatUndo || shortcut == RepeatRedo) {
        trigger(shortcut == RepeatUndo ? QStringLiteral("edit_undo") : QStringLiteral("edit_redo"));
        m_repeatTimer.start();
    }
}

void KisTouchGestureAction::inputEvent(QEvent *event)
{
    // The fingers lift one after another, and the first one ends the hold.
    const auto *touchEvent = dynamic_cast<QTouchEvent *>(event);
    if (touchEvent && (touchEvent->touchPointStates() & Qt::TouchPointReleased)) {
        m_repeatTimer.stop();
    }
}

void KisTouchGestureAction::end(QEvent *event)
{
    Q_UNUSED(event)

    QString actionName;
    switch (m_shortcut) {
    case UndoActionShortcut:
        actionName = QStringLiteral("edit_undo");
        break;
    case RedoActionShortcut:
        actionName = QStringLiteral("edit_redo");
        break;
    case ToggleCanvasOnlyShortcut:
        actionName = QStringLiteral("view_show_canvas_only");
        break;
    case ToggleEraserMode:
        actionName = QStringLiteral("erase_action");
        break;
    case ResetDisplay:
        actionName = QStringLiteral("reset_display");
        break;
    case PreviousPresetShortcut:
        actionName = QStringLiteral("previous_preset");
        break;
    case ColorSampler:
        actionName = QStringLiteral("KritaSelected/KisToolColorSampler");
        break;
    case Deselect:
        actionName = QStringLiteral("deselect");
        break;
    case NextLayer:
        actionName = QStringLiteral("activateNextLayer");
        break;
    case PreviousLayer:
        actionName = QStringLiteral("activatePreviousLayer");
        break;
    case FreehandBrush:
        actionName = QStringLiteral("KritaShape/KisToolBrush");
        break;
    case KisToolSelectContiguous:
        actionName = QStringLiteral("KisToolSelectOutline");
        break;
    case KisToolMove:
        actionName = QStringLiteral("KritaTransform/KisToolMove");
        break;
    case KisToolTransform:
        actionName = QStringLiteral("KisToolTransform");
        break;
    case ToggleEraserPreset:
        actionName = QStringLiteral("eraser_preset_action");
        break;
    case ClearLayer:
        actionName = QStringLiteral("clear");
        break;
    case CopyPasteMenu:
        showCopyPasteMenu(m_globalPosition);
        return;
    case RepeatUndo:
    case RepeatRedo:
        m_repeatTimer.stop();
        return;
    }

    if (actionName.isEmpty()) {
        qWarning("KisTouchGestureAction: Unhandled shortcut %d", m_shortcut);
    } else {
        trigger(actionName);
    }
}

void KisTouchGestureAction::trigger(const QString &actionName)
{
    KisMainWindow *mainWindow = KisPart::instance()->currentMainwindow();
    QAction *action = mainWindow ? mainWindow->actionCollection()->action(actionName) : nullptr;
    if (action) {
        action->trigger();
    } else {
        qWarning("KisTouchGestureAction: unable to find action '%s' for shortcut %d",
                 qUtf8Printable(actionName),
                 m_shortcut);
    }
}

void KisTouchGestureAction::showCopyPasteMenu(const QPoint &globalPosition)
{
    KisMainWindow *mainWindow = KisPart::instance()->currentMainwindow();
    if (!mainWindow) {
        return;
    }

    auto *menu = new QMenu(mainWindow);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    // Rows that a finger can hit
    menu->setStyleSheet(QStringLiteral("QMenu::item { padding: 12px 28px; }"));

    const QStringList actionNames {
        QStringLiteral("edit_cut"),
        QStringLiteral("edit_copy"),
        QStringLiteral("copy_merged"),
        QStringLiteral("edit_paste"),
        QStringLiteral("duplicatelayer"),
        QStringLiteral("cut_selection_to_new_layer"),
    };
    for (const QString &name : actionNames) {
        if (QAction *action = mainWindow->actionCollection()->action(name)) {
            menu->addAction(action);
        }
    }

    // The touch sequence is still being delivered. A popup that opens inside
    // it would take the end of the sequence as a press outside.
    QTimer::singleShot(0, menu, [menu, globalPosition]() {
        menu->popup(globalPosition);
    });
}

int KisTouchGestureAction::priority() const
{
    return 6;
}
