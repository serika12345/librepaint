/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KConfig>
#include <KConfigGroup>
#include <KSharedConfig>
#include <QDir>
#include <QCoreApplication>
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
    void searchesTheDirectoryItWrites();
    void bringsTheFilesOfTheKritaNames();

private:
    QScopedPointer<QTemporaryDir> m_directory;
    QByteArray m_configHome;
    QByteArray m_dataHome;
};

void KisBuildChannelContractTest::init()
{
    m_configHome = qgetenv("XDG_CONFIG_HOME");
    m_dataHome = qgetenv("XDG_DATA_HOME");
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
    qputenv("XDG_DATA_HOME", m_dataHome);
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

/**
 * A Python plugin is installed below appDataLocation(). The build has to find
 * it there, and a development build leaves out the release build's plugins.
 */
void KisBuildChannelContractTest::searchesTheDirectoryItWrites()
{
    qputenv("XDG_DATA_HOME", QFile::encodeName(m_directory->filePath("real")));

    const auto location = QStandardPaths::AppDataLocation;
    const QString name = QStringLiteral("pykrita/plugin.desktop");
    const QString own = KisBuildChannel::appDataLocation();
    const QString release = QStandardPaths::writableLocation(location);
    for (const QString &directory : {own, release}) {
        QVERIFY(QDir().mkpath(directory + "/pykrita"));
        QFile file(directory + '/' + name);
        QVERIFY(file.open(QIODevice::WriteOnly));
    }

    QCOMPARE(KisBuildChannel::locateAll(location, name), QStringList{own + '/' + name});
    QCOMPARE(KisBuildChannel::locate(location, name), own + '/' + name);
    QCOMPARE(KisBuildChannel::locateAll(location, "pykrita", QStandardPaths::LocateDirectory),
             QStringList{own + "/pykrita"});
    QVERIFY(KisBuildChannel::locateAll(location, "pykrita").isEmpty());
    QVERIFY(KisBuildChannel::locate(location, "absent").isEmpty());

    // Other applications install generic files in the shared directory.
    const auto generic = QStandardPaths::GenericDataLocation;
    const QString shared = QStandardPaths::writableLocation(generic) + "/shared.icc";
    QFile file(shared);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(KisBuildChannel::locate(generic, "shared.icc"), shared);
}

namespace
{
bool writeFile(const QString &path, const QByteArray &contents)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
}

/**
 * LibrePaint 1.0.3 kept its settings in kritarc and its resources in the
 * krita directory, which Krita reads as well. The first start of a later
 * version copies them to the LibrePaint names and leaves Krita's files as
 * they are; a later start keeps what the new version wrote.
 */
void KisBuildChannelContractTest::bringsTheFilesOfTheKritaNames()
{
    qputenv("XDG_DATA_HOME", QFile::encodeName(m_directory->filePath("real/data")));
    const QString previousName = QCoreApplication::applicationName();
    QCoreApplication::setApplicationName(KisBuildChannel::applicationName());

    const QString data = KisBuildChannel::appDataLocation();
    const QString legacyData = QFileInfo(data).dir().filePath(
        QStringLiteral("krita") + KisBuildChannel::identitySuffix());
    const QDir config(KisBuildChannel::configLocation());
    QVERIFY(writeFile(config.filePath("kritarc"),
                      "ResourceDirectory=" + legacyData.toUtf8() + "\nLastPreset=b) Basic-5\n"));
    QVERIFY(writeFile(config.filePath("kritadisplayrc"), "OpenGLRenderer=auto\n"));
    QVERIFY(writeFile(legacyData + "/brushes/own.gbr", "brush"));

    KisBuildChannel::migrateLegacyLocations();

    QCOMPARE(readFile(config.filePath("librepaintrc")),
             "ResourceDirectory=" + data.toUtf8() + "\nLastPreset=b) Basic-5\n");
    QCOMPARE(readFile(config.filePath("librepaintdisplayrc")), QByteArray("OpenGLRenderer=auto\n"));
    QCOMPARE(readFile(data + "/brushes/own.gbr"), QByteArray("brush"));
    QVERIFY(!QFileInfo::exists(data + ".partial"));
    // Krita still finds its own files.
    QVERIFY(QFile::exists(config.filePath("kritarc")));
    QCOMPARE(readFile(legacyData + "/brushes/own.gbr"), QByteArray("brush"));

    QVERIFY(writeFile(config.filePath("librepaintdisplayrc"), "OpenGLRenderer=none\n"));
    QVERIFY(writeFile(legacyData + "/brushes/later.gbr", "later"));
    KisBuildChannel::migrateLegacyLocations();
    QCOMPARE(readFile(config.filePath("librepaintdisplayrc")), QByteArray("OpenGLRenderer=none\n"));
    QVERIFY(!QFile::exists(data + "/brushes/later.gbr"));

    QCoreApplication::setApplicationName(previousName);
}

QTEST_GUILESS_MAIN(KisBuildChannelContractTest)
#include "KisBuildChannelContractTest.moc"
