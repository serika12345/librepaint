/*
 *  SPDX-FileCopyrightText: 2015 Boudewijn Rempt <boud@valdyas.org>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef KRITAVERSIONWRAPPER_H
#define KRITAVERSIONWRAPPER_H

#include "kritaversion_export.h"
#include <QString>

namespace KritaVersionWrapper {

    KRITAVERSION_EXPORT QString versionString(bool checkGit = false);
    /// True in the development channel. The package tells the channels
    /// apart, so both run the same program: on macOS and iPadOS the bundle
    /// identifier and on Android the package name has a component that ends
    /// with "dev", and on Linux and Windows
    /// share/librepaint/development-channel exists beside the directory of
    /// the program.
    KRITAVERSION_EXPORT bool isDevelopersBuild();
}

#endif // KRITAVERSIONWRAPPER_H
