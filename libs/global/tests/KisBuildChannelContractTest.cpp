/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KConfig>
#include <KConfigGroup>
#include <KSharedConfig>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <KisBuildChannel.h>

/**
 * KisConfig opens the main configuration for every setting it reads, also
 * for every pen event, so openConfig() has to return the file that is already
 * open. The directory is reached through a symbolic link, as on Android.
 */
class KisBuildChannelContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void mainConfigStaysOpenBehindSymbolicLink_data();
    void mainConfigStaysOpenBehindSymbolicLink();

private:
    QScopedPointer<QTemporaryDir> m_directory;
    QByteArray m_configHome;
};

void KisBuildChannelContractTest::init()
{
    m_configHome = qgetenv("XDG_CONFIG_HOME");
    m_directory.reset(new QTemporaryDir);
    QVERIFY(m_directory->isValid());
    QVERIFY(QDir(m_directory->path()).mkdir("real"));
    QVERIFY(QFile::link(m_directory->filePath("real"), m_directory->filePath("link")));
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_directory->filePath("link")));
}

void KisBuildChannelContractTest::cleanup()
{
    KConfig::setMainConfigName(QString());
    qputenv("XDG_CONFIG_HOME", m_configHome);
}

void KisBuildChannelContractTest::mainConfigStaysOpenBehindSymbolicLink_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<bool>("exists");
    QTest::newRow("existing file") << "existingrc" << true;
    QTest::newRow("first start") << "newrc" << false;
}

void KisBuildChannelContractTest::mainConfigStaysOpenBehindSymbolicLink()
{
    QFETCH(QString, fileName);
    QFETCH(bool, exists);

    if (exists) {
        QFile file(QDir(KisBuildChannel::configLocation()).absoluteFilePath(fileName));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("value=1\n");
    }

    KConfig::setMainConfigName(KisBuildChannel::configFile(fileName));
    const KSharedConfigPtr first = KSharedConfig::openConfig();
    QCOMPARE(KSharedConfig::openConfig().data(), first.data());

    first->group(QString()).writeEntry("value", 2);
    QVERIFY(first->sync());
    QCOMPARE(KSharedConfig::openConfig().data(), first.data());
    QCOMPARE(KSharedConfig::openConfig()->group(QString()).readEntry("value", 0), 2);
    QVERIFY(QFile::exists(KisBuildChannel::configFile(fileName)));
}

QTEST_GUILESS_MAIN(KisBuildChannelContractTest)
#include "KisBuildChannelContractTest.moc"
