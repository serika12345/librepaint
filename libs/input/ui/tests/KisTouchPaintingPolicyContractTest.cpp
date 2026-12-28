/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QPointingDevice>
#include <QStandardPaths>
#include <QTabletEvent>
#include <QTest>

#include <KConfigGroup>
#include <KSharedConfig>
#include <KoPointerEvent.h>
#include <KoToolFactoryBase.h>
#include <kis_input_config.h>
#include <kis_tool_proxy.h>

namespace
{
class SectionToolFactory final : public KoToolFactoryBase
{
public:
    SectionToolFactory(const QString &id, const QString &section)
        : KoToolFactoryBase(id)
    {
        setSection(section);
    }

    KoToolBase *createTool(KoCanvasBase *) override
    {
        return nullptr;
    }
};

// The stored values of KisConfig::TouchPainting.
enum TouchPainting {
    TouchPaintingAuto,
    TouchPaintingEnabled,
    TouchPaintingDisabled,
    TouchPaintingAutoAllTools,
};

void setTouchPainting(int value)
{
    KConfigGroup config = KSharedConfig::openConfig()->group(QString());
    config.writeEntry("touchPainting", value);
    config.sync();
}

bool draws(const QString &id, const QString &section)
{
    const SectionToolFactory factory(id, section);
    return KisToolProxy::toolDrawsWithTouch(&factory);
}

bool disableTouch(const KoToolFactoryBase &factory)
{
    return KisInputConfig(true).disableTouchOnCanvas(KisToolProxy::toolDrawsWithTouch(&factory));
}

void receivePenInput()
{
    QPointingDevice pen(QStringLiteral("pen"), 2, QInputDevice::DeviceType::Stylus,
                        QPointingDevice::PointerType::Pen,
                        QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
    QTabletEvent event(QEvent::TabletPress, &pen, QPointF(1.0, 1.0), QPointF(1.0, 1.0), 0.5, 0.0f, 0.0f,
                       0.0f, 0.0, 0.0f, Qt::NoModifier, Qt::LeftButton, Qt::LeftButton);
    KoPointerEvent pointerEvent(&event, QPointF(1.0, 1.0));
}
} // namespace

class KisTouchPaintingPolicyContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void drawingToolsComeFromTheToolboxSections();
    void autoKeepsFingersOnlyFromDrawingToolsAfterThePen();
};

void KisTouchPaintingPolicyContractTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void KisTouchPaintingPolicyContractTest::cleanupTestCase()
{
    KConfigGroup config = KSharedConfig::openConfig()->group(QString());
    config.deleteEntry("touchPainting");
    config.sync();
}

void KisTouchPaintingPolicyContractTest::drawingToolsComeFromTheToolboxSections()
{
    QVERIFY(KisToolProxy::toolDrawsWithTouch(nullptr));
    QVERIFY(draws(QStringLiteral("KritaShape/KisToolBrush"), ToolBoxSection::Shape));
    QVERIFY(draws(QStringLiteral("KritaFill/KisToolFill"), ToolBoxSection::Fill));
    QVERIFY(draws(QStringLiteral("KisToolSelectRectangular"), ToolBoxSection::Select));
    QVERIFY(draws(QStringLiteral("KarbonCalligraphyTool"), ToolBoxSection::Main));

    QVERIFY(!draws(QStringLiteral("KisToolTransform"), ToolBoxSection::Transform));
    QVERIFY(!draws(QStringLiteral("KisAssistantTool"), ToolBoxSection::View));
    QVERIFY(!draws(QStringLiteral("PanTool"), ToolBoxSection::Navigation));
    QVERIFY(!draws(QStringLiteral("InteractionTool"), ToolBoxSection::Main));
}

void KisTouchPaintingPolicyContractTest::autoKeepsFingersOnlyFromDrawingToolsAfterThePen()
{
    const SectionToolFactory brush(QStringLiteral("KritaShape/KisToolBrush"), ToolBoxSection::Shape);
    const SectionToolFactory transform(QStringLiteral("KisToolTransform"), ToolBoxSection::Transform);

    QVERIFY(!KoPointerEvent::tabletInputReceived());
    setTouchPainting(TouchPaintingAuto);
    QVERIFY(!disableTouch(brush));
    QVERIFY(!disableTouch(transform));

    receivePenInput();
    QVERIFY(KoPointerEvent::tabletInputReceived());

    setTouchPainting(TouchPaintingAuto);
    QVERIFY(disableTouch(brush));
    QVERIFY(!disableTouch(transform));

    setTouchPainting(TouchPaintingAutoAllTools);
    QVERIFY(disableTouch(brush));
    QVERIFY(disableTouch(transform));

    setTouchPainting(TouchPaintingEnabled);
    QVERIFY(!disableTouch(brush));
    QVERIFY(!disableTouch(transform));

    setTouchPainting(TouchPaintingDisabled);
    QVERIFY(disableTouch(brush));
    QVERIFY(disableTouch(transform));
}

QTEST_MAIN(KisTouchPaintingPolicyContractTest)

#include "KisTouchPaintingPolicyContractTest.moc"
