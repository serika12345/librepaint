/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisBuildChannel.h"

#include <KritaVersionWrapper.h>

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <utility>

namespace
{
bool development()
{
    return KritaVersionWrapper::isDevelopersBuild();
}

// Android and iPadOS keep the files of each application identifier apart,
// and the development build has its own identifier there.
bool separateLocations()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#else
    return development();
#endif
}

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
    return separateLocations() ? ensured(base + QLatin1Char('/') + channelDirectory) : base;
}

// Application locations already end with the application name, so the
// development build gets a sibling directory.
QString applicationLocation(QStandardPaths::StandardLocation location)
{
    const QString base = QStandardPaths::writableLocation(location);
    return separateLocations() ? base + QLatin1String("-dev") : base;
}

const QLatin1String currentName("librepaint");
const QLatin1String legacyName("krita");

// The configuration files of 1.0.3 and their current names.
const char *const renamedConfigFiles[][2] = {
    {"kritarc", "librepaintrc"},
    {"kritadisplayrc", "librepaintdisplayrc"},
    {"kritashortcutsrc", "librepaintshortcutsrc"},
    {"kritapykritarc", "librepaintpykritarc"},
};

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
const bool moveLegacyFiles = true;
#else
const bool moveLegacyFiles = false;
#endif

// The directory of 1.0.3 for a directory that ends with the application
// name, or an empty string. Android names no directory after the
// application.
QString legacyDirectory(const QString &path)
{
    const QFileInfo info(path);
    const QString suffix = separateLocations() ? QStringLiteral("-dev") : QString();
    if (info.fileName() != currentName + suffix) {
        return QString();
    }
    return info.dir().filePath(legacyName + suffix);
}

bool copyDirectory(const QString &from, const QString &to)
{
    QDirIterator it(from, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    const QDir source(from);
    if (!QDir().mkpath(to)) {
        return false;
    }
    while (it.hasNext()) {
        it.next();
        const QFileInfo entry = it.fileInfo();
        const QString target = QDir(to).filePath(source.relativeFilePath(entry.filePath()));
        if (entry.isDir() && !entry.isSymLink()) {
            if (!QDir().mkpath(target)) {
                return false;
            }
        } else if (!QFile::copy(entry.filePath(), target)) {
            return false;
        }
    }
    return true;
}

bool transferDirectory(const QString &from, const QString &to)
{
    if (from.isEmpty() || !QFileInfo(from).isDir() || QFileInfo::exists(to)) {
        return false;
    }
    if (moveLegacyFiles) {
        return QDir().rename(from, to);
    }
    // A copy that stops halfway must not look finished at the next start.
    const QString partial = to + QStringLiteral(".partial");
    QDir(partial).removeRecursively();
    if (!copyDirectory(from, partial) || !QDir().rename(partial, to)) {
        QDir(partial).removeRecursively();
        return false;
    }
    return true;
}

bool transferFile(const QString &from, const QString &to)
{
    if (!QFileInfo(from).isFile() || QFileInfo::exists(to)) {
        return false;
    }
    return moveLegacyFiles ? QFile::rename(from, to) : QFile::copy(from, to);
}

// The main configuration names the resource directory when the user chose
// one. A setting that names the old default directory follows the copy.
void replaceResourceDirectory(const QString &configFile, const QString &from, const QString &to)
{
    QFile file(configFile);
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    QStringList result;
    bool changed = false;
    for (const QString &line : lines) {
        const QLatin1String key("ResourceDirectory=");
        if (line.startsWith(key)) {
            QString value = line.mid(key.size());
            const bool slash = value.endsWith(QLatin1Char('/'));
            if (slash) {
                value.chop(1);
            }
            if (QDir::cleanPath(value) == QDir::cleanPath(from)) {
                result << key + to + (slash ? QStringLiteral("/") : QString());
                changed = true;
                continue;
            }
        }
        result << line;
    }
    if (changed && file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(result.join(QLatin1Char('\n')).toUtf8());
    }
}
}

QString KisBuildChannel::applicationName()
{
    return currentName;
}

