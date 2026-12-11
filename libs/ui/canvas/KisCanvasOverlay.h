/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_CANVAS_OVERLAY_H
#define KIS_CANVAS_OVERLAY_H

#include <QObject>
#include <QPoint>
#include <QString>

#include "kritaui_export.h"

class QEvent;
class QGraphicsOpacityEffect;
class QWidget;

/**
 * How a widget that covers the canvas is placed above the canvas.
 */
enum class KisCanvasOverlayMode {
    /// The canvas draws through Qt's backing store, so the overlay is a child
    /// widget of the canvas.
    ChildWidget,
    /// The canvas draws into a native child window, so the overlay needs its
    /// own native child window to stay above the canvas surface.
    NativeChild,
    /// A top-level tool window. The next work implements it; until then it
    /// behaves like NativeChild.
    ToolWindow
};

/**
 * The mode is decided only by the canvas and the platform. A canvas that does
 * not draw on a native surface keeps the overlay inside the widget hierarchy.
 * Windows and Android will use a tool window; Wayland uses a native child
 * window. Other native canvases keep the current behavior, a native child
 * window.
 */
KRITAUI_EXPORT KisCanvasOverlayMode canvasOverlayModeFor(bool nativeCanvas, const QString &platformName);

/**
 * Places one canvas component above the canvas through one point.
 *
 * The caller passes canvas coordinates to move() and setVisible(), so the
 * component does not check the canvas type itself. A component that is an
 * independent window keeps its window flags: the overlay does not make it a
 * native child window and converts the canvas position to global coordinates.
 */
class KRITAUI_EXPORT KisCanvasOverlay : public QObject
{
    Q_OBJECT

public:
    KisCanvasOverlay(QWidget *content, QObject *parent);
    ~KisCanvasOverlay() override;

    /// Parents the content to this canvas and sets the attributes of the mode.
    void attach(QWidget *canvasWidget);

    /// Moves the content to a position in the canvas coordinates.
    void move(const QPoint &canvasPos);

    void setVisible(bool visible);
    void setOpacity(qreal opacity);

    KisCanvasOverlayMode mode() const;
    QWidget *content() const;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void applyMode(KisCanvasOverlayMode mode);

private:
    QWidget *m_content = nullptr;
    QWidget *m_canvasWidget = nullptr;
    QGraphicsOpacityEffect *m_opacity = nullptr;
    KisCanvasOverlayMode m_mode = KisCanvasOverlayMode::ChildWidget;
};

#endif // KIS_CANVAS_OVERLAY_H
