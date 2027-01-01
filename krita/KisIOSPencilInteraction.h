/*
 * SPDX-FileCopyrightText: 2026 Krita contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_IOS_PENCIL_INTERACTION_H
#define KIS_IOS_PENCIL_INTERACTION_H

#include <QPointF>

#include <optional>

#include "KisIOSPencilAction.h"

/// \p globalPosition is the point below the hovering pen, in the global
/// coordinates of Qt. It is empty when the pen is too far from the screen.
using KisIOSPencilActionHandler = void (*)(KisIOSPencilAction action,
                                           std::optional<QPointF> globalPosition);

void installKisIOSPencilInteraction(void *nativeView, KisIOSPencilActionHandler handler);

#endif
