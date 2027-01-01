/*
 * SPDX-FileCopyrightText: 2026 Krita contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#import <UIKit/UIKit.h>

#include <QCoreApplication>
#include <QDebug>
#include <QMetaObject>

#include "KisIOSPencilInteraction.h"

static KisIOSPencilActionHandler s_handler = nullptr;

static void queueAction(KisIOSPencilAction action, std::optional<QPointF> globalPosition)
{
    if (action == KisIOSPencilAction::None) {
        return;
    }
    QMetaObject::invokeMethod(QCoreApplication::instance(), [action, globalPosition]() {
        if (s_handler) {
            s_handler(action, globalPosition);
        }
    }, Qt::QueuedConnection);
}

static KisIOSPencilPreference pencilPreference(UIPencilPreferredAction action)
{
    switch (action) {
    case UIPencilPreferredActionIgnore:
        return KisIOSPencilPreference::Ignore;
    case UIPencilPreferredActionSwitchEraser:
        return KisIOSPencilPreference::SwitchEraser;
    case UIPencilPreferredActionSwitchPrevious:
        return KisIOSPencilPreference::SwitchPrevious;
    case UIPencilPreferredActionShowColorPalette:
        return KisIOSPencilPreference::ShowColorPalette;
    case UIPencilPreferredActionShowInkAttributes:
        return KisIOSPencilPreference::ShowInkAttributes;
    case UIPencilPreferredActionShowContextualPalette:
        return KisIOSPencilPreference::ShowContextualPalette;
    case UIPencilPreferredActionRunSystemShortcut:
        return KisIOSPencilPreference::RunSystemShortcut;
    default:
        qInfo() << "Unknown Apple Pencil preference:" << qint64(action);
        return KisIOSPencilPreference::Unknown;
    }
}

API_AVAILABLE(ios(17.5))
static KisIOSPencilPhase pencilPhase(UIPencilInteractionPhase phase)
{
    switch (phase) {
    case UIPencilInteractionPhaseBegan:
        return KisIOSPencilPhase::Began;
    case UIPencilInteractionPhaseChanged:
        return KisIOSPencilPhase::Changed;
    case UIPencilInteractionPhaseEnded:
        return KisIOSPencilPhase::Ended;
    case UIPencilInteractionPhaseCancelled:
        break;
    }
    return KisIOSPencilPhase::Cancelled;
}

// The pose uses the coordinates of the view that holds the interaction. That is
// the window, and the global coordinates of Qt iOS are those of its root view,
// which fills the window.
API_AVAILABLE(ios(17.5))
static std::optional<QPointF> globalPosition(UIPencilHoverPose *pose)
{
    if (!pose) {
        return std::nullopt;
    }
    return QPointF::fromCGPoint(pose.location);
}

@interface KritaIOSPencilInteractionDelegate : NSObject <UIPencilInteractionDelegate>
@end

@implementation KritaIOSPencilInteractionDelegate

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wdeprecated-implementations"
- (void)pencilInteractionDidTap:(UIPencilInteraction *)interaction
{
    Q_UNUSED(interaction);
    queueAction(kisIOSPencilTapAction(pencilPreference(UIPencilInteraction.preferredTapAction)),
                std::nullopt);
}
#pragma clang diagnostic pop

- (void)pencilInteraction:(UIPencilInteraction *)interaction
             didReceiveTap:(UIPencilInteractionTap *)tap API_AVAILABLE(ios(17.5))
{
    Q_UNUSED(interaction);
    queueAction(kisIOSPencilTapAction(pencilPreference(UIPencilInteraction.preferredTapAction)),
                globalPosition(tap.hoverPose));
}

- (void)pencilInteraction:(UIPencilInteraction *)interaction
         didReceiveSqueeze:(UIPencilInteractionSqueeze *)squeeze API_AVAILABLE(ios(17.5))
{
    Q_UNUSED(interaction);
    queueAction(kisIOSPencilSqueezeAction(pencilPreference(UIPencilInteraction.preferredSqueezeAction),
                                          pencilPhase(squeeze.phase)),
                globalPosition(squeeze.hoverPose));
}

@end

static KritaIOSPencilInteractionDelegate *s_delegate = nil;
static UIPencilInteraction *s_interaction = nil;
// Qt replaces the native view, for example when the first document opens: the
// weak reference then becomes nil instead of pointing to the released view.
static __weak UIView *s_applicationView = nil;
static UIWindow *s_applicationWindow = nil;
static id s_windowDidBecomeVisibleObserver = nil;
static id s_windowDidBecomeKeyObserver = nil;
static id s_applicationDidBecomeActiveObserver = nil;

static bool attachPencilInteraction()
{
    if (UIWindow *current = s_applicationView.window; current && current != s_applicationWindow) {
        [s_applicationWindow release];
        s_applicationWindow = [current retain];
    }
    if (!s_applicationWindow) {
        return false;
    }

    UIView *attachedView = s_interaction.view;
    if (attachedView == s_applicationWindow) {
        return true;
    }
    if (attachedView) {
        [attachedView removeInteraction:s_interaction];
    }
    [s_applicationWindow addInteraction:s_interaction];

    qInfo() << "Attached Apple Pencil interaction to the main window";
    return true;
}

void installKisIOSPencilInteraction(void *nativeView, KisIOSPencilActionHandler handler)
{
    UIView *view = reinterpret_cast<UIView *>(nativeView);
    s_handler = handler;
    if (view) {
        s_applicationView = view;
    }

    if (!s_interaction) {
        // UIPencilInteraction holds its delegate weakly. Keep both objects
        // alive for the process lifetime.
        s_delegate = [[KritaIOSPencilInteractionDelegate alloc] init];
        s_interaction = [[UIPencilInteraction alloc] init];
        s_interaction.delegate = s_delegate;
    }

    if (!s_windowDidBecomeVisibleObserver) {
        NSNotificationCenter *notificationCenter = NSNotificationCenter.defaultCenter;
        s_windowDidBecomeVisibleObserver = [notificationCenter
            addObserverForName:UIWindowDidBecomeVisibleNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *notification) {
                        Q_UNUSED(notification);
                        attachPencilInteraction();
                    }];
        s_windowDidBecomeKeyObserver = [notificationCenter
            addObserverForName:UIWindowDidBecomeKeyNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *notification) {
                        Q_UNUSED(notification);
                        attachPencilInteraction();
                    }];
        s_applicationDidBecomeActiveObserver = [notificationCenter
            addObserverForName:UIApplicationDidBecomeActiveNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *) {
                        attachPencilInteraction();
                    }];
    }

    if (!attachPencilInteraction()) {
        // Qt enters main() before UIKit connects its UIWindowScene. Retry once
        // the event loop starts; the observers above also cover later window
        // activation and foreground transitions without changing the target.
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!attachPencilInteraction()) {
                qWarning() << "Could not attach Apple Pencil interaction to the LibrePaint main window";
            }
        });
    }
}
