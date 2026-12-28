/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_simplified_action_policy_strategy.h"

#include <KoPointerEvent.h>
#include <kis_coordinates_converter.h>

#include <QCursor>
#include <QMouseEvent>
#include <QTest>

#include "kistest.h"

namespace
{

class RecordingStrategy : public KisSimplifiedActionPolicyStrategy
{
public:
    explicit RecordingStrategy(const KisCoordinatesConverter *converter)
        : KisSimplifiedActionPolicyStrategy(converter)
    {
    }

    void paint(QPainter &, const KoColorDisplayRendererInterface *) override {}
    QCursor getCurrentCursor() const override { return QCursor(); }
    void externalConfigChanged() override {}

    QPointF functionPos;
    QPointF functionPosAtBegin;
    int beginCount = 0;

protected:
    using KisSimplifiedActionPolicyStrategy::beginPrimaryAction;
    using KisSimplifiedActionPolicyStrategy::continuePrimaryAction;
    using KisSimplifiedActionPolicyStrategy::endPrimaryAction;

    void setTransformFunction(const QPointF &mousePos, bool, bool, bool) override
    {
        functionPos = mousePos;
    }

    bool beginPrimaryAction(const QPointF &) override
    {
        functionPosAtBegin = functionPos;
        ++beginCount;
        return true;
    }

    void continuePrimaryAction(const QPointF &, bool, bool) override {}
    bool endPrimaryAction() override { return true; }
};

KoPointerEvent pressAt(QMouseEvent *mouseEvent, const QPointF &documentPoint)
{
    return KoPointerEvent(mouseEvent, documentPoint);
}

} // namespace

class KisSimplifiedActionPolicyStrategyContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void primaryPressChoosesFunctionAtPressPosition();
    void alternatePressChoosesFunctionAtPressPosition();
};

void KisSimplifiedActionPolicyStrategyContractTest::primaryPressChoosesFunctionAtPressPosition()
{
    KisCoordinatesConverter converter;
    RecordingStrategy strategy(&converter);
    KisSimplifiedActionPolicyStrategy &policy = strategy;

    const QPointF releasePoint(10.0, 10.0);
    const QPointF cornerPoint(200.0, 150.0);

    QMouseEvent releaseMouse(QEvent::MouseMove, releasePoint, releasePoint, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    KoPointerEvent releaseEvent = pressAt(&releaseMouse, releasePoint);
    policy.hoverActionCommon(&releaseEvent);
    policy.activatePrimaryAction();
    QCOMPARE(strategy.functionPos, converter.documentToImage(releasePoint));

    // A pen without hover presses on the corner with no move after the
    // previous release.
    QMouseEvent pressMouse(QEvent::MouseButtonPress, cornerPoint, cornerPoint, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    KoPointerEvent pressEvent = pressAt(&pressMouse, cornerPoint);
    QVERIFY(policy.beginPrimaryAction(&pressEvent));

    QCOMPARE(strategy.beginCount, 1);
    QCOMPARE(strategy.functionPosAtBegin, converter.documentToImage(cornerPoint));
}

void KisSimplifiedActionPolicyStrategyContractTest::alternatePressChoosesFunctionAtPressPosition()
{
    KisCoordinatesConverter converter;
    RecordingStrategy strategy(&converter);
    KisSimplifiedActionPolicyStrategy &policy = strategy;

    const QPointF releasePoint(10.0, 10.0);
    const QPointF cornerPoint(200.0, 150.0);

    QMouseEvent releaseMouse(QEvent::MouseMove, releasePoint, releasePoint, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    KoPointerEvent releaseEvent = pressAt(&releaseMouse, releasePoint);
    policy.hoverActionCommon(&releaseEvent);
    policy.activateAlternateAction(KisTool::ChangeSize);

    QMouseEvent pressMouse(QEvent::MouseButtonPress, cornerPoint, cornerPoint, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    KoPointerEvent pressEvent = pressAt(&pressMouse, cornerPoint);
    QVERIFY(policy.beginAlternateAction(&pressEvent, KisTool::ChangeSize));

    QCOMPARE(strategy.beginCount, 1);
    QCOMPARE(strategy.functionPosAtBegin, converter.documentToImage(cornerPoint));
}

KISTEST_MAIN(KisSimplifiedActionPolicyStrategyContractTest)

#include "KisSimplifiedActionPolicyStrategyContractTest.moc"
