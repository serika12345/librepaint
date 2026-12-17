/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "canvas/KisCanvasOverlay.h"

#include "canvas/kis_canvas_widget_base.h"
#include "opengl/KisOpenGLChildWindowCanvas.h"

#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QRegion>
#include <QWidget>
#include <QWindow>

namespace
{
bool ownerCanShowOverlay(const QWidget *owner)
{
    if (!owner || !owner->isVisible()) {
        return false;
    }
    return !(owner->windowState() & Qt::WindowMinimized);
}
}

KisCanvasOverlayMode canvasOverlayModeFor(bool nativeCanvas, const QString &platformName)
{
    if (!nativeCanvas) {
        return KisCanvasOverlayMode::ChildWidget;
    }

    const QString platform = platformName.toLower();
    if (platform == QStringLiteral("windows") || platform == QStringLiteral("android")) {
        return KisCanvasOverlayMode::ToolWindow;
    }

    // Wayland keeps the overlay in its own buffer, and every other native
    // canvas keeps the behavior it had before the overlay existed.
    return KisCanvasOverlayMode::NativeChild;
}

bool canvasOverlayTakesInputRegion(KisCanvasOverlayMode mode, const QString &platformName)
{
    return mode == KisCanvasOverlayMode::NativeChild &&
           platformName.startsWith(QStringLiteral("wayland"));
}

KisCanvasOverlay::KisCanvasOverlay(QWidget *content, QObject *parent)
    : QObject(parent)
    , m_content(content)
{
    Q_ASSERT(m_content);
    m_independentWindow = m_content->isWindow();
    m_content->setProperty("librepaintCanvasOverlay", true);
    m_content->installEventFilter(this);
}

KisCanvasOverlay::~KisCanvasOverlay()
{
    if (m_content) {
        m_content->removeEventFilter(this);
    }
    detachCanvas();
}

void KisCanvasOverlay::setContentOwner(QWidget *owner)
{
    m_contentOwner = owner;
}

void KisCanvasOverlay::attach(QWidget *canvasWidget)
{
    if (!canvasWidget || !m_content) {
        return;
    }

    detachCanvas();

    m_canvasWidget = canvasWidget;
    canvasWidget->installEventFilter(this);

    // A QWindow made a child with QWindow::setParent() becomes a QObject child
    // of the canvas window, and QWindow deletes its child windows in its own
    // destructor. The QWidget Destroy event arrives after that, so detach on
    // destroyed(), which QWidget emits before it deletes its window handle.
    connect(canvasWidget, &QObject::destroyed, this, [this](QObject *object) {
        if (object != m_canvasWidget) {
            return;
        }
        if (m_content && !m_independentWindow &&
            m_mode != KisCanvasOverlayMode::ChildWidget) {
            m_content->hide();
        }
        detachCanvas();
        if (m_content && !m_independentWindow &&
            m_mode != KisCanvasOverlayMode::ChildWidget) {
            if (QWindow *window = m_content->windowHandle()) {
                window->setMask(QRegion());
                if (window->parent()) {
                    window->setParent(nullptr);
                }
            }
        }
    });

    // QWidget deletes its children after destroyed().
    connect(canvasWidget, &QObject::destroyed, this, [this](QObject *object) {
        if (!m_contentOwner || !m_content || m_content->parent() != object) {
            return;
        }
        m_content->hide();
        m_content->setParent(m_contentOwner, Qt::Widget);
        if (m_canvasWidget && m_canvasWidget != object) {
            attach(m_canvasWidget);
        }
    });

    auto *canvas = dynamic_cast<KisCanvasWidgetBase *>(canvasWidget);
    const bool nativeCanvas = canvas && canvas->drawsOnNativeSurface();
    applyMode(canvasOverlayModeFor(nativeCanvas, QGuiApplication::platformName()));
    watchSurfaceWindow(canvasWidget);
}

