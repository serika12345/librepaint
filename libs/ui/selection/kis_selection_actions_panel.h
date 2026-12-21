/*
 *  SPDX-FileCopyrightText: 2025 Ross Rosales <ross.erosales@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef _KIS_SELECTION_ACTIONS_PANEL_H_
#define _KIS_SELECTION_ACTIONS_PANEL_H_

#include "application/kis_config.h"
#include <QObject>
#include <QScopedPointer>

#include <kritaui_export.h>

template<class T> class KisSharedPtr;

class KisCanvas2;
class KisCanvasOverlay;
class KisCanvasWidgetBase;
class KisCoordinatesConverter;
class KisViewManager;
class KoColorDisplayRendererInterface;
class QEvent;
class QMouseEvent;
class QPainter;
class QPoint;
class QRectF;
class QTabletEvent;
class QTouchEvent;
class QWidget;

class KisSelectionActionsPanel;
typedef KisSharedPtr<KisSelectionActionsPanel> KisSelectionActionsPanelSP;

using Orientation = KisConfig::SelectionActionsBarOrientation;
using Position = KisConfig::SelectionActionsBarPosition;
using Behavior = KisConfig::SelectionActionsBarBehavior;

class KRITAUI_EXPORT KisSelectionActionsPanel : public QObject
{
    Q_OBJECT
public:
    KisSelectionActionsPanel() = delete;
    KisSelectionActionsPanel(KisViewManager *viewManager);
    ~KisSelectionActionsPanel();

    void draw(QPainter &painter, const KoColorDisplayRendererInterface *displayRendererInterface);
    void setVisible(bool visible);
    void setEnabled(bool enabled);
    bool eventFilter(QObject *obj, QEvent *event) override;
    void setOrientation(Orientation orientation);
    void setHandleEnabled(bool enabled);

    void canvasWidgetChanged(KisCanvasWidgetBase* canvas);

    void updatePositioning();

private Q_SLOTS:
    void showContextMenu(const QPoint& pos);
    void disableSelectionActionsPanel();
    void configureSelectionActionsPanel();
    void configChanged(bool skipResettingOffset = false);
    void canvasStateChanged();
    void themeChanged();

private:
    void recalculateDimensions();

    /// Positioning ///
    QPoint getFixedPosition() const;

    QRectF getWidgetSelectionRect() const;

    QPoint horizontalFreeFloatingTopLeftPosition(bool calculateOnlyAnchor = false) const;
    QPoint verticalFreeFloatingTopLeftPosition(bool calculateOnlyAnchor = false) const;
    QPoint freeFloatingInitialTopLeftPosition(bool calculateOnlyAnchor = false) const;

    QPoint clipPositionToCanvasBoundaries(QPoint position, QWidget *canvasWidget) const;

    QPoint currentTopLeftPosition() const;
    /// End of positioning ///


    void drawAnchorWhileMoving(QPainter &painter) const;
    void drawActionBarBackground(QPainter &gc, const KoColorDisplayRendererInterface *displayRendererInterface,
                                 const QPoint &barPosition) const;
    /// True when the bar is painted through the canvas decoration instead of
    /// the overlay container's own surface.
    bool drawsBarInDecoration() const;
    void paintContainer();

    void drawDebugRectangle(QPainter &painter, Position position);
    void drawDebugRectanglesForFreeFloatingBehaviour(QPainter &painter);

    bool handlePress(QEvent *event, const QPoint &pos, Qt::MouseButton button = Qt::LeftButton);
    bool handleMove(QEvent *event, const QPoint &pos);
    bool handleRelease(QEvent *event);

    ///Moves all the widgets that are a part of the panel
    void movePanelWidgets();
    /// Restricts input to the buttons and the handle on a Wayland native child.
    void applyInputMask();

    QPoint mouseEventPos(const QMouseEvent *mouseEvent);
    QPoint tabletEventPos(const QTabletEvent *tabletEvent);
    // Touch events can have zero touch points when pressing an entire palm on
    // the screen on Android, so this returns false if this is a non-touch.
    bool touchEventPos(const QTouchEvent *touchEvent, QPoint &outPos);

    struct Private;
    QScopedPointer<Private> d;
};

#endif
