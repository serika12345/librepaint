/*
 *  SPDX-FileCopyrightText: 2019 Anna Medonosova <anna.medonosova@gmail.com>
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISMANUALUPDATER_H
#define KISMANUALUPDATER_H

#include <QByteArray>
#include <QPointer>
#include <QString>

#include "KisUpdaterBase.h"
#include "kritaui_export.h"

class QNetworkAccessManager;
class QNetworkReply;

/**
 * Checks the latest LibrePaint release published on GitHub and reports
 * whether it is newer than the running version. It only notifies: the
 * user downloads the new version from the release page.
 */
class KRITAUI_EXPORT KisManualUpdater : public KisUpdaterBase
{
    Q_OBJECT

public:
    KisManualUpdater();
    /// Constructor for tests: compares against @p currentVersion.
    explicit KisManualUpdater(const QString &currentVersion);
    ~KisManualUpdater() override;

    void checkForUpdate() override;

    /// The manual updater can only check for available versions.
    inline bool hasUpdateCapability() override { return false; }
    inline void doUpdate() override { return; }

    /// Reads the JSON document of the "latest release" endpoint and emits
    /// sigUpdateCheckStateChange with the result.
    void processReleaseDocument(const QByteArray &document);

    static bool availableVersionIsHigher(const QString &currentVersion, const QString &availableVersion);

private Q_SLOTS:
    void slotReplyFinished();

private:
    QString m_currentVersion;
    QNetworkAccessManager *m_network {nullptr};
    QPointer<QNetworkReply> m_reply;
};

#endif // KISMANUALUPDATER_H
