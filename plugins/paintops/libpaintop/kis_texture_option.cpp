/* This file is part of the KDE project
 * SPDX-FileCopyrightText: 2012 Boudewijn Rempt <boud@valdyas.org>
 * SPDX-FileCopyrightText: 2014 Mohit Goyal <mohit.bits2011@gmail.com>
 * SPDX-FileCopyrightText: 2021 Deif Lou <ginoba@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */
#include "kis_texture_option.h"

#include <QString>
#include <QCheckBox>
#include <QBuffer>
#include <QFormLayout>
#include <QPainter>
#include <QBoxLayout>
#include <QScopedPointer>
#include <QtGlobal>

#include <klocalizedstring.h>

#include <KoAbstractGradient.h>
#include <KoChannelInfo.h>
#include <KoCompositeOpIds.h>
#include <KoResource.h>
#include <kis_assert.h>
#include <kis_debug.h>
#include <kis_global.h>
#include <kis_pointer_utils.h>
#include <kis_paint_device.h>
#include <kis_fill_painter.h>
#include <kis_painter.h>
#include <kis_iterator_ng.h>
#include <kis_sequential_iterator.h>
#include <kis_fixed_paint_device.h>
#include "KisTextureMaskInfo.h"
#include "KisTextureOptionData.h"
#include "KoMixColorsOp.h"
#include "kis_cached_paint_device.h"
#include "kis_types.h"
#include <qlist.h>
#include <qnumeric.h>
#include <qrgb.h>
#include <strokes/KisMaskingBrushCompositeOpBase.h>
#include <strokes/KisMaskingBrushCompositeOpFactory.h>
#include <KoCompositeOpRegistry.h>

#include <KoCanvasResourcesIds.h>
#include <KoCanvasResourcesInterface.h>
#include <KoResourceLoadResult.h>
#include <kis_paint_information.h>

/**********************************************************************/
/*       KisTextureOption                                             */
/**********************************************************************/


KisTextureOption::KisTextureOption(const KisPropertiesConfiguration *setting,
                                   KisResourcesInterfaceSP resourcesInterface,
                                   KoCanvasResourcesInterfaceSP canvasResourcesInterface,
                                   int levelOfDetail,
                                   KisBrushTextureFlags flags)
    : m_gradient(0)
    , m_levelOfDetail(levelOfDetail)
    , m_strengthOption(setting)
    , m_flags(flags)
{
    fillProperties(setting, resourcesInterface, canvasResourcesInterface);
}

void KisTextureOption::fillProperties(const KisPropertiesConfiguration *setting, KisResourcesInterfaceSP resourcesInterface, KoCanvasResourcesInterfaceSP canvasResourcesInterface)
{
    KisTextureOptionData data;
    data.read(setting);

    if (data.textureData.isNull()) {
        m_enabled = false;
        return;
    }

    m_texturingMode = data.texturingMode;
    m_useSoftTexturing = data.useSoftTexturing;

    if (!(m_flags & SupportsLightnessMode) && (m_texturingMode == KisTextureOptionData::LIGHTNESS)) {
        m_texturingMode = KisTextureOptionData::SUBTRACT;
    }

    if (!(m_flags & SupportsGradientMode) && (m_texturingMode == KisTextureOptionData::GRADIENT)) {
        m_texturingMode = KisTextureOptionData::SUBTRACT;
    }

    const bool preserveAlpha = m_texturingMode == KisTextureOptionData::LIGHTNESS || m_texturingMode == KisTextureOptionData::GRADIENT;

    QString effectiveCompositeOp = COMPOSITE_OVER;
    bool additionalInvert = false;

    if (canvasResourcesInterface && data.autoInvertOnErase) {
        effectiveCompositeOp = canvasResourcesInterface->resource(KoCanvasResource::CurrentEffectiveCompositeOp).toString();
        KIS_SAFE_ASSERT_RECOVER (!effectiveCompositeOp.isEmpty()) {
            effectiveCompositeOp = COMPOSITE_OVER;
        }
        additionalInvert = effectiveCompositeOp == COMPOSITE_ERASE;
    }

    m_maskInfo = toQShared(new KisTextureMaskInfo(m_levelOfDetail, preserveAlpha));
    if (!m_maskInfo->fillProperties(setting, resourcesInterface, additionalInvert)) {
        warnKrita << "WARNING: Couldn't load the pattern for a stroke (KisTextureProperties)";
        m_enabled = false;
        return;
    }

    m_maskInfo = KisTextureMaskInfoCache::instance()->fetchCachedTextureInfo(m_maskInfo);

    m_enabled = data.isEnabled;
    m_offsetX = data.offsetX;
    m_offsetY = data.offsetY;
    m_isRandomOffsetX = data.isRandomOffsetX;
    m_isRandomOffsetY = data.isRandomOffsetY;

    if (m_texturingMode == KisTextureOptionData::GRADIENT && canvasResourcesInterface) {
        KoAbstractGradientSP gradient = canvasResourcesInterface->resource(KoCanvasResource::CurrentGradient).value<KoAbstractGradientSP>()->cloneAndBakeVariableColors(canvasResourcesInterface);
        if (gradient) {
            m_gradient = gradient;
            m_cachedGradient.setGradient(gradient, 256);
        }
    }
}

