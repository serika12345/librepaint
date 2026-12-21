/*
 *  SPDX-FileCopyrightText: 2019 Anna Medonosova <anna.medonosova@gmail.com>
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisManualUpdater.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QVersionNumber>

#include <kritaversion.h>
#include <KisUsageLogger.h>

namespace
{
// The newest release that is neither a draft nor a prerelease.
const char latestReleaseUrl[] = "https://api.github.com/repos/serika12345/librepaint/releases/latest";
}

KisManualUpdater::KisManualUpdater()
    // Releases are tagged with the LibrePaint version, which is separate
    // from the version of the Krita code base it derives from.
    : KisManualUpdater(QStringLiteral(LIBREPAINT_VERSION_STRING))
{
}

KisManualUpdater::KisManualUpdater(const QString &currentVersion)
    : m_currentVersion(currentVersion)
    , m_network(new QNetworkAccessManager(this))
{
}

KisManualUpdater::~KisManualUpdater()
{
}

void KisManualUpdater::checkForUpdate()
{
    if (m_reply) {
        return;
    }

    QNetworkRequest request {QUrl(QLatin1String(latestReleaseUrl))};
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LibrePaint"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    m_reply = m_network->get(request);
    connect(m_reply.data(), SIGNAL(finished()), this, SLOT(slotReplyFinished()));
}

void KisManualUpdater::slotReplyFinished()
{
    QNetworkReply *reply = m_reply.data();
    m_reply.clear();
    if (!reply) {
        return;
    }
    reply->deleteLater();

    if (reply->error() != QNetworkReply::NoError) {
        m_updaterStatus.setStatus(UpdaterStatus::StatusID::CHECK_ERROR);
        m_updaterStatus.setUpdaterOutput(reply->errorString());
        KisUsageLogger::log(QString("KisManualUpdater: release check failed: %1").arg(reply->errorString()));
        Q_EMIT sigUpdateCheckStateChange(m_updaterStatus);
        return;
    }

    processReleaseDocument(reply->readAll());
}

void KisManualUpdater::processReleaseDocument(const QByteArray &document)
{
    const QJsonObject release = QJsonDocument::fromJson(document).object();

    // Release tags look like "v1.0.3"; the version starts at the first digit.
    QString availableVersion = release.value(QLatin1String("tag_name")).toString();
    while (!availableVersion.isEmpty() && !availableVersion.at(0).isDigit()) {
        availableVersion.remove(0, 1);
    }
    const QString downloadLink = release.value(QLatin1String("html_url")).toString();

    UpdaterStatus::StatusID status;
    if (availableVersion.isEmpty() || downloadLink.isEmpty()) {
        status = UpdaterStatus::StatusID::CHECK_ERROR;
    } else if (availableVersionIsHigher(m_currentVersion, availableVersion)) {
        status = UpdaterStatus::StatusID::UPDATE_AVAILABLE;
    } else {
        status = UpdaterStatus::StatusID::UPTODATE;
    }

    KisUsageLogger::log(QString("KisManualUpdater: running %1, latest release %2")
                            .arg(m_currentVersion, availableVersion.isEmpty() ? QStringLiteral("unknown") : availableVersion));

    m_updaterStatus.setStatus(status);
    m_updaterStatus.setAvailableVersion(availableVersion);
    m_updaterStatus.setDownloadLink(downloadLink);

    Q_EMIT sigUpdateCheckStateChange(m_updaterStatus);
}

bool KisManualUpdater::availableVersionIsHigher(const QString &currentVersion, const QString &availableVersion)
{
    if (currentVersion.isEmpty() || availableVersion.isEmpty()) {
        return false;
    }

    qsizetype currentSuffixIndex {0};
    qsizetype availableSuffixIndex {0};

    const QVersionNumber currentVersionNumber = QVersionNumber::fromString(currentVersion, &currentSuffixIndex);
    const QVersionNumber availableVersionNumber = QVersionNumber::fromString(availableVersion, &availableSuffixIndex);

    const QString currentSuffix = currentVersion.mid(currentSuffixIndex);
    const QString availableSuffix = availableVersion.mid(availableSuffixIndex);

    if (currentVersionNumber.normalized() == availableVersionNumber.normalized()) {
        // "1.0.3-beta1" is older than the final "1.0.3".
        return !currentSuffix.isEmpty() && availableSuffix.isEmpty();
    }
    return currentVersionNumber.normalized() < availableVersionNumber.normalized();
}