void KisCanvasOverlay::detachCanvas()
{
    if (!m_canvasWidget) {
        return;
    }

    m_canvasWidget->removeEventFilter(this);
    if (m_surfaceWindow) {
        m_surfaceWindow->removeEventFilter(this);
        m_surfaceWindow = nullptr;
    }
    if (m_ownerWindow) {
        m_ownerWindow->removeEventFilter(this);
        m_ownerWindow = nullptr;
    }
    m_canvasWidget = nullptr;

    // A native child window holds the canvas window as its platform parent.
    // Clear it before the canvas window changes or goes away, so the content
    // keeps its own buffer and can follow the next canvas.
    if (m_content && !m_independentWindow && m_mode != KisCanvasOverlayMode::ChildWidget) {
        if (QWindow *window = m_content->windowHandle()) {
            window->setMask(QRegion());
            if (window->parent()) {
                window->setParent(nullptr);
            }
        }
    }
}

void KisCanvasOverlay::applyMode(KisCanvasOverlayMode mode)
{
    m_mode = mode;

    if (!m_content) {
        return;
    }

    // An independent window owns its flags and position. The overlay only
    // keeps it out of the canvas hierarchy.
    if (m_independentWindow) {
        m_content->setProperty("librepaintCanvasOverlayMode", int(mode));
        return;
    }

    if (mode == KisCanvasOverlayMode::ChildWidget) {
        makeChildWidget();
    } else if (mode == KisCanvasOverlayMode::ToolWindow) {
        makeToolWindow();
    } else {
        makeOwnWindow();
    }

    m_content->setProperty("librepaintCanvasOverlayMode", int(mode));
}

void KisCanvasOverlay::makeChildWidget()
{
    if (!m_content) {
        return;
    }

    const bool wasVisible = m_content->isVisible() || m_wantsVisible;

    if (m_ownerWindow) {
        m_ownerWindow->removeEventFilter(this);
        m_ownerWindow = nullptr;
    }

    if (m_content->isWindow()) {
        m_content->hide();
        if (QWindow *window = m_content->windowHandle()) {
            window->setMask(QRegion());
            window->setTransientParent(nullptr);
            window->setOpacity(1.0);
            window->setParent(nullptr);
        }
    }

    if (m_canvasWidget && m_content->parentWidget() != m_canvasWidget) {
        m_content->setParent(m_canvasWidget, Qt::Widget);
    }
    m_content->setAttribute(Qt::WA_NativeWindow, false);

    if (wasVisible) {
        m_content->show();
    }
}

void KisCanvasOverlay::makeOwnWindow()
{
    if (!m_content) {
        return;
    }

    const bool wasVisible = m_content->isVisible();

    if (!m_content->isWindow()) {
        m_content->hide();
        m_content->setParent(nullptr, Qt::Window | Qt::FramelessWindowHint |
                                        Qt::NoDropShadowWindowHint);
    }

    // The overlay shows content. It must not take keyboard focus from the
    // canvas or from the main window's toolbar.
    m_content->setWindowFlag(Qt::WindowDoesNotAcceptFocus, true);
    m_content->setAttribute(Qt::WA_ShowWithoutActivating, true);
    m_content->setAttribute(Qt::WA_NativeWindow, true);
    m_content->winId();

    QWindow *window = m_content->windowHandle();

    // The canvas widget itself is not native; its drawing surface is. Making
    // the overlay a child of that surface keeps the position relative to the
    // canvas and puts the overlay above the canvas buffer.
    QWindow *canvasWindow = nullptr;
    if (auto *childCanvas = dynamic_cast<KisOpenGLChildWindowCanvas *>(m_canvasWidget.data())) {
        canvasWindow = childCanvas->surfaceWindow();
    }
    if (!canvasWindow && m_canvasWidget) {
        canvasWindow = m_canvasWidget->windowHandle();
    }
    if (!canvasWindow && m_canvasWidget) {
        m_canvasWidget->winId();
        canvasWindow = m_canvasWidget->windowHandle();
    }
    if (window && window->parent() != canvasWindow) {
        // Recreating the platform surface on a reattach remaps the window.
        // Showing a widget that stayed visible is a no-op, so hide it first.
        const bool contentVisible = m_content->isVisible();
        if (contentVisible) {
            m_content->hide();
        }
        window->setParent(canvasWindow);
        if (contentVisible) {
            m_content->show();
        }
    }

    watchSurfaceWindow(m_canvasWidget);

    if (wasVisible) {
        m_content->show();
    }
}

