/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisAppimageThumbnails.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>

namespace
{
/// Raise this when the entry changes, so that refresh() replaces older ones.
const int entryRevision = 1;
const QString revisionKey = QStringLiteral("X-LibrePaint-Revision=");

struct Format {
    const char *type;
    const char *pattern;
    /// The declaration of a type that shared-mime-info lacks. These are the
    /// formats of other applications.
    const char *declaration;
    bool needsSqlite;
};

const Format formats[] = {
    {"application/x-krita", "*.kra", nullptr, false},
    {"image/openraster", "*.ora", nullptr, false},
    {"application/x-procreate", "*.procreate", "librepaint-procreate.xml", false},
    {"image/vnd.clip", "*.clip", "librepaint-clip.xml", true},
};

QStringList readLines(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QStringList();
    }
    return QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
}

/// The value of the first line that starts with \p key
QString valueOf(const QStringList &lines, const QString &key)
{
    for (const QString &line : lines) {
        if (line.startsWith(key)) {
            return line.mid(key.size()).trimmed();
        }
    }
    return QString();
}

bool write(const QString &path, const QByteArray &contents)
{
    if (!QDir().mkpath(QFileInfo(path).path())) {
        return false;
    }
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit();
}

QByteArray resource(const QString &name)
{
    QFile file(QStringLiteral(":/appimage-thumbnails/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool run(const QString &program, const QStringList &arguments)
{
    if (program.isEmpty()) {
        return false;
    }
    QProcess process;
    // The program belongs to the system and must not load the AppImage's libraries.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("LD_LIBRARY_PATH"));
    environment.remove(QStringLiteral("LD_PRELOAD"));
    process.setProcessEnvironment(environment);
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(program, arguments);
    if (!process.waitForFinished(20000)) {
        process.kill();
        process.waitForFinished();
        return false;
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}
}

bool KisAppimageThumbnails::isAppimage()
{
    return !qEnvironmentVariableIsEmpty("APPIMAGE");
}

KisAppimageThumbnails::Locations KisAppimageThumbnails::systemLocations()
{
    Locations locations;
    locations.dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);

    // The AppImage adds its own directories in /nix/store to the search paths.
    auto ofSystem = [](const QStringList &directories) {
        QStringList result;
        for (const QString &directory : directories) {
            if (!directory.startsWith(QLatin1String("/nix/store/"))) {
                result << directory;
            }
        }
        return result;
    };
    locations.dataDirs = ofSystem(QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation));
    locations.dataDirs.removeAll(locations.dataHome);
    locations.configDirs = ofSystem(QStandardPaths::standardLocations(QStandardPaths::GenericConfigLocation));

    const QString python = QStringLiteral("/usr/bin/python3");
    if (QFileInfo(python).isExecutable()) {
        locations.python = python;
    }
    locations.updateMimeDatabase = QStandardPaths::findExecutable(QStringLiteral("update-mime-database"));
    return locations;
}

KisAppimageThumbnails::KisAppimageThumbnails(const Locations &locations)
    : m_locations(locations)
{
}

bool KisAppimageThumbnails::isAvailable() const
{
    return !m_locations.python.isEmpty();
}

bool KisAppimageThumbnails::isRegistered() const
{
    return QFileInfo::exists(entryPath());
}

QStringList KisAppimageThumbnails::offeredTypes() const
{
    return offer().types;
}

KisAppimageThumbnails::Offer KisAppimageThumbnails::offer() const
{
    Offer result;
    if (!isAvailable() || !pythonHas(QStringLiteral("zipfile"))) {
        return result;
    }

    const bool hasSqlite = pythonHas(QStringLiteral("sqlite3, tempfile"));
    const QStringList served = typesWithThumbnailer();
    const QStringList associated = typesWithApplication();

    for (const Format &format : formats) {
        if (format.needsSqlite && !hasSqlite) {
            continue;
        }

        const QString type = QString::fromLatin1(format.type);
        QStringList types = {type};
        bool declare = false;
        if (format.declaration) {
            // Another package can declare the pattern under a name of its own.
            const QStringList known = typesOfPattern(QString::fromLatin1(format.pattern));
            declare = known.isEmpty() || QFileInfo::exists(declarationPath(QString::fromLatin1(format.declaration)));
            types += known;
            types.removeDuplicates();
        }

        bool isFree = !declare || !m_locations.updateMimeDatabase.isEmpty();
        for (const QString &name : std::as_const(types)) {
            if (served.contains(name) || (format.declaration && associated.contains(name))) {
                isFree = false;
            }
        }
        if (!isFree) {
            continue;
        }

        result.types += types;
        if (declare) {
            result.declarations << QString::fromLatin1(format.declaration);
        }
    }
    return result;
}

bool KisAppimageThumbnails::install()
{
    const Offer current = offer();
    if (current.types.isEmpty()) {
        return false;
    }

    for (const QString &name : current.declarations) {
        if (!write(declarationPath(name), resource(name))) {
            return false;
        }
    }
    if (!current.declarations.isEmpty() && !updateMimeDatabase()) {
        remove();
        return false;
    }
    return write(entryPath(), entryContents(current.types).toUtf8());
}

bool KisAppimageThumbnails::remove()
{
    bool success = !isRegistered() || QFile::remove(entryPath());

    bool declarationsChanged = false;
    for (const Format &format : formats) {
        if (!format.declaration) {
            continue;
        }
        const QString path = declarationPath(QString::fromLatin1(format.declaration));
        if (QFileInfo::exists(path)) {
            success &= QFile::remove(path);
            declarationsChanged = true;
        }
    }
    if (declarationsChanged) {
        success &= updateMimeDatabase();
    }
    return success;
}

void KisAppimageThumbnails::refresh()
{
    if (isRegistered() && valueOf(readLines(entryPath()), revisionKey) != QString::number(entryRevision)) {
        install();
    }
}

QString KisAppimageThumbnails::entryPath() const
{
    return m_locations.dataHome + QStringLiteral("/thumbnailers/librepaint-appimage.thumbnailer");
}

QString KisAppimageThumbnails::declarationPath(const QString &name) const
{
    // A name apart from the installed package's, which a user can have as well
    return m_locations.dataHome + QStringLiteral("/mime/packages/appimage-") + name;
}

QString KisAppimageThumbnails::entryContents(const QStringList &types) const
{
    QStringList script;
    const QStringList lines = QString::fromUtf8(resource(QStringLiteral("appimage-thumbnailer.py"))).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (!line.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
            script << line;
        }
    }

    // Both key file readers turn the two characters \n into a line break.
    return QStringLiteral("[Thumbnailer Entry]\nTryExec=") + m_locations.python
        + QStringLiteral("\nExec=") + m_locations.python + QStringLiteral(" -I -c \"")
        + script.join(QStringLiteral("\\n")) + QStringLiteral("\" %i %o\nMimeType=")
        + types.join(QLatin1Char(';')) + QStringLiteral(";\n") + revisionKey + QString::number(entryRevision)
        + QLatin1Char('\n');
}

