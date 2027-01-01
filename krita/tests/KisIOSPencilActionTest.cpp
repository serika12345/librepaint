/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../KisIOSPencilAction.h"

#include <QTest>

class KisIOSPencilActionTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void followsThePreference_data();
    void followsThePreference();
    void squeezeActsOnce();
};

void KisIOSPencilActionTest::followsThePreference_data()
{
    QTest::addColumn<int>("preference");
    QTest::addColumn<int>("action");

    const auto row = [](const char *name, KisIOSPencilPreference preference, KisIOSPencilAction action) {
        QTest::newRow(name) << int(preference) << int(action);
    };
    row("ignore", KisIOSPencilPreference::Ignore, KisIOSPencilAction::None);
    row("eraser", KisIOSPencilPreference::SwitchEraser, KisIOSPencilAction::SwitchEraser);
    row("previous", KisIOSPencilPreference::SwitchPrevious, KisIOSPencilAction::SwitchPrevious);
    row("color", KisIOSPencilPreference::ShowColorPalette, KisIOSPencilAction::TogglePopupPalette);
    row("ink", KisIOSPencilPreference::ShowInkAttributes, KisIOSPencilAction::ToggleBrushEditor);
    row("contextual", KisIOSPencilPreference::ShowContextualPalette, KisIOSPencilAction::TogglePopupPalette);
    row("shortcut", KisIOSPencilPreference::RunSystemShortcut, KisIOSPencilAction::None);
    row("unknown", KisIOSPencilPreference::Unknown, KisIOSPencilAction::None);
}

void KisIOSPencilActionTest::followsThePreference()
{
    QFETCH(int, preference);
    QFETCH(int, action);

    const auto value = static_cast<KisIOSPencilPreference>(preference);
    QCOMPARE(int(kisIOSPencilTapAction(value)), action);
    QCOMPARE(int(kisIOSPencilSqueezeAction(value, KisIOSPencilPhase::Ended)), action);
}

void KisIOSPencilActionTest::squeezeActsOnce()
{
    for (const KisIOSPencilPhase phase : {KisIOSPencilPhase::Began,
                                          KisIOSPencilPhase::Changed,
                                          KisIOSPencilPhase::Cancelled}) {
        QCOMPARE(int(kisIOSPencilSqueezeAction(KisIOSPencilPreference::SwitchEraser, phase)),
                 int(KisIOSPencilAction::None));
    }
}

QTEST_GUILESS_MAIN(KisIOSPencilActionTest)

#include "KisIOSPencilActionTest.moc"
