/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISMEDIAENCODERPLATFORM
#define KISMEDIAENCODERPLATFORM

#include <QtGlobal>

/// iPadOS does not let an application start another executable, so the
/// packages for Android and iPadOS leave the FFmpeg executable out. Both
/// encode videos inside the process through KisMediaEncoderWrapper, and their
/// file dialogs grant access to one chosen file or directory at a time.
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
#define KIS_ENCODES_VIDEO_IN_PROCESS
#endif

#endif
