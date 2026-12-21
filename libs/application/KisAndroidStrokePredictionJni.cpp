/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "kis_config.h"

#ifdef Q_OS_ANDROID
#include <jni.h>

// MainActivity asks for the resolved prediction state, so the OS predictor
// and the application predictor follow the same rule: the environment
// overrides the setting, and the setting defaults to on.
extern "C" JNIEXPORT jboolean JNICALL
Java_org_krita_android_JNIWrappers_strokePredictionEnabled(JNIEnv *, jclass)
{
    KisConfig cfg(true);
    return cfg.strokePredictionActive() ? JNI_TRUE : JNI_FALSE;
}
#endif
