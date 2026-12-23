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
 * KritaVersionWrapper::isDevelopersBuild() reads the channel from the
 * package, so both channels run the same program. A release build keeps the settings, data and single-instance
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
/// The name of the per-user directories and of the main configuration file:
/// "librepaint". LibrePaint 1.0.3 used the names of Krita.
KRITAGLOBAL_EXPORT QString applicationName();

/// Brings the configuration files and the data directories of LibrePaint
/// 1.0.3, which used the names of Krita, to the current names. A name that
/// already exists is left as it is, so this runs once.
///
/// On Android and iPadOS the files belong to the application alone and are
/// moved. On the desktop systems the release of 1.0.3 shared them with Krita,
/// so they are copied and stay where Krita reads them.
///
/// Call it at the start of main(), after the application name is set and
/// before anything opens a configuration file.
KRITAGLOBAL_EXPORT void migrateLegacyLocations();

/// True in a development build.
KRITAGLOBAL_EXPORT bool isDevelopment();

/// "release" or "dev".
KRITAGLOBAL_EXPORT QString name();

/// Appended to identity names: empty in a release build, "-dev" otherwise.
KRITAGLOBAL_EXPORT QString identitySuffix();

/// The directory of librepaintrc and the other configuration files.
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
