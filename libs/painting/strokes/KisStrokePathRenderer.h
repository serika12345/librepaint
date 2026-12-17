/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef KIS_STROKE_PATH_RENDERER_H
#define KIS_STROKE_PATH_RENDERER_H

#include <QPainterPath>
#include <QRect>
#include <QTransform>
#include <QVector>
#include <memory>
#include <mutex>

#include <brushengine/kis_paint_information.h>
#include <kis_resources_snapshot.h>
#include <kis_types.h>
#include <kritapainting_export.h>

/** One outline drawn with the brush: the pixels and the areas that hold them. */
struct KisRenderedStrokePath {
    KisPaintDeviceSP device;
    QVector<QRect> rects;

    /**
     * The pixels moved, turned and evenly scaled by a transform between
     * positions of the full-size image. Works on all processor cores.
     */
    KRITAPAINTING_EXPORT KisRenderedStrokePath transformed(const QTransform &transform,
                                                          int levelOfDetail = 0) const;
};

/**
 * Draws an outline with the brush of a stroke on a device of its own, without
 * document jobs or Undo. The random seed is fixed, so that a repeated outline
 * gets the same texture.
 *
 * render() may be called from any thread. Calls run one after another and the
 * latest result is kept, so that the released stroke can take the pixels that
 * are already on the screen.
 */
class KRITAPAINTING_EXPORT KisStrokePathRenderer
{
public:
    KisStrokePathRenderer(const KisResourcesSnapshot &resources,
                          const KisPaintInformation &information, int randomSeed);
    ~KisStrokePathRenderer();

    /**
     * True for strokes whose pixels do not depend on the layer below: the
     * pixel brush with normal blending. Other strokes have to be drawn on the
     * layer itself.
     */
    static bool canRender(const KisResourcesSnapshot &resources);

    /**
     * The placement moves, turns and evenly scales the dabs of the path. It
     * keeps their number and their random values, so that the grain stays at
     * the same place of the outline. The dabs keep the size of the brush.
     */
    KisRenderedStrokePath render(const QPainterPath &path, int levelOfDetail = 0,
                                 const QTransform &placement = QTransform());

private:
    KisRenderedStrokePath paint(const QPainterPath &path, int levelOfDetail,
                                const QTransform &placement);

private:
    std::mutex m_mutex;
    KisResourcesSnapshot m_resources;
    const KisPaintInformation m_information;
    const int m_randomSeed;
    QPainterPath m_path;
    int m_levelOfDetail {-1};
    QTransform m_placement;
    KisRenderedStrokePath m_result;
};

typedef std::shared_ptr<KisStrokePathRenderer> KisStrokePathRendererSP;

/**
 * Calls line(from, to) or curve(from, control1, control2, to) for every
 * segment of the path, with the supplied input held constant.
 */
template <class LineFunc, class CurveFunc>
void forEachStrokePathSegment(const QPainterPath &path, const KisPaintInformation &information,
                              LineFunc line, CurveFunc curve)
{
    KisPaintInformation previous = information;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element element = path.elementAt(i);
        KisPaintInformation next = information;
        if (element.type == QPainterPath::MoveToElement) {
            previous.setPos(element);
            continue;
        } else if (element.type == QPainterPath::LineToElement) {
            next.setPos(element);
            line(previous, next);
        } else if (element.type == QPainterPath::CurveToElement) {
            next.setPos(path.elementAt(i + 2));
            curve(previous, QPointF(element), QPointF(path.elementAt(i + 1)), next);
            i += 2;
        }
        previous = next;
    }
}

#endif
