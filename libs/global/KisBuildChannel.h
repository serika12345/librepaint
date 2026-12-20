/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_BUILD_CHANNEL_H
#define KIS_BUILD_CHANNEL_H

#include "kritaglobal_export.h"

#include <QStandardPaths>
#include <QString>
#include <QStringList>

/**
 * The build channel separates a development build from a release build that
 * is installed for the same user, so both can run side by side.
 *
 * The CMake setting LIBREPAINT_CHANNEL chooses the channel: "release" or
 * "dev". A release build keeps the settings, data and single-instance
 * identity of the published application. A development build keeps its own:
 * every location below gets a channel directory, and the names used to find a
 * running instance get a channel suffix.
 *
 * Code that stores per-user files asks these functions for the directory
 * instead of asking QStandardPaths for a writable location. Code that reads
 * them searches with locate() and locateAll() below, so that a development
 * build finds its own files and leaves out those of the release build.
 */
namespace KisBuildChannel
{
/// True in a development build.
KRITAGLOBAL_EXPORT bool isDevelopment();

/// "release" or "dev".
KRITAGLOBAL_EXPORT QString name();

/// Appended to identity names: empty in a release build, "-dev" otherwise.
KRITAGLOBAL_EXPORT QString identitySuffix();

/// The directory of kritarc and the other configuration files.
KRITAGLOBAL_EXPORT QString configLocation();

/// The directory of logs and other files shared between tools.
KRITAGLOBAL_EXPORT QString genericDataLocation();

/// The writable resource and application data directory.
KRITAGLOBAL_EXPORT QString appDataLocation();

/// The writable local application data directory (swap, autosave).
KRITAGLOBAL_EXPORT QString appLocalDataLocation();

/// QStandardPaths::locateAll() for AppDataLocation, AppLocalDataLocation and
/// the generic locations, with the directory of the channel in place of the
/// release build's. A generic location keeps its shared directory as well,
/// because other applications install files there.
KRITAGLOBAL_EXPORT QStringList locateAll(QStandardPaths::StandardLocation location,
                                         const QString &fileName,
                                         QStandardPaths::LocateOptions options = QStandardPaths::LocateFile);

/// The first result of locateAll(), or an empty string.
KRITAGLOBAL_EXPORT QString locate(QStandardPaths::StandardLocation location,
                                  const QString &fileName,
                                  QStandardPaths::LocateOptions options = QStandardPaths::LocateFile);

/// The canonical absolute path of a configuration file with the given name.
/// KSharedConfig shares an open file only when it is asked for by this path.
KRITAGLOBAL_EXPORT QString configFile(const QString &fileName);
}

#endif // KIS_BUILD_CHANNEL_H
