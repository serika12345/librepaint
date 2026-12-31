/*
 *  SPDX-FileCopyrightText: 2021 Wolthera van Hövell tot Westerflier
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: LGPL-2.1-only
 */
#ifndef KISVIDEOCOLORCHARACTERISTICS_H
#define KISVIDEOCOLORCHARACTERISTICS_H

#include <QString>

#include <KoColorProfileConstants.h>

#include "kritaui_export.h"

/// The color characteristics of a video that the video import accepts. The
/// names are the FFmpeg shorthands for the H.273 constants, which ffprobe
/// reports on the desktop and av_color_primaries_name() and
/// av_color_transfer_name() give for the code points that the in-process
/// decoders of Android and iPadOS read. Both paths go through the same names
/// so they accept the same set of values.
namespace KisVideoColorCharacteristics
{
KRITAUI_EXPORT ColorPrimaries colorPrimariesFromName(const QString &name);
KRITAUI_EXPORT TransferCharacteristics transferCharacteristicsFromName(const QString &name);
}

#endif
