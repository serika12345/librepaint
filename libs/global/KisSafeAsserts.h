/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_SAFE_ASSERTS_H
#define KIS_SAFE_ASSERTS_H

#include "kritaglobal_export.h"

/// True when the environment variable KRITA_CRASH_ON_SAFE_ASSERTS is set to a
/// number other than 0: a failed safe assertion then ends the process. The
/// tests set it; the application leaves it to the user.
KRITAGLOBAL_EXPORT bool kis_crash_on_safe_asserts();

#endif
