/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisBuildChannel.h"

#include <QDir>
#include <QStandardPaths>

namespace
{
#ifdef LIBREPAINT_CHANNEL_DEV
const bool development = true;
#else
const bool development = false;
#endif

// Android and iPadOS keep the files of each application identifier apart,
// and the development build has its own identifier there.
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
const bool separateLocations = false;
#else
const bool separateLocations = development;
#endif

QString ensured(const QString &path)
{
    QDir().mkpath(path);
    return path;
}

// The directory that holds the development build's files inside a location
// shared with other applications.
const QLatin1String channelDirectory("librepaint-dev");

QString sharedLocation(QStandardPaths::StandardLocation location)
{
    const QString base = QStandardPaths::writableLocation(location);
    return separateLocations ? ensured(base + QLatin1Char('/') + channelDirectory) : base;
}

// Application locations already end with the application name, so the
// development build gets a sibling directory.
QString applicationLocation(QStandardPaths::StandardLocation location)
{
    const QString base = QStandardPaths::writableLocation(location);
    return separateLocations ? base + QLatin1String("-dev") : base;
}
}

bool KisBuildChannel::isDevelopment()
{
    return development;
}

QString KisBuildChannel::name()
{
    return development ? QStringLiteral("dev") : QStringLiteral("release");
}

QString KisBuildChannel::identitySuffix()
{
    return development ? QStringLiteral("-dev") : QString();
}

QString KisBuildChannel::configLocation()
{
    return sharedLocation(QStandardPaths::GenericConfigLocation);
}

QString KisBuildChannel::genericDataLocation()
{
    return sharedLocation(QStandardPaths::GenericDataLocation);
}

QString KisBuildChannel::appDataLocation()
{
    return applicationLocation(QStandardPaths::AppDataLocation);
}

QString KisBuildChannel::appLocalDataLocation()
{
    return applicationLocation(QStandardPaths::AppLocalDataLocation);
}

QString KisBuildChannel::configFile(const QString &fileName)
{
    return QDir(configLocation()).absoluteFilePath(fileName);
}
