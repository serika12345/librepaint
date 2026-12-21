/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QByteArray>
#include <QStringList>
#include <QTest>

#include <KoColor.h>
#include <KoColorSpaceRegistry.h>

#include <kis_image.h>
#include <kis_paint_device.h>

#include <testutil.h>

#include "opengl/KisDeferredCanvasGlSetup.h"
#include "opengl/kis_opengl_image_textures.h"
#include "opengl/kis_opengl_update_info.h"
#include "opengl/kis_texture_tile_update_info.h"

namespace
{

// The test has no GL context, so the config and resize only record their
// place. refetchImage() runs the production method on real image textures and
// its full-image update carries the image content.
class RecordingTarget : public KisDeferredCanvasGlTarget
{
public:
    explicit RecordingTarget(KisOpenGLImageTexturesSP textures)
        : m_textures(textures)
    {
    }

    void setDisplayConfig(const KisDisplayConfig &config) override
    {
        Q_UNUSED(config);
        m_calls << QStringLiteral("config");
    }

    void finishResizingImage(qint32 width, qint32 height) override
    {
        Q_UNUSED(width);
        Q_UNUSED(height);
        m_calls << QStringLiteral("resize");
    }

    void refetchImage() override
    {
        m_calls << QStringLiteral("refetch");
        m_textures->refetchImage();
    }

    QStringList calls() const
    {
        return m_calls;
    }

private:
    KisOpenGLImageTexturesSP m_textures;
    QStringList m_calls;
};

struct TestImage {
    KisImageSP image;
    KisOpenGLImageTexturesSP textures;
};

TestImage createImageAndTextures()
{
    TestUtil::MaskParent parent(QRect(0, 0, 64, 64));
    KisImageSP image = parent.image;
    parent.layer->paintDevice()->fill(image->bounds(),
                                      KoColor(Qt::white, image->colorSpace()));
    parent.waitForImageAndShapeLayers();

    KisOpenGLImageTexturesSP textures =
        KisOpenGLImageTextures::createImageTextures(
            image, nullptr,
            KoColorConversionTransformation::IntentPerceptual,
            KoColorConversionTransformation::Empty);
    textures->testingForceInitialized();

    TestImage result;
    result.image = image;
    result.textures = textures;
    return result;
}

} // namespace

class KisOpenGLDeferredCanvasSetupContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void appliesTheDeferredStateBeforeOneImageRefetch();
    void refetchesTheImageWithoutDeferredState();
};

void KisOpenGLDeferredCanvasSetupContractTest::appliesTheDeferredStateBeforeOneImageRefetch()
{
    TestImage testImage = createImageAndTextures();
    KisOpenGLUpdateInfoSP refetched;
    testImage.textures->testingSetFullImageUpdateObserver(
        [&refetched](KisOpenGLUpdateInfoSP info) { refetched = info; });
    RecordingTarget target(testImage.textures);

    std::optional<KisDisplayConfig> displayConfig = KisDisplayConfig();
    std::optional<QSize> finishResize = QSize(64, 64);
    applyDeferredCanvasGlSetup(target, displayConfig, finishResize);

    QCOMPARE(target.calls(),
             QStringList({QStringLiteral("config"),
                          QStringLiteral("resize"),
                          QStringLiteral("refetch")}));
    QVERIFY(!displayConfig);
    QVERIFY(!finishResize);
    QVERIFY(refetched);
    QCOMPARE(refetched->dirtyImageRect(), testImage.image->bounds());
    QVERIFY(!refetched->tileList.isEmpty());

    const KisTextureTileUpdateInfoSP tile = refetched->tileList.first();
    QVERIFY(tile->patchPixelsLength() >= 4);
    const KoColor white(Qt::white, KoColorSpaceRegistry::instance()->rgb8());
    QCOMPARE(QByteArray(reinterpret_cast<const char *>(tile->data()), 4),
             QByteArray(reinterpret_cast<const char *>(white.data()), 4));
}

void KisOpenGLDeferredCanvasSetupContractTest::refetchesTheImageWithoutDeferredState()
{
    TestImage testImage = createImageAndTextures();
    KisOpenGLUpdateInfoSP refetched;
    testImage.textures->testingSetFullImageUpdateObserver(
        [&refetched](KisOpenGLUpdateInfoSP info) { refetched = info; });
    RecordingTarget target(testImage.textures);

    std::optional<KisDisplayConfig> displayConfig;
    std::optional<QSize> finishResize;
    applyDeferredCanvasGlSetup(target, displayConfig, finishResize);

    QCOMPARE(target.calls(), QStringList({QStringLiteral("refetch")}));
    QVERIFY(refetched);
    QVERIFY(!refetched->tileList.isEmpty());
}

QTEST_GUILESS_MAIN(KisOpenGLDeferredCanvasSetupContractTest)

#include "KisOpenGLDeferredCanvasSetupContractTest.moc"
