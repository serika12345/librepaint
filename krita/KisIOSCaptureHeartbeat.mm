/*
 * SPDX-FileCopyrightText: 2026 Krita contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#import <UIKit/UIKit.h>

#include <QtGlobal>
#include <QDebug>

#include "KisIOSCaptureHeartbeat.h"

/*
 * The square is a view of the Qt view or the UIWindow, above the view Qt
 * draws the canvas in, so the canvas render path and its event handling do not
 * change. It sits 40 points below the top edge, below the status bar. The
 * display link changes only this view's colour.
 */
@interface KisIOSCaptureHeartbeatDriver : NSObject
- (void)start;
- (void)tick:(CADisplayLink *)link;
@end

// Qt replaces the native view, for example when the first document opens: the
// weak reference then becomes nil instead of pointing to the released view.
static __weak UIView *s_applicationView = nil;
static UIView *s_square = nil;
static KisIOSCaptureHeartbeatDriver *s_driver = nil;
static CADisplayLink *s_link = nil;
static NSUInteger s_frame = 0;
static id s_windowDidBecomeVisibleObserver = nil;
static id s_windowDidBecomeKeyObserver = nil;
static id s_applicationDidBecomeActiveObserver = nil;

@implementation KisIOSCaptureHeartbeatDriver

- (void)start
{
    if (s_link) {
        return;
    }
    s_link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    if (@available(iOS 15.0, *)) {
        s_link.preferredFrameRateRange = CAFrameRateRangeMake(120, 120, 120);
    }
    [s_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

- (void)tick:(CADisplayLink *)link
{
    Q_UNUSED(link);
    if (!s_square) {
        return;
    }
    static UIColor *palette[] = {
        UIColor.redColor, UIColor.greenColor, UIColor.blueColor,
        UIColor.yellowColor, UIColor.magentaColor
    };
    s_frame += 1;
    s_square.backgroundColor = palette[s_frame % 5];
}

@end

static UIWindow *heartbeatWindow()
{
    if (s_applicationView.window) {
        return s_applicationView.window;
    }
    for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class]) {
            continue;
        }
        for (UIWindow *window in ((UIWindowScene *)scene).windows) {
            if (window.isKeyWindow) {
                return window;
            }
        }
    }
    return UIApplication.sharedApplication.keyWindow;
}

static void attachCaptureHeartbeat()
{
    if (s_square) {
        return;
    }
    UIView *container = s_applicationView ?: heartbeatWindow();
    if (!container) {
        return;
    }
    const CGFloat side = floor(MIN(container.bounds.size.width, container.bounds.size.height) * 0.02);
    s_square = [[UIView alloc] initWithFrame:CGRectMake(0, 40, side, side)];
    s_square.userInteractionEnabled = NO;
    s_square.backgroundColor = UIColor.grayColor;
    [container addSubview:s_square];
    [container bringSubviewToFront:s_square];
    if (!s_link) {
        s_driver = [[KisIOSCaptureHeartbeatDriver alloc] init];
        [s_driver start];
    }
    qInfo() << "Attached the screen capture heartbeat square to the main window";
}

void installKisIOSCaptureHeartbeat(void *nativeView)
{
    if (qEnvironmentVariableIntValue("LIBREPAINT_CAPTURE_HEARTBEAT") != 1) {
        return;
    }

    UIView *view = reinterpret_cast<UIView *>(nativeView);
    if (view) {
        s_applicationView = view;
    }

    attachCaptureHeartbeat();

    if (!s_windowDidBecomeVisibleObserver) {
        NSNotificationCenter *notificationCenter = NSNotificationCenter.defaultCenter;
        s_windowDidBecomeVisibleObserver = [notificationCenter
            addObserverForName:UIWindowDidBecomeVisibleNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *notification) {
                        Q_UNUSED(notification);
                        attachCaptureHeartbeat();
                    }];
        s_windowDidBecomeKeyObserver = [notificationCenter
            addObserverForName:UIWindowDidBecomeKeyNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *notification) {
                        Q_UNUSED(notification);
                        attachCaptureHeartbeat();
                    }];
        s_applicationDidBecomeActiveObserver = [notificationCenter
            addObserverForName:UIApplicationDidBecomeActiveNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *) {
                        attachCaptureHeartbeat();
                    }];
    }

    if (!s_applicationView.window) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!s_applicationView.window) {
                qWarning() << "Could not find the LibrePaint main window for the screen capture heartbeat";
            }
            attachCaptureHeartbeat();
        });
    } else {
        attachCaptureHeartbeat();
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        attachCaptureHeartbeat();
    });
}
