/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_OPENGL_CHILD_WINDOW_CANVAS_H
#define KIS_OPENGL_CHILD_WINDOW_CANVAS_H

#include <QWidget>

#include "canvas/kis_canvas_widget_base.h"
#include "kritaui_export.h"
#include <kis_shared_ptr.h>
#include <kis_update_info.h>

class KisCanvas2;
class KisCanvasSurfaceWindow;
class KisOpenGLImageTextures;
typedef KisSharedPtr<KisOpenGLImageTextures> KisOpenGLImageTexturesSP;
class QMoveEvent;
class QPainterPath;
class QResizeEvent;
class QWindow;
class KisOptimizedBrushOutline;

/**
 * The OpenGL canvas that draws into a native child window.
 *
 * The drawing surface is a QWindow embedded with QWidget::createWindowContainer,
 * so the frame does not go through Qt's backing-store composition. Toward the
 * rest of the application this object is a plain QWidget: the child window
 * forwards its input here, and update() still reaches paintEvent().
 */
class KRITAUI_EXPORT KisOpenGLChildWindowCanvas
        : public QWidget
        , public KisCanvasWidgetBase
{
    Q_OBJECT

public:
    KisOpenGLChildWindowCanvas(KisCanvas2 *canvas,
                               KisCoordinatesConverter *coordinatesConverter,
                               QWidget *parent,
                               KisImageWSP image,
                               const KisDisplayConfig &displayConfig,
                               QSharedPointer<KisDisplayFilter> displayFilter,
                               BitDepthMode bitDepthRequest);

    ~KisOpenGLChildWindowCanvas() override;

    bool event(QEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void moveEvent(QMoveEvent *e) override;

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void inputMethodEvent(QInputMethodEvent *event) override;

    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

    void hideEvent(QHideEvent *event) override;
    void showEvent(QShowEvent *event) override;

public:
    void paintToolOutline(const KisOptimizedBrushOutline &path, int thickness = 1);

    /**
     * The native window that shows the canvas, when the platform needs its
     * window handle instead of the widget's.
     */
    QWindow *surfaceWindow() const;

public: // Implement KisAbstractCanvasWidget
    void setDisplayFilter(QSharedPointer<KisDisplayFilter> displayFilter) override;
    void notifyImageColorSpaceChanged(const KoColorSpace *cs) override;

    void setWrapAroundViewingMode(bool value) override;
    bool wrapAroundViewingMode() const override;
    void setWrapAroundViewingModeAxis(WrapAroundAxis value) override;
    WrapAroundAxis wrapAroundViewingModeAxis() const override;

    void channelSelectionChanged(const QBitArray &channelFlags) override;
    void setDisplayConfig(const KisDisplayConfig &config) override;
    void finishResizingImage(qint32 w, qint32 h) override;
    KisUpdateInfoSP startUpdateCanvasProjection(const QRect &rc) override;
    QRect updateCanvasProjection(KisUpdateInfoSP info) override;
    QVector<QRect> updateCanvasProjection(const QVector<KisUpdateInfoSP> &infoObjects) override;
    void updateCanvasImage(const QRect &imageUpdateRect) override;
    void updateCanvasDecorations(const QRect &decoUpdateRect) override;

    QWidget *widget() override {
        return this;
    }

    bool isBusy() const override;
    void setLodResetInProgress(bool value) override;

    KisOpenGLImageTexturesSP openGLImageTextures() const;

    BitDepthMode currentBitDepthMode() const override;
    QString currentBitDepthUserReport() const override;

    bool drawsOnNativeSurface() const override;

public Q_SLOTS:
    void slotConfigChanged();
    void slotPixelGridModeChanged();
    void slotUpdateCursorColor();

private Q_SLOTS:
    void slotShowFloatingMessage(const QString &message, int timeout, bool priority);

protected: // KisCanvasWidgetBase
    bool callFocusNextPrevChild(bool next) override;

private:
    void ensureGlResources();
    void handleSurfaceResize();
    bool hasPendingFrame() const;
    void paintFrame();
    void addUpdateRect(const QRect &rect);
    void scheduleFrame();
    QRect takeUpdateRect();

#ifdef Q_OS_ANDROID
    /// The Android single-buffer contact states. The child window draws into
    /// the back buffer, or into the front buffer while a brush stroke touches
    /// it. ToFront is the frame that sets the single-buffer attributes, draws
    /// the whole canvas and swaps it once before the auto refresh takes over.
    enum class AndroidFrontBufferState {
        Back,
        ToFront,
        Front
    };

    void updateAndroidFrontBufferMode(bool contact);
    /// Restores the back buffer attributes and the normal swap path after a
    /// surface recreation, a resize or a hide. The EGL context must be current.
    void resetAndroidFrontBuffer();
    void recreateAndroidSurface();
    /// Marks the input that the frame shows: the newest contact input mapped
    /// to the window's logical coordinates, with its kernel event time. The
    /// finish mark is written after glFinish, the other at the paint end.
    void recordAndroidContactFrame(bool finished);
#endif

    struct Private;
    Private *const d;

    class CanvasBridge;
};

#endif // KIS_OPENGL_CHILD_WINDOW_CANVAS_H
