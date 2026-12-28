/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_slider_spin_box.h"

#include <QGuiApplication>
#include <QLineEdit>
#include <QTest>
#include <QVBoxLayout>
#include <QWidget>
#include <qpa/qplatforminputcontext.h>

namespace
{

// QPlatformInputContext::inputMethodAccepted() reads the state that
// QInputMethod::update(Qt::ImEnabled) and focus changes store for the whole
// application, so any instance reports it.
bool inputMethodAccepted()
{
    const QPlatformInputContext probe;
    return probe.inputMethodAccepted();
}

// Enters and leaves the edit mode of a focused slider spin box with the
// Return key and reports whether Qt considers the input method accepted at
// each stage. iPadOS shows and hides the software keyboard from this state.
template<typename SliderSpinBoxType>
void verifyEditModeReachesTheInputMethod()
{
    QWidget window;
    auto *layout = new QVBoxLayout(&window);
    auto *slider = new SliderSpinBoxType(&window);
    layout->addWidget(slider);
    auto *lineEdit = slider->template findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    slider->setFocus(Qt::OtherFocusReason);
    QTRY_COMPARE(QGuiApplication::focusObject(), static_cast<QObject *>(slider));
    QVERIFY(!inputMethodAccepted());

    QTest::keyClick(slider, Qt::Key_Return);
    QVERIFY(!lineEdit->isReadOnly());
    QVERIFY(inputMethodAccepted());

    QTest::keyClick(slider, Qt::Key_Return);
    QVERIFY(lineEdit->isReadOnly());
    QVERIFY(!inputMethodAccepted());
}

} // namespace

class KisSliderSpinBoxInputMethodContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void integerEditModeReachesTheInputMethod();
    void doubleEditModeReachesTheInputMethod();
};

void KisSliderSpinBoxInputMethodContractTest::integerEditModeReachesTheInputMethod()
{
    verifyEditModeReachesTheInputMethod<KisSliderSpinBox>();
}

void KisSliderSpinBoxInputMethodContractTest::doubleEditModeReachesTheInputMethod()
{
    verifyEditModeReachesTheInputMethod<KisDoubleSliderSpinBox>();
}

QTEST_MAIN(KisSliderSpinBoxInputMethodContractTest)

#include "KisSliderSpinBoxInputMethodContractTest.moc"
