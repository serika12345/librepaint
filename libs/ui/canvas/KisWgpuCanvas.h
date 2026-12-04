/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef KIS_WGPU_CANVAS_H
#define KIS_WGPU_CANVAS_H

#include <QWidget>

#include "kis_canvas_widget_base.h"
#include <kis_shared_ptr.h>

class QPaintEvent;
class QRegion;
class QSize;
class KisCanvas2;
class KisPrescaledProjection;
using KisPrescaledProjectionSP = KisSharedPtr<KisPrescaledProjection>;

/**
 * KisWgpuCanvas shows the canvas through a wgpu surface on Windows.
 *
 * The projection and the decorations are painted into a CPU QImage exactly as
 * KisQPainterCanvas paints into the widget; only the changed rectangle is
 * uploaded to one texture and presented. The zoom and the rotation stay on the
 * CPU in KisPrescaledProjection, so the GPU does an unscaled copy.
 *
 * The surface is created on the first show or paint, and recreated when the
 * native window, the size or the device pixel ratio changes. If the instance,
 * the adapter or the device cannot be created, KisCanvas2 falls back to the
 * QPainter canvas. A surface that cannot be created after that stops the
 * drawing.
 *
 * TODO(perf): The popup palette and the selection actions panel are raster
 * children of this native surface and may be hidden under it. Compose them
 * into the canvas image, or draw them through wgpu, before the wgpu canvas
 * becomes a default.
 */
class KisWgpuCanvas : public QWidget, public KisCanvasWidgetBase
{
    Q_OBJECT

public:
    KisWgpuCanvas(KisCanvas2 *canvas, KisCoordinatesConverter *coordinatesConverter, QWidget *parent);

    ~KisWgpuCanvas() override;

    void setPrescaledProjection(KisPrescaledProjectionSP prescaledProjection);

    /// Create the wgpu instance, the adapter and the device. The surface is
    /// made later, when the native window exists. Returns false when the
    /// fallback path must be taken.
    bool initializeDevice();

public: // QWidget overrides

    void paintEvent(QPaintEvent *ev) override;

    void resizeEvent(QResizeEvent *e) override;

    void showEvent(QShowEvent *e) override;

    void hideEvent(QHideEvent *e) override;

    QPaintEngine *paintEngine() const override;

    bool event(QEvent *event) override;

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void inputMethodEvent(QInputMethodEvent *event) override;

    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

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
    using KisCanvasWidgetBase::updateCanvasProjection;

    QWidget *widget() override
    {
        return this;
    }

    bool isBusy() const override
    {
        return false;
    }

    void setLodResetInProgress(bool value) override
    {
        Q_UNUSED(value);
    }

    void updateCanvasImage(const QRect &imageUpdateRect) override
    {
        update(imageUpdateRect);
    }

    void updateCanvasDecorations(const QRect &decoUpdateRect) override
    {
        update(decoUpdateRect);
    }

protected: // KisCanvasWidgetBase
    bool callFocusNextPrevChild(bool next) override;

private Q_SLOTS:
    void slotConfigChanged();

private:
    bool ensureSurface();
    void syncImage(const QSize &physicalSize, qreal devicePixelRatio);
    void configure();
    void destroySurface();
    QRect paintImage(const QRegion &region);
    void upload(const QRect &dirty);
    void present();

    class Private;
    Private *const m_d;
};

#endif // KIS_WGPU_CANVAS_H
