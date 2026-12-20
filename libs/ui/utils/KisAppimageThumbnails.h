/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_APPIMAGE_THUMBNAILS_H
#define KIS_APPIMAGE_THUMBNAILS_H

#include <QList>
#include <QString>
#include <QStringList>

#include "kritaui_export.h"

/**
 * Registers thumbnails of LibrePaint documents with the file managers for a
 * user who runs the AppImage.
 *
 * An installed package brings krita/thumbnailer/librepaint.thumbnailer and its
 * program. An AppImage installs nothing, so this class writes an entry into
 * the user's data directory that reads the stored preview with the system's
 * Python. The entry works without the AppImage and stays until remove().
 *
 * A type that already has a thumbnailer is left alone. The types of other
 * applications (.procreate and .clip) are also left alone when an application
 * is associated with them.
 */
class KRITAUI_EXPORT KisAppimageThumbnails
{
public:
    struct Locations {
        /// The user's data directory, where the entry goes
        QString dataHome;
        /// The data directories of the system, without those of the AppImage
        QStringList dataDirs;
        /// The directories that can hold a mimeapps.list
        QStringList configDirs;
        /// The only Python that the sandbox of the GNOME thumbnailer shows
        QString python;
        QString updateMimeDatabase;
    };

    static bool isAppimage();
    static Locations systemLocations();

    explicit KisAppimageThumbnails(const Locations &locations = systemLocations());

    /// The system has what the entry needs to run
    bool isAvailable() const;
    bool isRegistered() const;

    /// The types that an entry written now would serve
    QStringList offeredTypes() const;

    /// Writes the entry. False if no type is left to serve or writing failed.
    bool install();

    /// Removes the files that install() wrote.
    bool remove();

    /// Writes the entry again if another version of LibrePaint wrote it.
    void refresh();

private:
    struct Offer {
        QStringList types;
        /// Resource names of the type declarations that the system lacks
        QStringList declarations;
    };

    Offer offer() const;
    QString entryPath() const;
    QString declarationPath(const QString &name) const;
    QString entryContents(const QStringList &types) const;
    QStringList searchDirs() const;
    QStringList typesOfPattern(const QString &pattern) const;
    QStringList typesWithThumbnailer() const;
    QStringList typesWithApplication() const;
    bool pythonHas(const QString &modules) const;
    bool updateMimeDatabase() const;

    Locations m_locations;
};

#endif
