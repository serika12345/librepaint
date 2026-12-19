/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "KisQuickShapeSwitchButton.h"

#include <QPushButton>
#include <QWidget>

#include "canvas/KisCanvasOverlay.h"

namespace {
// Large enough for a fingertip.
const int kMinimumHeight = 48;
const int kMinimumWidth = 120;
const int kEdgeDistance = 24;
}

KisQuickShapeSwitchButton::KisQuickShapeSwitchButton(QWidget *canvasWidget, QObject *parent)
    : QObject(parent)
    , m_canvasWidget(canvasWidget)
    , m_button(new QPushButton(canvasWidget))
{
    m_button->setObjectName(QStringLiteral("quick-shape-switch"));
    m_button->setFocusPolicy(Qt::NoFocus);
    m_button->setMinimumSize(kMinimumWidth, kMinimumHeight);
    m_button->hide();
    m_overlay = new KisCanvasOverlay(m_button, this);
    m_overlay->attach(canvasWidget);

    m_timeout.setSingleShot(true);
    m_timeout.setInterval(VisibleTimeMs);
    connect(&m_timeout, &QTimer::timeout, this, &KisQuickShapeSwitchButton::hide);
    connect(m_button, &QPushButton::clicked, this, [this] {
        if (!m_offered) return;
        hide();
        Q_EMIT clicked();
    });
}

KisQuickShapeSwitchButton::~KisQuickShapeSwitchButton()
{
    // The overlay drops its event filters before its content goes away.
    delete m_overlay;
    delete m_button;
}

void KisQuickShapeSwitchButton::offer(const QString &text, const QRect &shapeRect)
{
    if (!m_button || !m_canvasWidget) return;

    m_button->setText(text);
    m_button->adjustSize();
    QRect place(QPoint(), m_button->size());
    const QRect canvas = m_canvasWidget->rect();
    place.moveCenter(canvas.center());
    place.moveBottom(canvas.bottom() - kEdgeDistance);
    if (place.intersects(shapeRect)) {
        QRect upper = place;
        upper.moveTop(canvas.top() + kEdgeDistance);
        if (!upper.intersects(shapeRect)) place = upper;
    }
    m_overlay->move(place.topLeft());
    m_overlay->setVisible(true);
    m_offered = true;
    m_timeout.start();
}

void KisQuickShapeSwitchButton::hide()
{
    m_timeout.stop();
    if (!m_offered) return;
    m_offered = false;
    m_overlay->setVisible(false);
}

bool KisQuickShapeSwitchButton::isOffered() const
{
    return m_offered;
}