int KisTextureOption::effectiveOffsetX(const KisPaintInformation &info) const
{
    KIS_SAFE_ASSERT_RECOVER_RETURN_VALUE(m_maskInfo, 0);
    return m_isRandomOffsetX ?
        info.perStrokeRandomSource()->generate("texture_offset_x", 0, m_maskInfo->maskBounds().width()) :
        m_offsetX;
}

int KisTextureOption::effectiveOffsetY(const KisPaintInformation &info) const
{
    KIS_SAFE_ASSERT_RECOVER_RETURN_VALUE(m_maskInfo, 0);
    return m_isRandomOffsetY ?
        info.perStrokeRandomSource()->generate("texture_offset_y", 0, m_maskInfo->maskBounds().height()) :
        m_offsetY;
}

QList<KoResourceLoadResult> KisTextureOption::prepareEmbeddedResources(const KisPropertiesConfigurationSP setting, KisResourcesInterfaceSP resourcesInterface)
{
    /**
     * We cannot use m_enabled here because it is not initialized at this stage.
     * fillProperties() is not necessary for this call, because it is extremely slow.
     */

    QList<KoResourceLoadResult> patterns;

    KisTextureOptionData data;
    data.read(setting.data());

    if (data.isEnabled && !data.textureData.patternBase64.isEmpty()) {
        patterns << data.textureData.loadLinkedPattern(resourcesInterface);
    }

    return patterns;
}

QList<KoResourceLoadResult> KisTextureOption::prepareLinkedResources(const KisPropertiesConfigurationSP setting, KisResourcesInterfaceSP resourcesInterface)
{
    /**
     * We cannot use m_enabled here because it is not initialized at this stage.
     * fillProperties() is not necessary for this call, because it is extremely slow.
     */

    QList<KoResourceLoadResult> patterns;

    KisTextureOptionData data;
    data.read(setting.data());

    if (data.isEnabled && data.textureData.patternBase64.isEmpty()) {
        patterns << data.textureData.loadLinkedPattern(resourcesInterface);
    }

    return patterns;
}

bool KisTextureOption::applyingGradient() const
{
    return m_texturingMode == KisTextureOptionData::GRADIENT;
}

bool KisTextureOption::applyingGradient(const KisPropertiesConfiguration *settings)
{
    KisTextureOptionData data;
    data.read(settings);

    return data.texturingMode == KisTextureOptionData::GRADIENT;
}

bool KisTextureOption::requiresEffectiveCompositeOp(const KisPropertiesConfiguration *settings)
{
    KisTextureOptionData data;
    data.read(settings);

    return data.isEnabled && data.autoInvertOnErase;
}