QStringList KisAppimageThumbnails::searchDirs() const
{
    return QStringList{m_locations.dataHome} + m_locations.dataDirs;
}

QStringList KisAppimageThumbnails::typesOfPattern(const QString &pattern) const
{
    QStringList types;
    for (const QString &directory : searchDirs()) {
        // weight:type:pattern, with optional flags at the end
        for (const QString &line : readLines(directory + QStringLiteral("/mime/globs2"))) {
            const QStringList fields = line.split(QLatin1Char(':'));
            if (!line.startsWith(QLatin1Char('#')) && fields.size() >= 3 && fields.at(2) == pattern) {
                types << fields.at(1);
            }
        }
    }
    types.removeDuplicates();
    return types;
}

QStringList KisAppimageThumbnails::typesWithThumbnailer() const
{
    QStringList types;
    for (const QString &directory : searchDirs()) {
        const QFileInfoList entries = QDir(directory + QStringLiteral("/thumbnailers"))
                                          .entryInfoList({QStringLiteral("*.thumbnailer")}, QDir::Files);
        for (const QFileInfo &entry : entries) {
            if (entry.absoluteFilePath() == QFileInfo(entryPath()).absoluteFilePath()) {
                continue;
            }
            const QStringList lines = readLines(entry.absoluteFilePath());
            const QString program = valueOf(lines, QStringLiteral("TryExec="));
            // File managers skip an entry whose program is gone.
            if (program.isEmpty() || !QStandardPaths::findExecutable(program).isEmpty()) {
                types += valueOf(lines, QStringLiteral("MimeType=")).split(QLatin1Char(';'), Qt::SkipEmptyParts);
            }
        }
    }
    return types;
}

QStringList KisAppimageThumbnails::typesWithApplication() const
{
    QStringList types;
    QStringList associationDirs = m_locations.configDirs;
    for (const QString &directory : searchDirs()) {
        const QString applications = directory + QStringLiteral("/applications");
        associationDirs << applications;
        QDirIterator it(applications, {QStringLiteral("*.desktop")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            types += valueOf(readLines(it.next()), QStringLiteral("MimeType=")).split(QLatin1Char(';'), Qt::SkipEmptyParts);
        }
    }
    for (const QString &directory : std::as_const(associationDirs)) {
        // type=application.desktop;
        for (const QString &line : readLines(directory + QStringLiteral("/mimeapps.list"))) {
            const int separator = line.indexOf(QLatin1Char('='));
            if (separator > 0) {
                types << line.left(separator).trimmed();
            }
        }
    }
    return types;
}

bool KisAppimageThumbnails::pythonHas(const QString &modules) const
{
    return run(m_locations.python, {QStringLiteral("-I"), QStringLiteral("-c"), QStringLiteral("import ") + modules});
}

bool KisAppimageThumbnails::updateMimeDatabase() const
{
    return run(m_locations.updateMimeDatabase, {m_locations.dataHome + QStringLiteral("/mime")});
}
