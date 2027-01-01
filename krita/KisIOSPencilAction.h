/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_IOS_PENCIL_ACTION_H
#define KIS_IOS_PENCIL_ACTION_H

/*
 * Which action an Apple Pencil gesture runs. The header uses no UIKit type, so
 * the test of this contract runs on every platform.
 */

/// The values of UIPencilPreferredAction, which the user picks in Settings.
enum class KisIOSPencilPreference {
    Ignore,
    SwitchEraser,
    SwitchPrevious,
    ShowColorPalette,
    ShowInkAttributes,
    ShowContextualPalette,
    RunSystemShortcut,
    Unknown
};

/// The values of UIPencilInteractionPhase.
enum class KisIOSPencilPhase {
    Began,
    Changed,
    Ended,
    Cancelled
};

enum class KisIOSPencilAction {
    None,
    SwitchEraser,
    SwitchPrevious,
    TogglePopupPalette,
    ToggleBrushEditor
};

inline KisIOSPencilAction kisIOSPencilTapAction(KisIOSPencilPreference preference)
{
    switch (preference) {
    case KisIOSPencilPreference::SwitchEraser:
        return KisIOSPencilAction::SwitchEraser;
    case KisIOSPencilPreference::SwitchPrevious:
        return KisIOSPencilAction::SwitchPrevious;
    case KisIOSPencilPreference::ShowColorPalette:
        // The pop-up palette holds the color selector and the recent colors.
    case KisIOSPencilPreference::ShowContextualPalette:
        return KisIOSPencilAction::TogglePopupPalette;
    case KisIOSPencilPreference::ShowInkAttributes:
        return KisIOSPencilAction::ToggleBrushEditor;
    case KisIOSPencilPreference::Ignore:
    case KisIOSPencilPreference::RunSystemShortcut: // The system runs it.
    case KisIOSPencilPreference::Unknown:
        break;
    }
    return KisIOSPencilAction::None;
}

/// A squeeze reports several phases and acts once, when it ends.
inline KisIOSPencilAction kisIOSPencilSqueezeAction(KisIOSPencilPreference preference,
                                                    KisIOSPencilPhase phase)
{
    return phase == KisIOSPencilPhase::Ended ? kisIOSPencilTapAction(preference)
                                             : KisIOSPencilAction::None;
}

#endif
