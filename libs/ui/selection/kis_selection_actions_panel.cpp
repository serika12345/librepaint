
/*
 *  SPDX-FileCopyrightText: 2025 Ross Rosales <ross.erosales@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "selection/kis_selection_actions_panel.h"
#include "selection/kis_selection_actions_panel_source_p.h"
#include "canvas/KisCanvasOverlay.h"
#include "canvas/kis_canvas_widget_base.h"
#include "application/ui/workspace/KisViewManager.h"
#include "kis_canvas2.h"

#include <QAbstractButton>
#include <QAction>
#include <QGuiApplication>
#include <QList>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRegion>
#include <QTabletEvent>
#include <QTimer>
#include <QTouchEvent>
#include <QWidget>
#include <QWindow>
#include <qcontainerfwd.h>
#include <QtGlobal>
#include <qnamespace.h>
#include <qobject.h>
#include <qobjectdefs.h>

namespace Source = KisSelectionActionsPanelSource;

static constexpr int BUTTON_SIZE = 30;
static constexpr int BUFFER_SPACE = 5;

static constexpr int BIG_BUFFER_SPACE_X = 30;
static constexpr int BIG_BUFFER_SPACE_Y = 30;

// The bar outline is drawn just outside the buttons. The container carries
// that margin so the mask and the paint area hold the whole bar.
static constexpr int CONTAINER_MARGIN = 6;



struct KisSelectionActionsPanel::Private {
    Private()
    {
    }
    KisViewManager *m_viewManager = nullptr;

    bool m_pressed = false;
    bool m_visible = false;
    bool m_enabled = true;

    struct DragHandle {
        QPoint position = QPoint(0, 0);
        QPoint dragOrigin = QPoint(0, 0);
        QPoint dragOffset = QPoint(0, 0);
    };

    DragHandle m_dragHandle;

    KisCanvasOverlay *m_overlay {nullptr};
    QPointer<QWidget> m_container;
    QPointer<QWidget> m_canvasWidget;
    QSize m_lastCanvasSize;
    QWidget *m_handleWidget {nullptr};
    QList<QAbstractButton *> m_buttons;
    int m_buttonCount = 1;

    int m_actionBarWidth = m_buttonCount * BUTTON_SIZE;
    int m_actionBarHeight = BUTTON_SIZE;
    int m_innerActionBarWidth = (m_buttonCount - 1) * BUTTON_SIZE;
    int m_innerActionBarHeight = BUTTON_SIZE;

    QAction *disable_action {nullptr};
    QAction *configure_action {nullptr};

    Orientation orientation = Orientation::Horizontal;
    Position position = Position::Bottom;
    Behavior behavior = Behavior::FreeFloating;

    int sapPinButtonIndex = {-1};
};



KisSelectionActionsPanel::KisSelectionActionsPanel(KisViewManager *viewManager)
    : d(new Private)
{
    d->m_viewManager = viewManager;
    Source::initializeLegacyPosition();

    // Setup buttons...
    const QVector<Source::ActionButtonData> data = Source::actionButtons();
    QWidget *canvas = Source::canvasWidget(viewManager);
    for (int i = 0; i < data.length(); i++) {
        const Source::ActionButtonData &buttonData = data[i];
        QAbstractButton *button = Source::createActionButton(buttonData, BUTTON_SIZE, canvas);
        button->setObjectName(buttonData.iconName);
        Source::connectActionButton(button, viewManager, buttonData.action);
        connect(button, SIGNAL(customContextMenuRequested(QPoint)), this, SLOT(showContextMenu(QPoint)));
        d->m_buttons.append(button);

        if (buttonData.action == Source::Action::TogglePin) {
            d->sapPinButtonIndex = i;
            button->setCheckable(true);
        }
    }
    d->m_buttonCount = d->m_buttons.size() + 1;

    d->m_handleWidget = Source::createHandle(BUTTON_SIZE, d->orientation, canvas);
    d->m_handleWidget->setObjectName(QStringLiteral("selection-actions-handle"));
    connect(d->m_handleWidget, SIGNAL(customContextMenuRequested(QPoint)), this, SLOT(showContextMenu(QPoint)));

    d->disable_action = Source::createDisableAction(this);
    connect(d->disable_action, SIGNAL(triggered()), SLOT(disableSelectionActionsPanel()));

    d->configure_action = Source::configureAction(viewManager);
    connect(d->configure_action, SIGNAL(triggered()), SLOT(configureSelectionActionsPanel()));

    // One container carries the whole bar, so the canvas needs one overlay
    // instead of one native window per button and the handle.
    d->m_container = new QWidget(canvas);
    d->m_container->setObjectName(QStringLiteral("selection-actions-overlay"));
    d->m_container->setAttribute(Qt::WA_TranslucentBackground);
    d->m_container->installEventFilter(this);
    for (QAbstractButton *button : d->m_buttons) {
        button->setParent(d->m_container);
    }
    d->m_handleWidget->setParent(d->m_container);

    d->m_overlay = new KisCanvasOverlay(d->m_container, this);
    if (canvas) {
        d->m_overlay->attach(canvas);
        d->m_canvasWidget = canvas;
        d->m_lastCanvasSize = canvas->size();
    }

    Source::connectEnvironment(viewManager, this);
    d->m_dragHandle.dragOffset = Source::dragOffset();

    configChanged(true);

}

KisSelectionActionsPanel::~KisSelectionActionsPanel()
{
    // In NativeChild mode the container is an own window, so the canvas does
    // not own it. Destroy the overlay first so it can drop the event filter
    // before the content goes away.
    delete d->m_overlay;
    d->m_overlay = nullptr;
    delete d->m_container;
    d->m_container = nullptr;
}

void KisSelectionActionsPanel::draw(QPainter &painter, const KoColorDisplayRendererInterface *displayRendererInterface)
{
    Q_UNUSED(displayRendererInterface);

    if (!Source::hasSelection(d->m_viewManager) || !d->m_enabled || !d->m_visible) {
        return;
    }

    // The bar, its buttons and the handle are painted by the overlay. Only
    // the marker that follows a moving panel stays in the decoration.
    if (d->m_pressed && d->behavior == Behavior::FreeFloating) {
        drawAnchorWhileMoving(painter);
    }
}

void KisSelectionActionsPanel::setOrientation(Orientation mode)
{
    d->orientation = mode;
    Source::setHandleOrientation(d->m_handleWidget, mode);
    recalculateDimensions();

    //Recalcute the position of the bar to be inside the canvas
    updatePositioning();
}

void KisSelectionActionsPanel::setHandleEnabled(bool enabled)
{
    if (enabled && !d->m_handleWidget->isEnabled()) {
        d->m_handleWidget->setEnabled(enabled);
        d->m_buttonCount++;
    }

    if (!enabled && d->m_handleWidget->isEnabled()) {
        d->m_handleWidget->setEnabled(enabled);
        d->m_buttonCount--;
    }
    recalculateDimensions();
}

QPoint KisSelectionActionsPanel::getFixedPosition() const
{
    QWidget *canvasWidget = Source::canvasWidget(d->m_viewManager);
    if (!canvasWidget) {
        return QPoint();
    }

    QRect canvasBounds = canvasWidget->rect();
    QPoint result = QPoint();

    switch (d->position) {
    case Position::Bottom:
        result.setY(canvasBounds.bottom());
        result.setX((canvasBounds.width() - d->m_actionBarWidth) / 2);
        break;
    case Position::BottomLeft:
        result.setY(canvasBounds.bottom());
        result.setX(canvasBounds.left());
        break;
    case Position::BottomRight:
        result.setY(canvasBounds.bottom());
        result.setX(canvasBounds.right());
        break;
    case Position::Left:
        result.setY((canvasBounds.height() - d->m_actionBarHeight) / 2);
        result.setX(canvasBounds.left());
        break;
    case Position::Right:
        result.setY((canvasBounds.height() - d->m_actionBarHeight) / 2);
        result.setX(canvasBounds.right());
        break;
    case Position::Top:
        result.setY(canvasBounds.top());
        result.setX((canvasBounds.width() - d->m_actionBarWidth) / 2);
        break;
    case Position::TopLeft:
        result.setY(canvasBounds.top());
        result.setX(canvasBounds.left());
        break;
    case Position::TopRight:
        result.setY(canvasBounds.top());
        result.setX(canvasBounds.right());
        break;
    }

    return clipPositionToCanvasBoundaries(result, canvasWidget);
}

void KisSelectionActionsPanel::recalculateDimensions()
{
    if (!d->m_handleWidget) return;

    if (d->orientation == Orientation::Horizontal) {
        d->m_innerActionBarHeight = d->m_actionBarHeight = BUTTON_SIZE;
        d->m_innerActionBarWidth = d->m_actionBarWidth = BUTTON_SIZE * d->m_buttonCount;
        if (d->m_handleWidget->isEnabled()) {
            d->m_innerActionBarWidth = BUTTON_SIZE * (d->m_buttonCount - 1);
        }
    } else if (d->orientation == Orientation::Vertical) {
        d->m_innerActionBarHeight = d->m_actionBarHeight = BUTTON_SIZE * d->m_buttonCount;
        d->m_innerActionBarWidth = d->m_actionBarWidth = BUTTON_SIZE;
        if (d->m_handleWidget->isEnabled()) {
            d->m_innerActionBarHeight = BUTTON_SIZE * (d->m_buttonCount - 1);
        }
    }

    movePanelWidgets();
}

void KisSelectionActionsPanel::setVisible(bool p_visible)
{
    QWidget *canvasWidget = Source::canvasWidget(d->m_viewManager);
    if (!canvasWidget) {
        return;
    }

    p_visible &= d->m_enabled;

    const bool VISIBILITY_CHANGED = d->m_visible != p_visible;
    if (!VISIBILITY_CHANGED) {
        return;
    }

    d->configure_action->setVisible(p_visible && Source::hasSelection(d->m_viewManager));

    // movePanelWidgets() uses d->m_visible to decide whether to make the widgets
    // visible or not
    d->m_visible = p_visible;

    if (Source::hasSelection(d->m_viewManager) && p_visible) { // Now visible!
        d->m_handleWidget->installEventFilter(this);
        updatePositioning();
        if (d->m_overlay) {
            d->m_overlay->setVisible(true);
        }
    } else { // Now hidden!
        d->m_handleWidget->removeEventFilter(this);

        for (QAbstractButton *button : d->m_buttons) {
            button->hide();
        }
        d->m_handleWidget->hide();
        if (d->m_overlay) {
            d->m_overlay->setVisible(false);
        }

        d->m_pressed = false;
    }
}

void KisSelectionActionsPanel::setEnabled(bool enabled)
{

    bool configurationChanged = enabled != d->m_enabled;

    d->configure_action->setVisible(enabled && Source::hasSelection(d->m_viewManager));

    d->m_enabled = enabled;
    if (configurationChanged) {
        // Reset visibility when configuration changes
        setVisible(enabled);
    }
}

bool KisSelectionActionsPanel::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == d->m_container) {
        if (event->type() == QEvent::Paint) {
            paintContainer();
            return true;
        }
        if (event->type() == QEvent::Show) {
            applyInputMask();
        }

        // The bar background is not a drag handle. Leave these events to the
        // container, which ignores them so the canvas below receives them.
        return false;
    }

    if (obj != d->m_handleWidget) {
        return QObject::eventFilter(obj, event);
    }

    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        const QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);
        return handlePress(event, mouseEventPos(mouseEvent), mouseEvent->button());
    }
    case QEvent::TabletPress: {
        const QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
        return handlePress(event, tabletEventPos(tabletEvent));
    }
    case QEvent::TouchBegin: {
        const QTouchEvent *touchEvent = static_cast<QTouchEvent *>(event);
        QPoint pos;
        if (touchEventPos(touchEvent, pos)) {
            return handlePress(event, pos);
        }
        break;
    }

    case QEvent::MouseMove:
        if (d->m_pressed) {
            const QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);
            return handleMove(event, mouseEventPos(mouseEvent));
        }
        break;
    case QEvent::TabletMove:
        if (d->m_pressed) {
            const QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
            return handleMove(event, tabletEventPos(tabletEvent));
        }
        break;
    case QEvent::TouchUpdate:
        if (d->m_pressed) {
            const QTouchEvent *touchEvent = static_cast<QTouchEvent *>(event);
            QPoint pos;
            if (touchEventPos(touchEvent, pos)) {
                return handleMove(event, pos);
            }
        }
        break;

    case QEvent::MouseButtonRelease:
    case QEvent::TabletRelease:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
        if (d->m_pressed) {
            return handleRelease(event);
        }
        break;

    default:
        break;
    }
    return false;
}


void KisSelectionActionsPanel::canvasWidgetChanged(KisCanvasWidgetBase* canvas)
{
    QWidget *canvasWidget = Source::canvasWidget(canvas);
    if (!canvasWidget || !d->m_overlay) {
        return;
    }

    d->m_overlay->attach(canvasWidget);
    d->m_canvasWidget = canvasWidget;
    d->m_lastCanvasSize = canvasWidget->size();

    if (d->m_visible) {
        d->m_overlay->setVisible(true);
        updatePositioning();
    }
}

void KisSelectionActionsPanel::updatePositioning()
{
    if (d->m_visible) {
        d->m_dragHandle.position = currentTopLeftPosition();
        movePanelWidgets();
    }
}

QPoint KisSelectionActionsPanel::clipPositionToCanvasBoundaries(QPoint position, QWidget *canvasWidget) const
{
    QRect canvasBounds = canvasWidget->rect();

    const int ACTION_BAR_WIDTH = d->m_actionBarWidth;
    const int ACTION_BAR_HEIGHT = d->m_actionBarHeight;

    int pos_x_min = canvasBounds.left() + BUFFER_SPACE;
    int pos_x_max = canvasBounds.right() - ACTION_BAR_WIDTH - BUFFER_SPACE;

    int pos_y_min = canvasBounds.top() + BUFFER_SPACE;
    int pos_y_max = canvasBounds.bottom() - ACTION_BAR_HEIGHT - BUFFER_SPACE;

    //Ensure that max is always bigger than min
    //If the window is small enough max could be smaller than min
    if (pos_x_max < pos_x_min) {
        pos_x_max = pos_x_min;
    }

    //It is pretty implausible for it to happen vertically but better safe than sorry
    if (pos_y_max < pos_y_min) {
        pos_y_max = pos_y_min;
    }

    position.setX(qBound(pos_x_min, position.x(), pos_x_max));
    position.setY(qBound(pos_y_min, position.y(), pos_y_max));

    return position;
}

QPoint KisSelectionActionsPanel::horizontalFreeFloatingTopLeftPosition(bool calculateOnlyAnchor) const
{
    Position position = d->position;
    QRect selection = getWidgetSelectionRect().toRect();
    QPoint anchor = selection.center();
    QPoint offsetted = selection.center();
    qreal barHorizontalOffset = d->m_actionBarWidth;
    qreal barVerticalOffset = d->m_actionBarHeight;

    switch (position) {
        case Position::Top:
        case Position::Bottom:
            anchor = QPoint(selection.center().x(), 0);
            offsetted = anchor - QPoint(barHorizontalOffset/2, 0);
        break;
        case Position::TopLeft:
        case Position::BottomLeft:
            anchor = QPoint(selection.left(), 0);
            offsetted = anchor;
        break;
        case Position::TopRight:
        case Position::BottomRight:
            anchor = QPoint(selection.right(), 0);
            offsetted = anchor - QPoint(barHorizontalOffset, 0);
        break;


        case Position::Left:
            anchor = QPoint(selection.left(), 0);
            offsetted = anchor - QPoint(barHorizontalOffset + BIG_BUFFER_SPACE_X, 0);
        break;

        case Position::Right:
            anchor = QPoint(selection.right(), 0);
            offsetted = anchor + QPoint(BIG_BUFFER_SPACE_X, 0);
        break;
    }

    switch (position) {
        case Position::Top:
        case Position::TopLeft:
        case Position::TopRight:
            anchor += QPoint(0, selection.top());
            offsetted += QPoint(0, selection.top() - BIG_BUFFER_SPACE_Y - barVerticalOffset);
        break;
        case Position::Bottom:
        case Position::BottomLeft:
        case Position::BottomRight:
            anchor += QPoint(0, selection.bottom());
            offsetted += QPoint(0, selection.bottom() + BIG_BUFFER_SPACE_Y);
        break;

        case Position::Left:
        case Position::Right:
            anchor += QPoint(0, selection.center().y());
            offsetted += QPoint(0, selection.center().y() - barVerticalOffset/2);
        break;

    }

    if (calculateOnlyAnchor) {
        return anchor;
    }
    return offsetted;

}

QPoint KisSelectionActionsPanel::verticalFreeFloatingTopLeftPosition(bool calculateOnlyAnchor) const
{
    Position position = d->position;
    QRect selection = getWidgetSelectionRect().toRect();
    QPoint anchor = selection.center();
    QPoint offsetted = selection.center();
    qreal barVerticalOffset = d->m_actionBarHeight;
    qreal barHorizontalOffset = d->m_actionBarWidth;

    switch (position) {
        case Position::Left:
        case Position::Right:
            anchor = QPoint(0, selection.center().y());
            offsetted = -QPoint(0, barVerticalOffset/2);
        break;
        case Position::TopLeft:
        case Position::TopRight:
            anchor = QPoint(0, selection.top());
            offsetted = QPoint();
        break;
        case Position::BottomLeft:
        case Position::BottomRight:
            anchor = QPoint(0, selection.bottom());
            offsetted = -QPoint(0, barVerticalOffset);
        break;

        case Position::Top:
            anchor = QPoint(0, selection.top());
            offsetted = -QPoint(0, barVerticalOffset + BIG_BUFFER_SPACE_Y);
        break;

        case Position::Bottom:
            anchor = QPoint(0, selection.bottom());
            offsetted = QPoint(0, BIG_BUFFER_SPACE_Y);
        break;
    }

    switch (position) {
        case Position::Left:
        case Position::TopLeft:
        case Position::BottomLeft:
            anchor += QPoint(selection.left(), 0);
            offsetted += QPoint(- BIG_BUFFER_SPACE_X - barHorizontalOffset, 0);
        break;
        case Position::Right:
        case Position::TopRight:
        case Position::BottomRight:
            anchor += QPoint(selection.right(), 0);
            offsetted += QPoint(BIG_BUFFER_SPACE_X, 0);
        break;

        case Position::Top:
        case Position::Bottom:
            anchor += QPoint(selection.center().x(), 0);
            offsetted += QPoint(- barHorizontalOffset/2, 0);
        break;
    }

    if (calculateOnlyAnchor) {
        return anchor;
    }
    return anchor + offsetted;
}

QRectF KisSelectionActionsPanel::getWidgetSelectionRect() const
{
    return d->m_viewManager ? Source::selectionRect(d->m_viewManager) : QRectF();
}

QPoint KisSelectionActionsPanel::freeFloatingInitialTopLeftPosition(bool calculateOnlyAnchor) const
{
    if (d->orientation == Orientation::Horizontal) {
        return horizontalFreeFloatingTopLeftPosition(calculateOnlyAnchor);
    } else {
        return verticalFreeFloatingTopLeftPosition(calculateOnlyAnchor);
    }
}

QPoint KisSelectionActionsPanel::currentTopLeftPosition() const
{
    if (d->behavior == Behavior::Fixed) {
        return getFixedPosition();
    }

    QPoint widgetTopLeftPosition = freeFloatingInitialTopLeftPosition();
    widgetTopLeftPosition += d->m_dragHandle.dragOffset;

    return clipPositionToCanvasBoundaries(widgetTopLeftPosition,
                                           Source::canvasWidget(d->m_viewManager));
}

void KisSelectionActionsPanel::drawAnchorWhileMoving(QPainter &painter) const
{
    painter.save();

    QPen pen = painter.pen();
    pen.setStyle(Qt::CustomDashLine);
    pen.setDashPattern({6, 6});
    pen.setColor(Qt::darkGray);
    painter.setPen(pen);
    QPoint initial = freeFloatingInitialTopLeftPosition(true);
    QPoint offset = QPoint(d->m_actionBarWidth/2, d->m_actionBarHeight/2);
    painter.drawLine(QLine(initial, d->m_dragHandle.position + offset));

    int xSize = 8;
    pen.setStyle(Qt::SolidLine);
    painter.setPen(pen);

    painter.drawLine(initial + QPoint(xSize, xSize), initial - QPoint(xSize, xSize));
    painter.drawLine(initial + QPoint(xSize, -xSize), initial + QPoint(-xSize, xSize));

    painter.restore();
}

void KisSelectionActionsPanel::drawActionBarBackground(QPainter &painter,
                                                       const KoColorDisplayRendererInterface *displayRendererInterface,
                                                       const QPoint &barPosition) const
{
    Source::drawBackground(painter,
                           displayRendererInterface,
                           barPosition,
                           QSize(d->m_actionBarWidth, d->m_actionBarHeight),
                           QSize(d->m_innerActionBarWidth, d->m_innerActionBarHeight));
}

void KisSelectionActionsPanel::paintContainer()
{
    if (!d->m_container || !d->m_viewManager) {
        return;
    }

    const KoColorDisplayRendererInterface *displayRendererInterface =
        Source::displayRenderer(d->m_viewManager);
    if (!displayRendererInterface) {
        return;
    }

    QPainter painter(d->m_container);
    // The container is translucent; clear the whole surface so the margin
    // around the bar keeps the canvas visible through the native child.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(d->m_container->rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing, true);
    drawActionBarBackground(painter, displayRendererInterface,
                            QPoint(CONTAINER_MARGIN, CONTAINER_MARGIN));

    for (QAbstractButton *button : d->m_buttons) {
        Source::drawActionButton(button, painter, displayRendererInterface);
    }

    if (d->m_handleWidget->isEnabled()) {
        Source::drawHandle(d->m_handleWidget, painter, displayRendererInterface);
    }
}

bool KisSelectionActionsPanel::handlePress(QEvent *event, const QPoint &pos, Qt::MouseButton button)
{
    if (d->m_pressed) {
        event->accept();
        return true;
    }

    if (button == Qt::LeftButton) {
        d->m_pressed = true;
        d->m_dragHandle.dragOrigin = pos - d->m_dragHandle.dragOffset;
        Source::setHandleHeld(d->m_handleWidget, true);

        event->accept();
        return true;
    }

    return false;
}

bool KisSelectionActionsPanel::handleMove(QEvent *event, const QPoint &pos)
{
    QWidget *canvasWidget = Source::canvasWidget(d->m_viewManager);
    QPoint newPos = pos - d->m_dragHandle.dragOrigin;
    d->m_dragHandle.dragOffset = newPos;

    updatePositioning();

    canvasWidget->update();
    event->accept();
    return true;
}

bool KisSelectionActionsPanel::handleRelease(QEvent *event)
{
    Source::setHandleHeld(d->m_handleWidget, false);
    d->m_pressed = false;
    event->accept();

    Source::writeDragOffset(d->m_dragHandle.dragOffset);

    return true;
}

void KisSelectionActionsPanel::movePanelWidgets()
{
    //This function gets called on panel creation, when dragHandle is not initialized, so we need to handle that
    if (!d->m_handleWidget || !d->m_container)
        return;

    // don't show the widgets if the panel is hidden
    if (!d->m_visible)
        return;

    const QSize barSize(d->m_actionBarWidth, d->m_actionBarHeight);
    d->m_container->setGeometry(
        QRect(d->m_dragHandle.position - QPoint(CONTAINER_MARGIN, CONTAINER_MARGIN),
              barSize + QSize(2 * CONTAINER_MARGIN, 2 * CONTAINER_MARGIN)));

    const QPoint contentOrigin(CONTAINER_MARGIN, CONTAINER_MARGIN);
    if (d->orientation == Orientation::Vertical) {
        d->m_handleWidget->move(contentOrigin.x(),
                                contentOrigin.y() + d->m_buttons.size() * BUTTON_SIZE);
    } else if (d->orientation == Orientation::Horizontal) {
        d->m_handleWidget->move(contentOrigin.x() + d->m_buttons.size() * BUTTON_SIZE,
                                contentOrigin.y());
    }
    d->m_handleWidget->show();

    int i = 0;
    Q_FOREACH (QAbstractButton *button, d->m_buttons) {
        int buttonPosition = i * BUTTON_SIZE;

        if (d->orientation == Orientation::Vertical) {
            button->move(contentOrigin.x(), contentOrigin.y() + buttonPosition);
        } else if (d->orientation == Orientation::Horizontal) {
            button->move(contentOrigin.x() + buttonPosition, contentOrigin.y());
        }
        button->show();

        i++;
    }

    d->m_container->show();
    applyInputMask();
    d->m_container->update();
}

void KisSelectionActionsPanel::applyInputMask()
{
    // The bar keeps drawing its rounded outline including the rounded corners.
    // On Wayland only the buttons and the handle take input; the margin and
    // the rounded background let a press reach the canvas underneath. QWindow
    // documents setMask() as an input region on Wayland, and the Qt Wayland
    // platform plugin only updates the input region and the opaque area with
    // it, so the drawn buffer keeps the corners. The mask needs the window's
    // surface, so this runs after show().
    if (!d->m_overlay || !d->m_container ||
        d->m_overlay->mode() != KisCanvasOverlayMode::NativeChild ||
        !QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
        return;
    }

    QRegion inputRegion;
    for (QAbstractButton *button : d->m_buttons) {
        inputRegion += button->geometry();
    }
    if (d->m_handleWidget->isEnabled()) {
        inputRegion += d->m_handleWidget->geometry();
    }
    if (QWindow *window = d->m_container->windowHandle()) {
        window->setMask(inputRegion);
    }
}

QPoint KisSelectionActionsPanel::mouseEventPos(const QMouseEvent *mouseEvent)
{
    QWidget *canvasWidget = Source::canvasWidget(d->m_viewManager);
    if (!canvasWidget) {
        return QPoint();
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return canvasWidget->mapFromGlobal(mouseEvent->globalPosition().toPoint());
#else
    return canvasWidget->mapFromGlobal(mouseEvent->globalPos());
#endif
}

QPoint KisSelectionActionsPanel::tabletEventPos(const QTabletEvent *tabletEvent)
{
    QWidget *canvasWidget = Source::canvasWidget(d->m_viewManager);
    if (!canvasWidget) {
        return QPoint();
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return canvasWidget->mapFromGlobal(tabletEvent->globalPosition().toPoint());
#else
    return canvasWidget->mapFromGlobal(tabletEvent->globalPos());
#endif
}

bool KisSelectionActionsPanel::touchEventPos(const QTouchEvent *touchEvent, QPoint &outPos)
{
    QWidget *canvasWidget = Source::canvasWidget(d->m_viewManager);
    if (!canvasWidget) {
        return false;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (touchEvent->pointCount() < 1) {
        return false;
    } else {
        outPos = canvasWidget->mapFromGlobal(
            touchEvent->points().first().globalPosition().toPoint());
        return true;
    }
#else
    const QList<QTouchEvent::TouchPoint> &touchPoints = touchEvent->touchPoints();
    if (touchPoints.isEmpty()) {
        return false;
    } else {
        outPos = canvasWidget->mapFromGlobal(touchPoints.first().screenPos().toPoint());
        return true;
    }
#endif
}

void KisSelectionActionsPanel::showContextMenu(const QPoint &pos)
{
    QMenu menu = QMenu();
    menu.addAction(d->disable_action);
    menu.addAction(d->configure_action);
    menu.exec(pos);
}

void KisSelectionActionsPanel::disableSelectionActionsPanel()
{
    Source::disablePanel();
}

void KisSelectionActionsPanel::configureSelectionActionsPanel()
{
    Source::configurePanel(d->m_viewManager);
}

void KisSelectionActionsPanel::configChanged(bool skipResettingOffset)
{
    const Source::PanelConfig config = Source::panelConfig();
    setHandleEnabled(config.behavior != Behavior::Fixed);

    bool resetOffset = false;
    if (d->orientation != config.orientation) {
        resetOffset = true;
        setOrientation(config.orientation);
    }
    d->behavior = config.behavior;
    if (d->position != config.position) {
        resetOffset = true;
        d->position = config.position;
    }

    if (resetOffset && !skipResettingOffset) {
        d->m_dragHandle.dragOffset = QPoint();
        Source::writeDragOffset(QPoint());
    }

    if (d->sapPinButtonIndex >= 0 && d->m_buttons[d->sapPinButtonIndex] && d->m_buttons[d->sapPinButtonIndex]->isCheckable()) {
        d->m_buttons[d->sapPinButtonIndex]->setChecked(config.behavior == Behavior::Fixed);
    }

    updatePositioning();
}

void KisSelectionActionsPanel::canvasStateChanged()
{
    QWidget *canvasWidget = d->m_canvasWidget;
    if (d->m_overlay && canvasWidget && d->m_lastCanvasSize != canvasWidget->size()) {
        // Resizing the canvas can replace the platform surface below the
        // overlay. Reattach after the canvas has settled, so the own window
        // becomes a child of the new canvas window instead of the old one.
        d->m_lastCanvasSize = canvasWidget->size();
        QTimer::singleShot(100, this, [this] {
            if (d->m_overlay && d->m_canvasWidget) {
                d->m_overlay->attach(d->m_canvasWidget);
                updatePositioning();
                if (d->m_container) {
                    d->m_container->repaint();
                }
            }
        });
    }
    updatePositioning();
}

void KisSelectionActionsPanel::themeChanged()
{
    Q_FOREACH(QAbstractButton *button, d->m_buttons) {
        Source::updateTheme(button);
    }
    Source::updateHandleTheme(d->m_handleWidget);
}



void KisSelectionActionsPanel::drawDebugRectangle(QPainter &painter, Position position)
{
    d->position = position;
    QBrush brush(Qt::cyan);
    QPoint p = freeFloatingInitialTopLeftPosition();
    brush.setColor(QColor(100 + 20*(int)position, 100, 100, 150));
    painter.setBrush(brush);
    painter.drawRect(QRect(p, QSize(d->m_actionBarWidth, d->m_actionBarHeight)));
    painter.drawEllipse(freeFloatingInitialTopLeftPosition(true), 10, 10);
}


void KisSelectionActionsPanel::drawDebugRectanglesForFreeFloatingBehaviour(QPainter &painter)
{
    painter.save();
    Position remember = d->position;

    for (int position = 0; position < 8; position++) {
        drawDebugRectangle(painter, (Position)position);
    }

    painter.restore();
    d->position = remember;

}
