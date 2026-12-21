/*
 *  SPDX-FileCopyrightText: 2021 Felipe Lema <felipelema@mortemale.org>
 *  SPDX-FileCopyrightText: 2022 Alvin Wong <alvin@alvinhc.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISRECENTDOCUMENTSMODELWRAPPER_H
#define KISRECENTDOCUMENTSMODELWRAPPER_H

#include <QStandardItemModel>

#include "kritaui_export.h"

class QString;
class QIcon;
class QUrl;

/**
 * The name that the recent documents list shows for @p url. An Android
 * content URI ends in an encoded document ID such as
 * primary%3ADocuments%2Fa.kra, so on Android the name is the display name
 * that the document provider reports. When the provider does not answer, for
 * example after the read permission ended, the name is the last part of the
 * decoded document ID.
 */
KRITAUI_EXPORT QString recentDocumentDisplayName(const QUrl &url);

/**
 * This singleton class provides a `QStandardItemModel` representing the
 * recent files list and also supports lazy-loading of the file thumbnail
 * icons. Each recent file entry is represented as a QStandardItem. When
 * `QStandardItem::icon()` is called for the first time, it fetches the icon
 * via `KisRecentFileIconCache`, which triggers loading the file icon in
 * background if it hasn't already been loaded and cached.
 *
 * See also `KisRecentFilesManager`.
 */
class KisRecentDocumentsModelWrapper : public QObject
{
    Q_OBJECT
public:
    static constexpr const int ICON_SIZE_LENGTH = 200;

    static KisRecentDocumentsModelWrapper *instance();

private:
    KisRecentDocumentsModelWrapper();
    ~KisRecentDocumentsModelWrapper();

    /**
     * Update m_filesAndThumbnailsModel and launch worker thread to fetch icons in background
     */
    void setFiles(const QList<QUrl> &urls);

public:
    /**
     * Get underlying model
     *
     * No need for any extra setup. This will hold the provided files
     */
    QStandardItemModel &model();

private:
    QStandardItemModel m_filesAndThumbnailsModel;

private Q_SLOTS:
    void slotFileIconChanged(const QUrl &url, const QIcon &icon);
    void fileAdded(const QUrl &url);
    void fileRemoved(const QUrl &url);
    void listRenewed();

Q_SIGNALS:
    /**
     * Report when the model has been updated with the latest recent file list.
     */
    void sigModelIsUpToDate();
}; // class KisRecentDocumentsModelWrapper

#endif // KISRECENTDOCUMENTSMODELWRAPPER_H
