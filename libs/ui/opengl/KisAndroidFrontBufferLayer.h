/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_ANDROID_FRONT_BUFFER_LAYER_H
#define KIS_ANDROID_FRONT_BUFFER_LAYER_H

#include <QPointF>
#include <QSize>
#include <QtGlobal>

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
 */
class KisAndroidFrontBufferLayer
{
public:
    /// True when both LIBREPAINT_ANDROID_FRONT_BUFFER=1 and
    /// LIBREPAINT_CANVAS_CHILD_WINDOW=1 are set.
    static bool isEnabled();

    KisAndroidFrontBufferLayer();
    ~KisAndroidFrontBufferLayer();

    Q_DISABLE_COPY(KisAndroidFrontBufferLayer)

    /**
     * Draws the pen square at the canvas window's logical position. The layer
     * and its buffer are created on the first call; a changed window size
     * recreates them. Records the front_write_begin and front_write_done
     * marks with the position in buffer pixels.
     */
    void writePenSquare(QWindow *surface, qreal devicePixelRatio,
                        const QPointF &logicalPosition);

    /// Clears the buffer to transparent, so no square stays on screen.
    void clearPenSquare();

private:
    bool ensure(QWindow *surface, const QSize &pixelSize);
    void release();

    void *m_control = nullptr;
    void *m_buffer = nullptr;
    int m_width = 0;
    int m_height = 0;
    bool m_allocationLogged = false;
    bool m_writeFailureLogged = false;
};

#endif // KIS_ANDROID_FRONT_BUFFER_LAYER_H
