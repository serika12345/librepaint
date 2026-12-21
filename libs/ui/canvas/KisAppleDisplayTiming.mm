/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisAppleDisplayTiming.h"

#include <KisLatencyProbe.h>

#include <QWindow>

#include <time.h>

#ifdef Q_OS_IOS
#import <UIKit/UIKit.h>
#else
#import <AppKit/AppKit.h>
#endif
#import <QuartzCore/CADisplayLink.h>

struct KisAppleDisplayLinkState {
    void *link = nullptr;
    qint64 vblankNs = 0;
    qint64 periodNs = 0;
    bool hasSample = false;
};

namespace
{
qint64 uptimeNs()
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}
}

/// The display link calls tick: once per refresh on the main thread.
@interface KisAppleDisplayLinkTarget : NSObject
{
@public
    KisAppleDisplayLinkState *state;
}
- (void)tick:(id)link;
@end

@implementation KisAppleDisplayLinkTarget
- (void)tick:(id)sender
{
    if (!state) return;
    qint64 vblankNs = 0;
    qint64 periodNs = 0;
#ifdef Q_OS_IOS
    CADisplayLink *link = (CADisplayLink *)sender;
    vblankNs = qint64(link.timestamp * 1'000'000'000.0);
    periodNs = qint64((link.targetTimestamp - link.timestamp) * 1'000'000'000.0);
#else
    if (@available(macOS 14.0, *)) {
        CADisplayLink *link = (CADisplayLink *)sender;
        vblankNs = qint64(link.timestamp * 1'000'000'000.0);
        periodNs = qint64((link.targetTimestamp - link.timestamp) * 1'000'000'000.0);
    } else {
        return;
    }
#endif
    state->vblankNs = vblankNs;
    state->periodNs = periodNs;
    state->hasSample = true;
    // x = the refresh period, y = the time from the reported vertical blank
    // to this callback, in microseconds.
    KisLatencyProbe::mark("apple_display_link",
                          double(periodNs) / 1000.0,
                          double(uptimeNs() - vblankNs) / 1000.0,
                          0);
}
@end

KisAppleDisplayTiming::KisAppleDisplayTiming()
    : d(new KisAppleDisplayLinkState)
{
}

KisAppleDisplayTiming::~KisAppleDisplayTiming()
{
    if (!d->link) return;
#ifdef Q_OS_IOS
    CADisplayLink *link = (__bridge CADisplayLink *)d->link;
    [link invalidate];
#if !__has_feature(objc_arc)
    [link release];
#endif
#else
    if (@available(macOS 14.0, *)) {
        CADisplayLink *link = (__bridge CADisplayLink *)d->link;
        [link invalidate];
#if !__has_feature(objc_arc)
        [link release];
#endif
    }
#endif
    d->link = nullptr;
}

qint64 KisAppleDisplayTiming::nowNs() const
{
    return uptimeNs();
}

bool KisAppleDisplayTiming::vblank(qint64 *vblankNs, qint64 *periodNs) const
{
    if (!d->hasSample || d->periodNs <= 0) return false;
    *vblankNs = d->vblankNs;
    *periodNs = d->periodNs;
    return true;
}

bool KisAppleDisplayTiming::allowsMultiplePresentsPerVBlank() const
{
    return true;
}


std::unique_ptr<KisDisplayTiming> KisAppleDisplayTiming::create(
    std::function<QWindow *()> window)
{
    std::unique_ptr<KisAppleDisplayTiming> timing(new KisAppleDisplayTiming());

    KisAppleDisplayLinkTarget *target =
        [[KisAppleDisplayLinkTarget alloc] init];
    target->state = timing->d.get();

    id link = nil;
#ifdef Q_OS_IOS
    link = [CADisplayLink displayLinkWithTarget:target
                                       selector:@selector(tick:)];
    if (@available(iOS 15.0, *)) {
        const CGFloat maximum = UIScreen.mainScreen.maximumFramesPerSecond;
        CADisplayLink *displayLink = (CADisplayLink *)link;
        // CAFrameRateRange rejects a zero minimum, so the screen's maximum
        // rate is the minimum, maximum and preferred rate of the range.
        displayLink.preferredFrameRateRange =
            CAFrameRateRangeMake(maximum, maximum, maximum);
    }
#else
    if (@available(macOS 14.0, *)) {
        QWindow *qwindow = window ? window() : nullptr;
        if (qwindow) {
            NSView *view = (__bridge NSView *)(void *)qwindow->winId();
            if (view) {
                link = [view displayLinkWithTarget:target
                                          selector:@selector(tick:)];
            }
        } else {
            // The pacer asks for the timing before a canvas window exists.
            // The link of the main screen still gives the refresh grid.
            link = [NSScreen.mainScreen displayLinkWithTarget:target
                                                     selector:@selector(tick:)];
        }
    }
#endif

    if (!link) {
#if !__has_feature(objc_arc)
        [target release];
#endif
        return nullptr;
    }

    [link addToRunLoop:[NSRunLoop mainRunLoop]
               forMode:NSRunLoopCommonModes];
#if !__has_feature(objc_arc)
    timing->d->link = (__bridge void *)[link retain];
    // The display link retains its target until it is invalidated.
    [target release];
#else
    timing->d->link = (__bridge void *)link;
#endif
    return timing;
}
