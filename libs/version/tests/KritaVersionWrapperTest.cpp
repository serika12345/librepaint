/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QCoreApplication>
#include <QFileInfo>
#include <QTest>

#include <KritaVersionWrapper.h>
#include <kritagitversion.h>
#include <kritaversion.h>

class KritaVersionWrapperTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void versionStringUsesConfiguredMetadata();
    void developerBuildClassification();
};

void KritaVersionWrapperTest::versionStringUsesConfiguredMetadata()
{
    const QString configuredVersion = QStringLiteral(KRITA_VERSION_STRING);

    QCOMPARE(KritaVersionWrapper::versionString(), configuredVersion);
    QCOMPARE(KritaVersionWrapper::versionString(false), configuredVersion);
#ifdef KRITA_GIT_SHA1_STRING
    QCOMPARE(KritaVersionWrapper::versionString(true),
             QStringLiteral("%1 (git %2)").arg(configuredVersion, QStringLiteral(KRITA_GIT_SHA1_STRING)));
#else
    QCOMPARE(KritaVersionWrapper::versionString(true), configuredVersion);
#endif
}

void KritaVersionWrapperTest::developerBuildClassification()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
    QSKIP("The application identifier of the package tells the channel");
#else
    // The test runs from the build tree, which holds the marker of a
    // development build.
    const bool marker = QFileInfo::exists(QCoreApplication::applicationDirPath()
                                          + QStringLiteral("/../share/librepaint/development-channel"));
    QCOMPARE(KritaVersionWrapper::isDevelopersBuild(), marker);
#endif
}

QTEST_GUILESS_MAIN(KritaVersionWrapperTest)

#include "KritaVersionWrapperTest.moc"
