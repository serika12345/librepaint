/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_APPLE_DISPLAY_TIMING_H
#define KIS_APPLE_DISPLAY_TIMING_H

#include "KisCanvasFramePacer.h"
#include "kritaui_export.h"

#include <functional>
#include <memory>

class QWindow;

struct KisAppleDisplayLinkState;

/**
 * Display timing from a CADisplayLink (Issue #108, ipad5).
 *
 * The display link fires once per display refresh on the main run loop. Each
 * callback stores the vertical blank of the frame it was called for and the
 * refresh period that follows it, in nanoseconds of
 * clock_gettime_nsec_np(CLOCK_UPTIME_RAW). That clock is mach_absolute_time in
 * nanoseconds, the same clock that CADisplayLink timestamps use, so no
 * conversion is needed between them.
 *
 * The class is built only for iOS and macOS. On iOS the link is created with
 * +[CADisplayLink displayLinkWithTarget:selector:] and asks for the maximum
 * frame rate of the screen. On macOS the link comes from the NSView of the
 * window, or from the main screen when no window is given, and needs macOS 14
 * or later. Without a display link, create() returns null and the canvas
 * keeps the unpaced path.
 */
class KRITAUI_EXPORT KisAppleDisplayTiming : public KisDisplayTiming
{
public:
    /// The display link of window(); null when window() is null, when the OS
    /// cannot make one, or when no main run loop is available yet.
    static std::unique_ptr<KisDisplayTiming> create(
        std::function<QWindow *()> window = {});

    ~KisAppleDisplayTiming() override;

    qint64 nowNs() const override;
    bool vblank(qint64 *vblankNs, qint64 *periodNs) const override;
    /// The NSView compositor takes several presents within one refresh without
    /// blocking the main thread (mac21: duplicate presents at once did not
    /// stall it, unlike Windows).
    bool allowsMultiplePresentsPerVBlank() const override;

private:
    KisAppleDisplayTiming();

    std::unique_ptr<KisAppleDisplayLinkState> d;
};

#endif // KIS_APPLE_DISPLAY_TIMING_H