void KisCanvasOverlay::makeToolWindow()
{
    if (!m_content) {
        return;
    }

    // The translucent attribute must be set before the native window exists:
    // Windows decides the alpha format when it creates the platform window.
    m_content->setAttribute(Qt::WA_TranslucentBackground, true);
    m_content->setAttribute(Qt::WA_ShowWithoutActivating, true);

    if (!m_content->isWindow()) {
        m_content->hide();
        // Keep the canvas as the widget parent. The tool window stays a
        // separate top-level window owned by the main window, and a component
        // that places itself with parentWidget(), as the canvas popup palette
        // does, still finds the canvas it belongs to.
        m_content->setParent(m_canvasWidget.data(), Qt::Tool | Qt::FramelessWindowHint |
                                                       Qt::NoDropShadowWindowHint);
    }
    m_content->winId();

    QWindow *window = m_content->windowHandle();
    QWidget *owner = m_canvasWidget ? m_canvasWidget->window() : nullptr;
    if (window) {
        // An owned window stays above its owner, and Windows hides it with
        // the owner when the main window is minimized.
        owner = owner ? owner : m_canvasWidget.data();
        QWindow *ownerWindow = owner ? owner->windowHandle() : nullptr;
        if (owner && !ownerWindow) {
            owner->winId();
            ownerWindow = owner->windowHandle();
        }
        window->setTransientParent(ownerWindow);
    }

    watchOwnerWindow();
    placeToolWindow();
}

void KisCanvasOverlay::watchOwnerWindow()
{
    QWidget *owner = m_canvasWidget ? m_canvasWidget->window() : nullptr;
    if (m_ownerWindow == owner) {
        return;
    }
    if (m_ownerWindow) {
        m_ownerWindow->removeEventFilter(this);
    }
    m_ownerWindow = owner;
    if (m_ownerWindow) {
        m_ownerWindow->installEventFilter(this);
    }
}

void KisCanvasOverlay::storeCanvasPosition(const QPoint &canvasPos)
{
    m_canvasPos = canvasPos;
}

void KisCanvasOverlay::placeToolWindow()
{
    if (!m_content || !m_canvasWidget || m_independentWindow ||
        m_mode != KisCanvasOverlayMode::ToolWindow) {
        return;
    }

    if (!m_wantsVisible || !ownerCanShowOverlay(m_ownerWindow) ||
        !m_canvasWidget->isVisible()) {
        m_content->hide();
        return;
    }

    m_placing = true;
    m_content->move(m_canvasWidget->mapToGlobal(m_canvasPos));
    if (!m_content->isVisible()) {
        m_content->show();
    }
    m_content->raise();
    m_placing = false;
}

void KisCanvasOverlay::showToolWindow()
{
    placeToolWindow();
}

void KisCanvasOverlay::watchSurfaceWindow(QWidget *canvasWidget)
{
    QWindow *surfaceWindow = nullptr;
    if (auto *childCanvas = dynamic_cast<KisOpenGLChildWindowCanvas *>(canvasWidget)) {
        surfaceWindow = childCanvas->surfaceWindow();
    }
    if (!surfaceWindow && canvasWidget) {
        surfaceWindow = canvasWidget->windowHandle();
    }

    if (surfaceWindow == m_surfaceWindow) {
        return;
    }
    if (m_surfaceWindow) {
        m_surfaceWindow->removeEventFilter(this);
    }
    m_surfaceWindow = surfaceWindow;
    if (m_surfaceWindow) {
        m_surfaceWindow->installEventFilter(this);
    }
}

void KisCanvasOverlay::reattach()
{
    if (!m_content || !m_canvasWidget || m_independentWindow ||
        m_mode == KisCanvasOverlayMode::ChildWidget ||
        m_mode == KisCanvasOverlayMode::ToolWindow) {
        return;
    }

    // The surface under the own window was recreated, so the parent surface
    // of the content is gone even when the QWindow parent stayed the same.
    // Replace the parent after the recreation instead of waiting for a timer:
    // a fixed wait can run before the new surface exists and leave the window
    // at the geometry of the old one.
    const bool wasVisible = m_content->isVisible();
    if (wasVisible) {
        m_content->hide();
    }
    if (QWindow *window = m_content->windowHandle()) {
        window->setParent(nullptr);
    }
    makeOwnWindow();
    if (wasVisible) {
        m_content->show();
    }
}

