/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_DEFERRED_CANVAS_GL_SETUP_H
#define KIS_DEFERRED_CANVAS_GL_SETUP_H

#include <QSize>

#include <optional>

#include "canvas/KisDisplayConfig.h"

/**
 * A target that can apply the canvas state which arrived before the GL
 * context existed.
 */
class KisDeferredCanvasGlTarget
{
public:
    virtual ~KisDeferredCanvasGlTarget() = default;

    virtual void setDisplayConfig(const KisDisplayConfig &config) = 0;
    virtual void finishResizingImage(qint32 width, qint32 height) = 0;
    virtual void refetchImage() = 0;
};

/**
 * Apply the deferred display config and image resize, then refetch the image
 * once.
 *
 * setDisplayConfig() and finishResizingImage() recreate the texture tiles
 * with transparent data. The image must be uploaded after both, including
 * after the tile creation that initializeGL() performs, so this function
 * always ends with one refetch. Applying both before a single refetch keeps
 * one initialization from uploading the whole image more than once.
 */
inline void applyDeferredCanvasGlSetup(
        KisDeferredCanvasGlTarget &target,
        std::optional<KisDisplayConfig> &displayConfig,
        std::optional<QSize> &finishResize)
{
    if (displayConfig) {
        target.setDisplayConfig(*displayConfig);
        displayConfig.reset();
    }
    if (finishResize) {
        target.finishResizingImage(finishResize->width(), finishResize->height());
        finishResize.reset();
    }
    target.refetchImage();
}

#endif // KIS_DEFERRED_CANVAS_GL_SETUP_H
