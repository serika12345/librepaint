/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QImage>
#include <QScopedPointer>
#include <QTest>

#include <simpletest.h>
#include <testpigment.h>

#include <KisLocalStrokeResources.h>
#include <KisMaskingBrushCompositeOpBase.h>
#include <KisMaskingBrushCompositeOpFactory.h>
#include <KoChannelInfo.h>
#include <KoColor.h>
#include <KoColorSpace.h>
#include <KoColorSpaceRegistry.h>
#include <KoCompositeOpRegistry.h>
#include <kis_fixed_paint_device.h>
#include <kis_paint_device.h>
#include <kis_paint_information.h>
#include <kis_properties_configuration.h>
#include <resources/KoPattern.h>

#include "KisTextureOptionData.h"
#include "kis_texture_option.h"

/**
 * The texture of a dab equals the grayscale pattern repeated over the plane and
 * composited pixel by pixel. The reference below computes it that way.
 */
class KisTextureOptionApplyContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void matchesTheTiledPattern_data();
    void matchesTheTiledPattern();
};

namespace
{

KoPatternSP createPattern(const QSize &size)
{
    QImage image(size, QImage::Format_ARGB32);
    for (int y = 0; y < size.height(); y++) {
        for (int x = 0; x < size.width(); x++) {
            const int value = (x * 37 + y * 91 + x * y) % 256;
            image.setPixel(x, y, qRgb(value, 255 - value, (value * 3) % 256));
        }
    }
    const QString name = QStringLiteral("texture-%1x%2").arg(size.width()).arg(size.height());
    return KoPatternSP(new KoPattern(image, name, name + QStringLiteral(".pat")));
}

KisFixedPaintDeviceSP createDab(const KoColorSpace *cs, const QSize &size)
{
    KisFixedPaintDeviceSP dab = new KisFixedPaintDevice(cs);
    dab->setRect(QRect(QPoint(), size));
    dab->lazyGrowBufferWithoutInitialization();

    quint8 *pixel = dab->data();
    for (int i = 0; i < size.width() * size.height(); i++) {
        cs->fromQColor(QColor((i * 7) % 256, (i * 13) % 256, (i * 29) % 256, (i * 11) % 256), pixel);
        pixel += cs->pixelSize();
    }
    return dab;
}

QString compositeOpId(int mode)
{
    switch (mode) {
    case KisTextureOptionData::MULTIPLY: return COMPOSITE_MULT;
    case KisTextureOptionData::SUBTRACT: return COMPOSITE_SUBTRACT;
    case KisTextureOptionData::HEIGHT: return QStringLiteral("height");
    case KisTextureOptionData::LINEAR_HEIGHT: return QStringLiteral("linear_height");
    default: return COMPOSITE_HARD_MIX_PHOTOSHOP;
    }
}

}

void KisTextureOptionApplyContractTest::initTestCase()
{
    // The application opens an image before it paints, so the tile store exists
    // before the texture cache and outlives it. Keep that order of the statics.
    KisPaintDeviceSP device = new KisPaintDevice(KoColorSpaceRegistry::instance()->alpha8());
    device->fill(QRect(0, 0, 1, 1), KoColor(Qt::black, device->colorSpace()));
}

void KisTextureOptionApplyContractTest::matchesTheTiledPattern_data()
{
    QTest::addColumn<QSize>("patternSize");
    QTest::addColumn<QSize>("dabSize");
    QTest::addColumn<QPoint>("offset");
    QTest::addColumn<QPoint>("textureOffset");
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("softTexturing");
    QTest::addColumn<bool>("sixteenBit");

    const QList<QSize> patternSizes {QSize(2, 2), QSize(7, 5), QSize(64, 64), QSize(150, 97)};
    const QList<QSize> dabSizes {QSize(1, 1), QSize(13, 10), QSize(170, 131)};
    const QList<QPoint> offsets {QPoint(0, 0), QPoint(60, 60), QPoint(-1, -1), QPoint(-777, 1234)};
    const QList<int> modes {KisTextureOptionData::MULTIPLY, KisTextureOptionData::SUBTRACT,
                            KisTextureOptionData::HEIGHT, KisTextureOptionData::LINEAR_HEIGHT,
                            KisTextureOptionData::HARD_MIX_PHOTOSHOP};

    for (const QSize &patternSize : patternSizes) {
        for (const QSize &dabSize : dabSizes) {
            for (const QPoint &offset : offsets) {
                for (int mode : modes) {
                    const bool variant = (mode + offset.x()) % 2;
                    const QPoint textureOffset = variant ? QPoint(31, 3) : QPoint();
                    const QByteArray name =
                        QStringLiteral("pattern %1x%2 dab %3x%4 at %5,%6 mode %7")
                            .arg(patternSize.width()).arg(patternSize.height())
                            .arg(dabSize.width()).arg(dabSize.height())
                            .arg(offset.x()).arg(offset.y()).arg(mode).toLatin1();
                    QTest::newRow(name.constData())
                        << patternSize << dabSize << offset << textureOffset << mode << variant << !variant;
                }
            }
        }
    }
}

