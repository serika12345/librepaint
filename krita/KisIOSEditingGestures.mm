/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#import <UIKit/UIKit.h>
#import <objc/runtime.h>

#include "KisIOSEditingGestures.h"

static UIEditingInteractionConfiguration noEditingInteraction(id, SEL)
{
    return UIEditingInteractionConfigurationNone;
}

void disableKisIOSEditingGestures(void *nativeView)
{
    UIView *view = reinterpret_cast<UIView *>(nativeView);
    if (!view) {
        return;
    }

    // UIKit asks the responder that handles the touches. Qt does not answer
    // the question, so its view class gets an answer of its own.
    const SEL selector = @selector(editingInteractionConfiguration);
    const Method method = class_getInstanceMethod([UIResponder class], selector);
    if (method) {
        class_replaceMethod([view class], selector,
                            reinterpret_cast<IMP>(noEditingInteraction),
                            method_getTypeEncoding(method));
    }
}
