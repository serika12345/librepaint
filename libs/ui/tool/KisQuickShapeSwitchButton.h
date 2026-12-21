/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef KIS_QUICK_SHAPE_SWITCH_BUTTON_H
#define KIS_QUICK_SHAPE_SWITCH_BUTTON_H

#include <QObject>
#include <QPointer>
#include <QTimer>

#include "kritaui_export.h"

class KisCanvasOverlay;
class QPushButton;
class QWidget;

/**
 * Button above the canvas that switches a finished quick shape between its
 * drawn and its regular form. It serves the platforms where no finger reaches
 * the application while the stylus edits the shape. The button leaves by
 * itself after a while.
 */
class KRITAUI_EXPORT KisQuickShapeSwitchButton : public QObject
{
    Q_OBJECT

public:
    static constexpr int VisibleTimeMs = 4000;

    explicit KisQuickShapeSwitchButton(QWidget *canvasWidget, QObject *parent = nullptr);
    ~KisQuickShapeSwitchButton() override;

    /// Shows the button at the lower edge of the canvas, or at the upper edge
    /// when the lower place would cover \p shapeRect, in canvas coordinates.
    void offer(const QString &text, const QRect &shapeRect);
    void hide();
    bool isOffered() const;

Q_SIGNALS:
    void clicked();

private:
    QPointer<QWidget> m_canvasWidget;
    QPointer<QPushButton> m_button;
    KisCanvasOverlay *m_overlay {nullptr};
    QTimer m_timeout;
    bool m_offered {false};
};

#endif // KIS_QUICK_SHAPE_SWITCH_BUTTON_H
