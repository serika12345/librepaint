/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_CANVAS_OVERLAY_H
#define KIS_CANVAS_OVERLAY_H

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRegion>
#include <QString>

#include "kritaui_export.h"

class KisCanvasOverlayTest;
class QEvent;
class QGraphicsOpacityEffect;
class QWidget;
class QWindow;

/**
 * How a widget that covers the canvas is placed above the canvas.
 */
enum class KisCanvasOverlayMode {
    /// The canvas draws through Qt's backing store, so the overlay is a child
    /// widget of the canvas.
    ChildWidget,
    /// The canvas draws into a native child window, so the overlay becomes an
    /// own window that draws into its own buffer. Its QWindow is made a child
    /// of the canvas QWindow, which keeps it above the canvas surface.
    NativeChild,
    /// A top-level tool window owned by the main window, so the OS composites
    /// it above the native canvas without making it a child of the canvas
    /// surface. Windows and Android use it.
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
 * True when the overlay takes its input region from setInputRegion(): an own
 * window above a native canvas on Wayland.
 */
KRITAUI_EXPORT bool canvasOverlayTakesInputRegion(KisCanvasOverlayMode mode,
                                                  const QString &platformName);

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

    /// Gives the content back to \p owner when the canvas goes away. Without
    /// an owner the content goes away with the canvas.
    void setContentOwner(QWidget *owner);

    /// Moves the content to a position in the canvas coordinates.
    void move(const QPoint &canvasPos);

    void setVisible(bool visible);
    void setOpacity(qreal opacity);

    /// Takes input only inside the given content coordinates on Wayland.
    void setInputRegion(const QRegion &region);

    KisCanvasOverlayMode mode() const;
    QWidget *content() const;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class KisCanvasOverlayTest;

    void applyMode(KisCanvasOverlayMode mode);
    void setInputRegion(const QRegion &region, const QString &platformName);
    void watchSurfaceWindow(QWidget *canvasWidget);
    void watchOwnerWindow();
    void reattach();
    void detachCanvas();
    void makeChildWidget();
    void makeOwnWindow();
    void makeToolWindow();
    void placeToolWindow();
    void showToolWindow();
    void storeCanvasPosition(const QPoint &canvasPos);

private:
    QPointer<QWidget> m_content;
    QPointer<QWidget> m_canvasWidget;
    QPointer<QWidget> m_contentOwner;
    QPointer<QWidget> m_ownerWindow;
    QPointer<QWindow> m_surfaceWindow;
    QGraphicsOpacityEffect *m_opacity = nullptr;
    KisCanvasOverlayMode m_mode = KisCanvasOverlayMode::ChildWidget;
    QPoint m_canvasPos;
    bool m_independentWindow = false;
    bool m_wantsVisible = false;
    bool m_placing = false;
};

#endif // KIS_CANVAS_OVERLAY_H
