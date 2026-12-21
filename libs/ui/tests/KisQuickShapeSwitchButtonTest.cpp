/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QWidget>

#include "tool/KisQuickShapeSwitchButton.h"

class KisQuickShapeSwitchButtonTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void clickReportsOnceAndHides();
    void leavesByItself();
    void avoidsTheShape();
};

void KisQuickShapeSwitchButtonTest::clickReportsOnceAndHides()
{
    QWidget canvas;
    canvas.resize(800, 600);
    canvas.show();
    KisQuickShapeSwitchButton button(&canvas);
    QSignalSpy clicked(&button, &KisQuickShapeSwitchButton::clicked);
    auto *widget = canvas.findChild<QPushButton *>(QStringLiteral("quick-shape-switch"));
    QVERIFY(widget);
    QVERIFY(!widget->isVisible());

    button.offer(QStringLiteral("Circle"), QRect(100, 100, 200, 200));
    QVERIFY(widget->isVisible());
    QCOMPARE(widget->text(), QStringLiteral("Circle"));
    QTest::mouseClick(widget, Qt::LeftButton);
    QCOMPARE(clicked.count(), 1);
    QVERIFY(!widget->isVisible());
    QVERIFY(!button.isOffered());

    button.offer(QStringLiteral("As Drawn"), QRect());
    QVERIFY(widget->isVisible());
    button.hide();
    QVERIFY(!widget->isVisible());
    QCOMPARE(clicked.count(), 1);
}

void KisQuickShapeSwitchButtonTest::leavesByItself()
{
    QWidget canvas;
    canvas.resize(800, 600);
    canvas.show();
    KisQuickShapeSwitchButton button(&canvas);
    button.offer(QStringLiteral("Circle"), QRect());
    QVERIFY(button.isOffered());
    QTRY_VERIFY_WITH_TIMEOUT(!button.isOffered(), KisQuickShapeSwitchButton::VisibleTimeMs + 2000);
}

void KisQuickShapeSwitchButtonTest::avoidsTheShape()
{
    QWidget canvas;
    canvas.resize(800, 600);
    canvas.show();
    KisQuickShapeSwitchButton button(&canvas);
    auto *widget = canvas.findChild<QPushButton *>(QStringLiteral("quick-shape-switch"));
    QVERIFY(widget);
    button.offer(QStringLiteral("Circle"), QRect(300, 100, 200, 200));
    QVERIFY(widget->geometry().top() > 450);
    button.offer(QStringLiteral("Circle"), QRect(300, 300, 200, 290));
    QVERIFY(widget->geometry().bottom() < 150);
    QVERIFY(canvas.rect().contains(widget->geometry()));
}

QTEST_MAIN(KisQuickShapeSwitchButtonTest)

#include "KisQuickShapeSwitchButtonTest.moc"