void KisTextureOption::applyLightness(KisFixedPaintDeviceSP dab, const QPoint& offset, const KisPaintInformation& info) {
    if (!m_enabled) return;
    if (!m_maskInfo->isValid()) return;

    KisPaintDeviceSP mask = m_maskInfo->mask();

    const QRect rect = dab->bounds();
    const QRect maskBounds = m_maskInfo->maskBounds();

    KisCachedPaintDevice::Guard g(mask, KoColorSpaceRegistry::instance()->rgb8(), m_cachedPaintDevice);
    KisPaintDeviceSP fillMaskDevice = g.device();

    int x = offset.x() % maskBounds.width() - effectiveOffsetX(info);
    int y = offset.y() % maskBounds.height() - effectiveOffsetY(info);

    const QRect maskPatchRect = QRect(x, y, rect.width(), rect.height());

    KisFillPainter fillMaskPainter(fillMaskDevice);
    fillMaskPainter.setCompositeOpId(COMPOSITE_COPY);
    fillMaskPainter.fillRect(kisGrowRect(maskPatchRect, 1), mask, maskBounds);
    fillMaskPainter.end();

    qreal pressure = m_strengthOption.apply(info);
    quint8* dabData = dab->data();

    KisSequentialConstIterator it(fillMaskDevice, QRect(x, y, rect.width(), rect.height()));
    while (it.nextPixel()) {
        const QRgb *maskQRgb = reinterpret_cast<const QRgb*>(it.oldRawData());
        dab->colorSpace()->fillGrayBrushWithColorAndLightnessWithStrength(dabData, maskQRgb, dabData, pressure, 1);
        dabData += dab->pixelSize();
    }
}

void KisTextureOption::applyGradient(KisFixedPaintDeviceSP dab, const QPoint& offset, const KisPaintInformation& info) {
    if (!m_enabled) return;
    if (!m_maskInfo->isValid()) return;

    KIS_SAFE_ASSERT_RECOVER_RETURN(m_gradient && m_gradient->valid());

    KisPaintDeviceSP mask = m_maskInfo->mask();
    const QRect maskBounds = m_maskInfo->maskBounds();
    QRect rect = dab->bounds();

    KisCachedPaintDevice::Guard g(mask, KoColorSpaceRegistry::instance()->rgb8(), m_cachedPaintDevice);
    KisPaintDeviceSP fillDevice = g.device();

    int x = offset.x() % maskBounds.width() - effectiveOffsetX(info);
    int y = offset.y() % maskBounds.height() - effectiveOffsetY(info);

    const QRect maskPatchRect = QRect(x, y, rect.width(), rect.height());

    KisFillPainter fillPainter(fillDevice);
    fillPainter.setCompositeOpId(COMPOSITE_COPY);
    fillPainter.fillRect(kisGrowRect(maskPatchRect, 1), mask, maskBounds);
    fillPainter.end();

    qreal pressure = m_strengthOption.apply(info);
    quint8* dabData = dab->data();

    //for gradient textures...
    KoMixColorsOp* colorMix = dab->colorSpace()->mixColorsOp();
    qint16 colorWeights[2];
    colorWeights[0] = qRound(pressure * 255);
    colorWeights[1] = 255 - colorWeights[0];
    quint8* colors[2];
    m_cachedGradient.setColorSpace(dab->colorSpace()); //Change colorspace here so we don't have to convert each pixel drawn

    KisHLineIteratorSP iter = fillDevice->createHLineIteratorNG(x, y, rect.width());
    for (int row = 0; row < rect.height(); ++row) {
        for (int col = 0; col < rect.width(); ++col) {

            const QRgb* maskQRgb = reinterpret_cast<const QRgb*>(iter->oldRawData());
            qreal gradientvalue = qreal(qGray(*maskQRgb))/255.0;//qreal(*iter->oldRawData()) / 255.0;
            KoColor paintcolor;
            paintcolor.setColor(m_cachedGradient.cachedAt(gradientvalue), dab->colorSpace());
            qreal paintOpacity = paintcolor.opacityF() * (qreal(qAlpha(*maskQRgb)) / 255.0);
            paintcolor.setOpacity(qMin(paintOpacity, dab->colorSpace()->opacityF(dabData)));
            colors[0] = paintcolor.data();
            KoColor dabColor(dabData, dab->colorSpace());
            colors[1] = dabColor.data();
            colorMix->mixColors(colors, colorWeights, 2, dabData);

            iter->nextPixel();
            dabData += dab->pixelSize();
        }
        iter->nextRow();
    }
}

