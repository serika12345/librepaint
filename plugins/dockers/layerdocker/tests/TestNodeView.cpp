/*
 *  SPDX-FileCopyrightText: 2015 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "TestNodeView.h"

#include <QPointingDevice>
#include <QSignalSpy>
#include <QTest>
#include <QTouchEvent>
#include <QDialog>
#include <QVBoxLayout>
#include <QGridLayout>

#include <KisLayerTouchGesture.h>
#include <NodeView.h>

#include "document/KisDocument.h"
#include "application/ui/orchestration/KisPart.h"
#include "kis_name_server.h"
#include "flake/kis_shape_controller.h"
#include "nodes/kis_node_model.h"
#include "kis_color_filter_combo.h"

#include <testresources.h>

void NodeViewTest::init()
{
    m_doc = KisPart::instance()->createDocument();

    m_nameServer = new KisNameServer();
    m_shapeController = new KisShapeController(m_nameServer, m_doc->undoStack());

    initBase();
}

void NodeViewTest::cleanup()
{
    cleanupBase();

    delete m_shapeController;
    delete m_nameServer;
    delete m_doc;
}


void NodeViewTest::testLayers()
{
#ifndef ENABLE_GUI_TESTS
    return;
#endif

    QDialog dlg;

    QFont font;
    font.setPointSizeF(8);
    dlg.setFont(font);

    KisNodeModel *model = new KisNodeModel(0);
    NodeView *view = new NodeView(&dlg);

    view->setModel(model);

    constructImage();
    addSelectionMasks();
    m_shapeController->setImage(m_image);

    model->setDummiesFacade(m_shapeController, m_image, m_shapeController, 0, 0);

    QVBoxLayout *layout = new QVBoxLayout(&dlg);
    KisColorFilterCombo *cb = new KisColorFilterCombo(&dlg);

    QSet<int> labels;
    for (int i = 0; i < 6; i++) {
        labels.insert(i);
    }
    cb->updateAvailableLabels(labels);

    QHBoxLayout *hbox = new QHBoxLayout(&dlg);
    hbox->addStretch(1);
    hbox->addWidget(cb);
    layout->addLayout(hbox);
    layout->addWidget(view);

    dlg.resize(280, 400);
    view->expandAll();

    dlg.exec();
}

#include "kis_color_label_selector_widget.h"

void NodeViewTest::testColorLabels()
{
#ifndef ENABLE_GUI_TESTS
    return;
#endif


    QDialog dlg;

    QFont font;
    font.setPointSizeF(8);
    dlg.setFont(font);

    KisColorLabelSelectorWidget *widget = new KisColorLabelSelectorWidget(&dlg);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    widget->setSizePolicy(policy);

    QVBoxLayout *layout = new QVBoxLayout(&dlg);
    layout->addWidget(widget);
    layout->addStretch(1);

    dlg.resize(280, 400);
    dlg.exec();
}

void NodeViewTest::twoRestingFingersHold_data()
{
    QTest::addColumn<bool>("landTogether");
    QTest::addColumn<int>("restMs");
    QTest::addColumn<int>("gesture");

    using G = KisLayerTouchGesture;
    QTest::newRow("together, hold") << true << 2 * G::HoldMs << int(G::TwoFingerHold);
    QTest::newRow("one after the other, hold") << false << 2 * G::HoldMs << int(G::TwoFingerHold);
    QTest::newRow("together, tap") << true << 0 << int(G::TwoFingerTap);
    QTest::newRow("one after the other, tap") << false << 0 << int(G::TwoFingerTap);
}

void NodeViewTest::twoRestingFingersHold()
{
    QFETCH(bool, landTogether);
    QFETCH(int, restMs);
    QFETCH(int, gesture);

    constructImage();
    m_shapeController->setImage(m_image);

    KisNodeModel model(0);
    NodeView view;
    view.setModel(&model);
    model.setDummiesFacade(m_shapeController, m_image, m_shapeController, 0, 0);
    view.resize(280, 400);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    const QModelIndex index = model.index(0, NodeView::DEFAULT_COL);
    QVERIFY(index.isValid());
    const QPointF first = view.viewport()->mapToGlobal(view.visualRect(index).center());
    const QPointF second = first + QPointF(30, 0);

    QSignalSpy gestures(&view, &NodeView::touchGestureRequested);
    QPointingDevice device;
    auto send = [&](QEvent::Type type, const QList<QEventPoint> &points) {
        QTouchEvent event(type, &device, Qt::NoModifier, points);
        view.trackTouch(&event);
    };
    auto point = [](int id, QEventPoint::State state, const QPointF &pos) {
        return QEventPoint(id, state, pos, pos);
    };

    // The fingers rest, so nothing arrives between the landing and the lift.
    if (landTogether) {
        send(QEvent::TouchBegin, {point(0, QEventPoint::Pressed, first), point(1, QEventPoint::Pressed, second)});
    } else {
        send(QEvent::TouchBegin, {point(0, QEventPoint::Pressed, first)});
        send(QEvent::TouchUpdate, {point(0, QEventPoint::Stationary, first), point(1, QEventPoint::Pressed, second)});
    }
    QTest::qWait(restMs);
    send(QEvent::TouchEnd, {point(0, QEventPoint::Released, first), point(1, QEventPoint::Released, second)});
    QTest::qWait(50);

    QCOMPARE(gestures.size(), 1);
    QCOMPARE(gestures.first().first().toInt(), gesture);
}

KISTEST_MAIN(NodeViewTest)
