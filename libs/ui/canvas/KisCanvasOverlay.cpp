/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "canvas/KisCanvasOverlay.h"

#include "canvas/kis_canvas_widget_base.h"

#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QWidget>

KisCanvasOverlayMode canvasOverlayModeFor(bool nativeCanvas, const QString &platformName)
{
    if (!nativeCanvas) {
        return KisCanvasOverlayMode::ChildWidget;
    }

    const QString platform = platformName.toLower();
    if (platform == QStringLiteral("windows") || platform == QStringLiteral("android")) {
        return KisCanvasOverlayMode::ToolWindow;
    }

    // Wayland keeps the child window transparent, and every other native
    // canvas keeps the behavior it had before the overlay existed.
    return KisCanvasOverlayMode::NativeChild;
}

KisCanvasOverlay::KisCanvasOverlay(QWidget *content, QObject *parent)
    : QObject(parent)
    , m_content(content)
{
    Q_ASSERT(m_content);
    m_content->setProperty("librepaintCanvasOverlay", true);
    m_content->installEventFilter(this);
}

KisCanvasOverlay::~KisCanvasOverlay()
{
    if (m_content) {
        m_content->removeEventFilter(this);
    }
}

void KisCanvasOverlay::attach(QWidget *canvasWidget)
{
    if (!canvasWidget || !m_content) {
        return;
    }

    auto *canvas = dynamic_cast<KisCanvasWidgetBase *>(canvasWidget);
    const bool nativeCanvas = canvas && canvas->drawsOnNativeSurface();
    applyMode(canvasOverlayModeFor(nativeCanvas, QGuiApplication::platformName()));

    m_content->setParent(canvasWidget);
}

void KisCanvasOverlay::applyMode(KisCanvasOverlayMode mode)
{
    m_mode = mode;
    // ToolWindow needs a top-level tool window; the next work implements it.
    // Until then it keeps the native child window of NativeChild.
    const bool native = mode != KisCanvasOverlayMode::ChildWidget;
    m_content->setAttribute(Qt::WA_NativeWindow, native);
    m_content->setProperty("librepaintCanvasOverlayMode", int(mode));
}

void KisCanvasOverlay::move(const QPoint &canvasPos)
{
    if (m_content) {
        m_content->move(canvasPos);
    }
}

void KisCanvasOverlay::setVisible(bool visible)
{
    if (!m_content) {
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

    if (!m_opacity) {
        m_opacity = new QGraphicsOpacityEffect(m_content);
        m_content->setGraphicsEffect(m_opacity);
    }
    m_opacity->setOpacity(opacity);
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
    if (watched == m_content && event->type() == QEvent::Show &&
        m_mode != KisCanvasOverlayMode::ChildWidget) {
        m_content->raise();
    }

    return QObject::eventFilter(watched, event);
}