namespace {

/// Takes the pixels of a repeating pattern at transformed places.
QByteArray placedPattern(const QByteArray &pattern, const QSize &patternSize, const QSize &size, const QTransform &transform)
{
    QByteArray result(qsizetype(size.width()) * size.height(), Qt::Uninitialized);
    const auto *source = reinterpret_cast<const quint8 *>(pattern.constData());
    auto *target = reinterpret_cast<quint8 *>(result.data());
    const int width = patternSize.width();
    const int height = patternSize.height();
    const auto wrap = [](int value, int bound) {
        const int remainder = value % bound;
        return remainder < 0 ? remainder + bound : remainder;
    };
    // 16 bits behind the point, 8 of them weigh the neighbours.
    const qint64 stepX = qRound64(transform.m11() * 65536);
    const qint64 stepY = qRound64(transform.m12() * 65536);

    for (int row = 0; row < size.height(); ++row) {
        const QPointF start = transform.map(QPointF(0.5, row + 0.5)) - QPointF(0.5, 0.5);
        qint64 fx = qRound64(start.x() * 65536);
        qint64 fy = qRound64(start.y() * 65536);
        for (int column = 0; column < size.width(); ++column, fx += stepX, fy += stepY) {
            const int x0 = wrap(int(fx >> 16), width);
            const int y0 = wrap(int(fy >> 16), height);
            const int x1 = x0 + 1 == width ? 0 : x0 + 1;
            const int y1 = y0 + 1 == height ? 0 : y0 + 1;
            const int wx = int(fx >> 8) & 255;
            const int wy = int(fy >> 8) & 255;
            const quint8 *upper = source + qsizetype(y0) * width;
            const quint8 *lower = source + qsizetype(y1) * width;
            const int top = upper[x0] * (256 - wx) + upper[x1] * wx;
            const int bottom = lower[x0] * (256 - wx) + lower[x1] * wx;
            *target++ = quint8((top * (256 - wy) + bottom * wy + 32768) >> 16);
        }
    }
    return result;
}

}