void KisTextureOptionApplyContractTest::matchesTheTiledPattern()
{
    QFETCH(QSize, patternSize);
    QFETCH(QSize, dabSize);
    QFETCH(QPoint, offset);
    QFETCH(QPoint, textureOffset);
    QFETCH(int, mode);
    QFETCH(bool, softTexturing);
    QFETCH(bool, sixteenBit);

    KoPatternSP pattern = createPattern(patternSize);
    KisResourcesInterfaceSP resources(new KisLocalStrokeResources({pattern}));

    KisTextureOptionData data;
    data.textureData = KisEmbeddedTextureData::fromPattern(pattern);
    data.isEnabled = true;
    data.offsetX = textureOffset.x();
    data.offsetY = textureOffset.y();
    data.texturingMode = KisTextureOptionData::TexturingMode(mode);
    data.useSoftTexturing = softTexturing;

    KisPropertiesConfigurationSP settings(new KisPropertiesConfiguration);
    data.write(settings.data());
    settings->setProperty("Texture/Strength/Value", 0.7);

    const KoColorSpace *cs = sixteenBit ? KoColorSpaceRegistry::instance()->rgb16()
                                        : KoColorSpaceRegistry::instance()->rgb8();
    const KisPaintInformation info(QPointF(10, 10), 0.8);

    KisFixedPaintDeviceSP expected = createDab(cs, dabSize);
    {
        const QImage image = pattern->pattern();
        const auto wrap = [](int value, int size) { return ((value % size) + size) % size; };
        const int originX = offset.x() % patternSize.width() - textureOffset.x();
        const int originY = offset.y() % patternSize.height() - textureOffset.y();

        QByteArray mask;
        for (int y = 0; y < dabSize.height(); y++) {
            for (int x = 0; x < dabSize.width(); x++) {
                const QRgb pixel = image.pixel(wrap(originX + x, patternSize.width()),
                                               wrap(originY + y, patternSize.height()));
                mask.append(char((qRed(pixel) * 11 + qGreen(pixel) * 16 + qBlue(pixel) * 5) / 32));
            }
        }

        KoChannelInfo *alpha = nullptr;
        Q_FOREACH (KoChannelInfo *channel, cs->channels()) {
            if (channel->channelType() == KoChannelInfo::ALPHA) alpha = channel;
        }
        QVERIFY(alpha);

        KisStrengthOption strengthOption(settings.data());
        QScopedPointer<KisMaskingBrushCompositeOpBase> op(
            KisMaskingBrushCompositeOpFactory::createForAlphaSrc(
                compositeOpId(mode), alpha->channelValueType(), cs->pixelSize(),
                alpha->pos(), strengthOption.apply(info), softTexturing));

        for (int i = 0; i < mask.size(); i++) {
            op->composite(reinterpret_cast<const quint8 *>(mask.constData()) + i, 1,
                          expected->data() + i * cs->pixelSize(), cs->pixelSize(), 1, 1);
        }
    }

    KisFixedPaintDeviceSP dab = createDab(cs, dabSize);
    const QByteArray untextured(reinterpret_cast<const char *>(dab->data()),
                                dabSize.width() * dabSize.height() * cs->pixelSize());

    KisTextureOption option(settings.data(), resources, nullptr, 0);
    QVERIFY(option.m_enabled);
    option.apply(dab, offset, info);

    const QByteArray actual(reinterpret_cast<const char *>(dab->data()), untextured.size());
    const QByteArray reference(reinterpret_cast<const char *>(expected->data()), untextured.size());
    QVERIFY(actual == reference);

    if (dabSize.width() > 100) {
        QVERIFY(actual != untextured);
    }
}

KISTEST_MAIN(KisTextureOptionApplyContractTest)

#include "KisTextureOptionApplyContractTest.moc"