void KisBuildChannel::migrateLegacyLocations()
{
    const QDir config(configLocation());
    for (const auto &names : renamedConfigFiles) {
        if (transferFile(config.filePath(QLatin1String(names[0])), config.filePath(QLatin1String(names[1])))) {
            qInfo() << "Brought" << names[0] << "of LibrePaint 1.0.3 to" << config.filePath(QLatin1String(names[1]));
        }
    }

    const QString data = appDataLocation();
    const QString legacyData = legacyDirectory(data);
    if (transferDirectory(legacyData, data)) {
        qInfo() << "Brought the data directory" << legacyData << "of LibrePaint 1.0.3 to" << data;
        replaceResourceDirectory(config.filePath(QStringLiteral("librepaintrc")), legacyData, data);
    }

    const QString localData = appLocalDataLocation();
    if (localData != data) {
        const QString legacyLocalData = legacyDirectory(localData);
        if (transferDirectory(legacyLocalData, localData)) {
            qInfo() << "Brought the local data directory" << legacyLocalData << "of LibrePaint 1.0.3 to" << localData;
        }
    }
    // The recovery directories of the documents. Their files are found by the
    // names of both versions.
#if defined(Q_OS_ANDROID)
    const QDir recoveryParent(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    transferDirectory(recoveryParent.filePath(QStringLiteral("krita-backup")),
                      recoveryParent.filePath(QStringLiteral("librepaint-backup")));
#elif defined(Q_OS_IOS)
    const QDir recoveryParent(appLocalDataLocation());
    transferDirectory(recoveryParent.filePath(QStringLiteral("krita-autosave")),
                      recoveryParent.filePath(QStringLiteral("librepaint-autosave")));
#endif
}

bool KisBuildChannel::isDevelopment()
{
    return development();
}

QString KisBuildChannel::name()
{
    return development() ? QStringLiteral("dev") : QStringLiteral("release");
}

QString KisBuildChannel::identitySuffix()
{
    return development() ? QStringLiteral("-dev") : QString();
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

QStringList KisBuildChannel::locateAll(QStandardPaths::StandardLocation location,
                                       const QString &fileName,
                                       QStandardPaths::LocateOptions options)
{
    if (!separateLocations()) {
        return QStandardPaths::locateAll(location, fileName, options);
    }

    QStringList directories = QStandardPaths::standardLocations(location);
    switch (location) {
    case QStandardPaths::AppDataLocation:
    case QStandardPaths::AppLocalDataLocation:
        directories.removeAll(QStandardPaths::writableLocation(location));
        directories.prepend(applicationLocation(location));
        break;
    case QStandardPaths::GenericDataLocation:
    case QStandardPaths::GenericConfigLocation:
        directories.prepend(sharedLocation(location));
        break;
    default:
        break;
    }

    QStringList result;
    for (const QString &directory : std::as_const(directories)) {
        const QString path = directory + QLatin1Char('/') + fileName;
        const QFileInfo info(path);
        if (options & QStandardPaths::LocateDirectory ? info.isDir() : info.isFile()) {
            result << path;
        }
    }
    return result;
}

QString KisBuildChannel::locate(QStandardPaths::StandardLocation location,
                                const QString &fileName,
                                QStandardPaths::LocateOptions options)
{
    return locateAll(location, fileName, options).value(0);
}

QString KisBuildChannel::configFile(const QString &fileName)
{
    // KConfig stores the canonical path of an existing file as its name, and
    // KSharedConfig finds an open configuration by comparing that name with
    // the requested one. A path through a symbolic link never matches, so
    // every KisConfig would parse the whole file again. An Android process
    // sees /data/user/0 as a link to /data/data.
    const QFileInfo file(QDir(configLocation()), fileName);
    const QString canonicalFile = file.canonicalFilePath();
    if (!canonicalFile.isEmpty()) {
        return canonicalFile;
    }
    const QString canonicalDirectory = QFileInfo(file.absolutePath()).canonicalFilePath();
    return canonicalDirectory.isEmpty() ? file.absoluteFilePath()
                                        : QDir(canonicalDirectory).absoluteFilePath(file.fileName());
}
