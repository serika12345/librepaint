/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "canvas/KisQuickShapeTouchSource.h"

#include <KisFingerHoldDetector.h>

#include <QPointer>

#import <UIKit/UIKit.h>
#import <UIKit/UIGestureRecognizerSubclass.h>

namespace
{
QPointer<QObject> s_receiver;
std::function<void(const KisTouchContact &)> s_handler;
}

/// Reads the fingers without taking them from the Qt view. UIKit hands a
/// recognizer only the touches that begin after it is attached, so fingers
/// that rested on the screen before are not reported.
@interface KisQuickShapeTouchRecognizer : UIGestureRecognizer
@end

static KisQuickShapeTouchRecognizer *s_recognizer = nil;

@implementation KisQuickShapeTouchRecognizer

- (instancetype)init
{
    self = [super init];
    if (self) {
        self.allowedTouchTypes = @[ @(UITouchTypeDirect) ];
        self.cancelsTouchesInView = NO;
        self.delaysTouchesBegan = NO;
        self.delaysTouchesEnded = NO;
    }
    return self;
}

- (BOOL)canPreventGestureRecognizer:(UIGestureRecognizer *)recognizer
{
    Q_UNUSED(recognizer);
    return NO;
}

- (BOOL)canBePreventedByGestureRecognizer:(UIGestureRecognizer *)recognizer
{
    Q_UNUSED(recognizer);
    return NO;
}

- (void)report:(NSSet<UITouch *> *)touches phase:(KisTouchContact::Phase)phase
{
    for (UITouch *touch in touches) {
        if (!s_receiver || !s_handler) {
            return;
        }
        const CGPoint location = [touch locationInView:self.view];
        KisTouchContact contact;
        contact.phase = phase;
        // A UITouch object stays the same from the touch to the lift.
        contact.id = int(reinterpret_cast<quintptr>(touch) >> 4);
        contact.position = QPointF(location.x, location.y);
        contact.timeMs = qint64(touch.timestamp * 1000.0);
        contact.majorAxis = 2.0 * touch.majorRadius;
        s_handler(contact);
    }
}

- (void)finishWithEvent:(UIEvent *)event
{
    for (UITouch *touch in [event touchesForGestureRecognizer:self]) {
        if (touch.phase != UITouchPhaseEnded && touch.phase != UITouchPhaseCancelled) {
            return;
        }
    }
    self.state = UIGestureRecognizerStateFailed;
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
    [super touchesBegan:touches withEvent:event];
    [self report:touches phase:KisTouchContact::Press];
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
    [super touchesMoved:touches withEvent:event];
    [self report:touches phase:KisTouchContact::Move];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
    [super touchesEnded:touches withEvent:event];
    [self report:touches phase:KisTouchContact::Release];
    [self finishWithEvent:event];
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
    [super touchesCancelled:touches withEvent:event];
    [self report:touches phase:KisTouchContact::Cancel];
    [self finishWithEvent:event];
}

@end

static UIWindow *activeWindow()
{
    for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
        if ([scene isKindOfClass:UIWindowScene.class]
            && scene.activationState == UISceneActivationStateForegroundActive) {
            UIWindow *window = ((UIWindowScene *)scene).keyWindow;
            if (window) {
                return window;
            }
        }
    }
    return nil;
}

namespace KisQuickShapeTouchSource
{
bool start(QObject *receiver, std::function<void(const KisTouchContact &)> handler)
{
    stop();
    UIWindow *window = activeWindow();
    if (!window) {
        return false;
    }
    if (!s_recognizer) {
        // Kept for the process lifetime.
        s_recognizer = [[KisQuickShapeTouchRecognizer alloc] init];
    }
    s_receiver = receiver;
    s_handler = std::move(handler);
    [window addGestureRecognizer:s_recognizer];
    return true;
}

void stop()
{
    s_receiver = nullptr;
    s_handler = nullptr;
    if (s_recognizer.view) {
        [s_recognizer.view removeGestureRecognizer:s_recognizer];
    }
}

qreal maxFingerSize()
{
    // UIKit reports the radius in coarse steps. On an iPad Pro (11-inch)
    // fingers began at 42 and 63 points of diameter and grew up to 83.
    return 90.0;
}
}