void KisTextureOption::apply(KisFixedPaintDeviceSP dab, const QPoint &offset, const KisPaintInformation & info)
{
    if (!m_enabled) return;
    if (!m_maskInfo->isValid()) return;

    if (m_texturingMode == KisTextureOptionData::LIGHTNESS) {
        applyLightness(dab, offset, info);
        return;
    }
    else if (m_texturingMode == KisTextureOptionData::GRADIENT && m_gradient) {
        applyGradient(dab, offset, info);
        return;
    }

    const QByteArray &mask = m_maskInfo->alphaMask();
    if (mask.isEmpty()) return;

    const QRect rect = dab->bounds();
    QRect maskBounds = m_maskInfo->maskBounds();

    int x = offset.x() % maskBounds.width() - effectiveOffsetX(info);
    int y = offset.y() % maskBounds.height() - effectiveOffsetY(info);

    QByteArray placedMask;
    if (!info.dabPlacement().isIdentity()) {
        placedMask = placedPattern(mask, maskBounds.size(), rect.size(),
                                   QTransform::fromTranslate(offset.x(), offset.y())
                                   * info.dabPlacement().inverted()
                                   * QTransform::fromTranslate(-effectiveOffsetX(info), -effectiveOffsetY(info)));
        maskBounds = QRect(QPoint(), rect.size());
        x = 0;
        y = 0;
    }

    // Compute final strength
    qreal strength = m_strengthOption.apply(info);

    // Select mask compositing op
    KoChannelInfo::enumChannelValueType alphaChannelType = KoChannelInfo::UINT8;
    int alphaChannelOffset = -1;

    const QList<KoChannelInfo *> channels = dab->colorSpace()->channels();
    for (quint32 i = 0; i < dab->pixelSize(); i++) {
        if (channels[i]->channelType() == KoChannelInfo::ALPHA) {
            // TODO: check correctness for 16bits!
            alphaChannelOffset = channels[i]->pos()/* * channels[i]->size()*/;
            alphaChannelType = channels[i]->channelValueType();
            break;
        }
    }

    KIS_SAFE_ASSERT_RECOVER (alphaChannelOffset >= 0) {
        alphaChannelOffset = 0;
    }

    QScopedPointer<KisMaskingBrushCompositeOpBase> compositeOp;
    QString compositeOpId;

    switch (m_texturingMode) {
    case KisTextureOptionData::MULTIPLY: compositeOpId = COMPOSITE_MULT; break;
    case KisTextureOptionData::SUBTRACT: compositeOpId = COMPOSITE_SUBTRACT; break;
    case KisTextureOptionData::DARKEN: compositeOpId = COMPOSITE_DARKEN; break;
    case KisTextureOptionData::OVERLAY: compositeOpId = COMPOSITE_OVERLAY; break;
    case KisTextureOptionData::COLOR_DODGE: compositeOpId = COMPOSITE_DODGE; break;
    case KisTextureOptionData::COLOR_BURN: compositeOpId = COMPOSITE_BURN; break;
    case KisTextureOptionData::LINEAR_DODGE: compositeOpId = COMPOSITE_LINEAR_DODGE; break;
    case KisTextureOptionData::LINEAR_BURN: compositeOpId = COMPOSITE_LINEAR_BURN; break;
    case KisTextureOptionData::HARD_MIX_PHOTOSHOP: compositeOpId = COMPOSITE_HARD_MIX_PHOTOSHOP; break;
    case KisTextureOptionData::HARD_MIX_SOFTER_PHOTOSHOP: compositeOpId = COMPOSITE_HARD_MIX_SOFTER_PHOTOSHOP; break;
    case KisTextureOptionData::HEIGHT: compositeOpId = "height"; break;
    case KisTextureOptionData::LINEAR_HEIGHT: compositeOpId = "linear_height"; break;
    case KisTextureOptionData::HEIGHT_PHOTOSHOP: compositeOpId = "height_photoshop"; break;
    case KisTextureOptionData::LINEAR_HEIGHT_PHOTOSHOP: compositeOpId = "linear_height_photoshop"; break;
    default: return;
    }
    compositeOp.reset(KisMaskingBrushCompositeOpFactory::createForAlphaSrc(
                        compositeOpId, alphaChannelType, dab->pixelSize(),
                        alphaChannelOffset, strength, m_useSoftTexturing));

    // Apply the mask to the dab. The pattern repeats over the plane, so the dab
    // is split at the borders of the pattern.
    const auto wrap = [](int value, int size) {
        const int remainder = value % size;
        return remainder < 0 ? remainder + size : remainder;
    };

    const quint8 *maskData = reinterpret_cast<const quint8*>((placedMask.isEmpty() ? mask : placedMask).constData());
    const int pixelSize = dab->pixelSize();
    const int dabRowStride = rect.width() * pixelSize;

    for (int dabY = 0; dabY < rect.height();) {
        const int maskY = wrap(y + dabY, maskBounds.height());
        const int rows = qMin(rect.height() - dabY, maskBounds.height() - maskY);

        for (int dabX = 0; dabX < rect.width();) {
            const int maskX = wrap(x + dabX, maskBounds.width());
            const int columns = qMin(rect.width() - dabX, maskBounds.width() - maskX);

            compositeOp->composite(maskData + qsizetype(maskY) * maskBounds.width() + maskX,
                                   maskBounds.width(),
                                   dab->data() + qsizetype(dabY) * dabRowStride + dabX * pixelSize,
                                   dabRowStride,
                                   columns, rows);

            dabX += columns;
        }

        dabY += rows;
    }
}
