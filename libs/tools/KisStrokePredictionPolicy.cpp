/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictionPolicy.h"

#include <QtGlobal>

namespace KisStrokePredictionPolicy
{

KisStrokePredictionPolicyReason evaluate(const KisStrokePredictionPolicyInput &input)
{
    if (!input.settingEnabled) {
        return KisStrokePredictionPolicyReason::SettingOff;
    }

    if (!input.toolSupported) {
        return KisStrokePredictionPolicyReason::Tool;
    }

    if (input.smoothingType != 0 && input.smoothingType != 1) {
        return KisStrokePredictionPolicyReason::Smoothing;
    }

    if (input.paintOpId != QStringLiteral("paintbrush")) {
        return KisStrokePredictionPolicyReason::PaintOp;
    }

    if (input.assistantActive) {
        return KisStrokePredictionPolicyReason::Assistant;
    }

    return KisStrokePredictionPolicyReason::Enabled;
}

const char *reasonName(KisStrokePredictionPolicyReason reason)
{
    switch (reason) {
    case KisStrokePredictionPolicyReason::Enabled:
        return "enabled";
    case KisStrokePredictionPolicyReason::SettingOff:
        return "setting_off";
    case KisStrokePredictionPolicyReason::Smoothing:
        return "smoothing";
    case KisStrokePredictionPolicyReason::PaintOp:
        return "paintop";
    case KisStrokePredictionPolicyReason::Assistant:
        return "assistant";
    case KisStrokePredictionPolicyReason::Tool:
        return "tool";
    }
    return "unknown";
}

} // namespace KisStrokePredictionPolicy
