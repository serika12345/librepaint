/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_ANDROID_FRONT_BUFFER_LAYER_H
#define KIS_ANDROID_FRONT_BUFFER_LAYER_H

#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QSize>
#include <QtGlobal>

class QEvent;
class QWindow;

/**
 * The Android front buffer prototype of build/agent-loop/andfb0-spec.md.
 *
 * With both LIBREPAINT_ANDROID_FRONT_BUFFER=1 and
 * LIBREPAINT_CANVAS_CHILD_WINDOW=1 the canvas creates this layer on its
 * native child window: a surface control in front of the canvas whose single
 * AHardwareBuffer the CPU writes. Every pen move during contact draws a black
 * square at the pen position into that buffer and records front_write_begin
 * and front_write_done around the write, so a measurement can compare the
 * write time with the time the display scans out that row. The buffer stays
 * transparent between strokes.
 *
 * The object is an event filter rather than a participant in the canvas's
 * event() function: the input manager consumes the pen events before the
 * widget event() runs, so the only place that sees them first is a filter
 * installed after the input manager's own filter.
 */
class KisAndroidFrontBufferLayer : public QObject
{
    Q_OBJECT

public:
    /// True when both LIBREPAINT_ANDROID_FRONT_BUFFER=1 and
    /// LIBREPAINT_CANVAS_CHILD_WINDOW=1 are set.
    static bool isEnabled();

    /// The surface window is the native window the surface control is created
    /// from; the object outlives this layer.
    explicit KisAndroidFrontBufferLayer(QWindow *surface, QObject *parent = nullptr);
    ~KisAndroidFrontBufferLayer() override;

    /**
     * Installs this object on the receiver, moves it back to the front of the
     * receiver's filter list, and records the receiver. Qt calls the filter
     * that was installed last first, so this places the writes ahead of the
     * input manager's filter. The input manager installs and reinstalls its
     * filter on the canvas widget, so the caller runs this before every pen
     * event it forwards.
     */
    void installOn(QObject *receiver);

    bool eventFilter(QObject *watched, QEvent *event) override;

    /// Clears the buffer to transparent, so no square stays on screen.
    void clearPenSquare();

private:
    void writePenSquare(const QPointF &logicalPosition);
    bool ensure(const QSize &pixelSize);
    void release();

    QPointer<QWindow> m_surface;
    void *m_control = nullptr;
    void *m_buffer = nullptr;
    int m_width = 0;
    int m_height = 0;
    bool m_allocationLogged = false;
    bool m_writeFailureLogged = false;
};

#endif // KIS_ANDROID_FRONT_BUFFER_LAYER_H