void KisCanvasOverlay::move(const QPoint &canvasPos)
{
    if (!m_content) {
        return;
    }

    storeCanvasPosition(canvasPos);

    if (m_independentWindow && m_canvasWidget) {
        m_content->move(m_canvasWidget->mapToGlobal(canvasPos));
    } else if (m_mode == KisCanvasOverlayMode::ToolWindow) {
        placeToolWindow();
    } else {
        m_content->move(canvasPos);
    }
}

void KisCanvasOverlay::setVisible(bool visible)
{
    if (!m_content) {
        return;
    }

    m_wantsVisible = visible;

    if (m_mode == KisCanvasOverlayMode::ToolWindow && !m_independentWindow) {
        placeToolWindow();
        return;
    }

    m_content->setVisible(visible);
    if (visible && m_mode != KisCanvasOverlayMode::ChildWidget) {
        m_content->raise();
    }
}

void KisCanvasOverlay::setOpacity(qreal opacity)
{
    if (!m_content) {
        return;
    }

    if (m_mode == KisCanvasOverlayMode::ToolWindow && !m_independentWindow) {
        // A top-level translucent window takes its opacity from the window.
        // A widget graphics effect would be composed into the buffer before
        // the system blends the window, so the two paths differ.
        if (m_opacity) {
            m_content->setGraphicsEffect(nullptr);
            m_opacity = nullptr;
        }
        if (QWindow *window = m_content->windowHandle()) {
            window->setOpacity(opacity);
        }
        return;
    }

    if (!m_opacity) {
        m_opacity = new QGraphicsOpacityEffect(m_content);
        m_content->setGraphicsEffect(m_opacity);
    }
    m_opacity->setOpacity(opacity);
}

void KisCanvasOverlay::setInputRegion(const QRegion &region)
{
    setInputRegion(region, QGuiApplication::platformName());
}

void KisCanvasOverlay::setInputRegion(const QRegion &region, const QString &platformName)
{
    if (!m_content || m_independentWindow ||
        !canvasOverlayTakesInputRegion(m_mode, platformName)) {
        return;
    }

    // QWindow documents setMask() as an input region on Wayland, and the Qt
    // Wayland platform plugin only updates the input region and the opaque
    // area with it, so the drawn buffer keeps rounded corners. The surface
    // exists only after show().
    if (QWindow *window = m_content->windowHandle()) {
        window->setMask(region);
    }
}

KisCanvasOverlayMode KisCanvasOverlay::mode() const
{
    return m_mode;
}

QWidget *KisCanvasOverlay::content() const
{
    return m_content;
}

bool KisCanvasOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (m_mode == KisCanvasOverlayMode::ToolWindow && !m_independentWindow) {
        const QEvent::Type type = event->type();
        if (watched == m_content && type == QEvent::Move) {
            // The component hands over canvas coordinates through its
            // geometry. The window's own position is global once it moved, so
            // a position already placed is not treated as canvas coordinates.
            if (!m_placing && m_canvasWidget &&
                m_content->pos() != m_canvasWidget->mapToGlobal(m_canvasPos)) {
                storeCanvasPosition(m_content->pos());
                placeToolWindow();
            }
        } else if (watched == m_ownerWindow &&
                   (type == QEvent::Move || type == QEvent::Resize ||
                    type == QEvent::Show || type == QEvent::Hide ||
                    type == QEvent::WindowStateChange)) {
            placeToolWindow();
        } else if (watched == m_canvasWidget &&
                   (type == QEvent::Move || type == QEvent::Resize ||
                    type == QEvent::Show || type == QEvent::Hide)) {
            placeToolWindow();
        }
    }

    if (watched == m_surfaceWindow && event->type() == QEvent::PlatformSurface) {
        auto *surfaceEvent = static_cast<QPlatformSurfaceEvent *>(event);
        if (surfaceEvent->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
            reattach();
        }
    }

    if (watched == m_content && event->type() == QEvent::Show &&
        m_mode != KisCanvasOverlayMode::ChildWidget) {
        m_content->raise();
    }

    return QObject::eventFilter(watched, event);
}
