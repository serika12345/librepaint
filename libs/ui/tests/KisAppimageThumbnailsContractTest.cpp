/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <utils/KisAppimageThumbnails.h>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

class KisAppimageThumbnailsContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void registersEveryTypeAndRemovesItsFiles();
    void theEntryCopiesTheStoredPreview_data();
    void theEntryCopiesTheStoredPreview();
    void leavesTypesWithAnotherProviderAlone();
    void servesATypeThatAnotherPackageDeclares();
    void ignoresAThumbnailerWhoseProgramIsGone();
    void replacesAnEntryOfAnotherVersion();
    void needsPython();

private:
    void write(const QString &path, const QByteArray &contents);
    QByteArray read(const QString &path);
    QString home(const QString &path) { return m_locations.dataHome + QLatin1Char('/') + path; }
    QString system(const QString &path) { return m_locations.dataDirs.first() + QLatin1Char('/') + path; }

    QScopedPointer<QTemporaryDir> m_dir;
    KisAppimageThumbnails::Locations m_locations;
};

static const QString entry = QStringLiteral("thumbnailers/librepaint-appimage.thumbnailer");
static const QString clipDeclaration = QStringLiteral("mime/packages/appimage-librepaint-clip.xml");

void KisAppimageThumbnailsContractTest::write(const QString &path, const QByteArray &contents)
{
    QVERIFY(QDir().mkpath(QFileInfo(path).path()));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(contents), contents.size());
}

QByteArray KisAppimageThumbnailsContractTest::read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void KisAppimageThumbnailsContractTest::init()
{
    m_dir.reset(new QTemporaryDir);
    QVERIFY(m_dir->isValid());
    m_locations.dataHome = m_dir->filePath("home");
    m_locations.dataDirs = QStringList{m_dir->filePath("system")};
    m_locations.configDirs = QStringList{m_dir->filePath("config")};
    m_locations.python = QStringLiteral(PYTHON_EXECUTABLE);
    // Writes down the types as update-mime-database does with the real files.
    m_locations.updateMimeDatabase = m_dir->filePath("update-mime-database");
    write(m_locations.updateMimeDatabase,
          "#!/bin/sh\n"
          ": > \"$1/globs2\"\n"
          "for f in \"$1\"/packages/*.xml; do\n"
          "  case \"$f\" in\n"
          "    *clip.xml) echo '50:image/vnd.clip:*.clip' >> \"$1/globs2\";;\n"
          "    *procreate.xml) echo '50:application/x-procreate:*.procreate' >> \"$1/globs2\";;\n"
          "  esac\n"
          "done\n");
    QVERIFY(QFile::setPermissions(m_locations.updateMimeDatabase, QFile::ReadOwner | QFile::ExeOwner));
}

void KisAppimageThumbnailsContractTest::registersEveryTypeAndRemovesItsFiles()
{
    write(home("thumbnailers/other.thumbnailer"), "[Thumbnailer Entry]\nMimeType=video/mp4;\n");

    KisAppimageThumbnails thumbnails(m_locations);
    QVERIFY(!thumbnails.isRegistered());
    QVERIFY(thumbnails.install());
    QVERIFY(thumbnails.isRegistered());
    QVERIFY(read(home(entry)).contains(
        "\nMimeType=application/x-krita;image/openraster;application/x-procreate;image/vnd.clip;\n"));
    QVERIFY(QFile::exists(home(clipDeclaration)));

    // What this class wrote does not count as another provider.
    const QByteArray first = read(home(entry));
    QVERIFY(thumbnails.install());
    QCOMPARE(read(home(entry)), first);

    QVERIFY(thumbnails.remove());
    QVERIFY(!thumbnails.isRegistered());
    QVERIFY(QDir(home("mime/packages")).isEmpty());
    QVERIFY(read(home("mime/globs2")).isEmpty());
    QVERIFY(QFile::exists(home("thumbnailers/other.thumbnailer")));
}

void KisAppimageThumbnailsContractTest::theEntryCopiesTheStoredPreview_data()
{
    QTest::addColumn<QString>("sample");
    QTest::addColumn<QSize>("size");

    QTest::newRow("kra") << QStringLiteral(KRA_SAMPLE) << QSize(256, 180);
    QTest::newRow("clip") << QStringLiteral(CLIP_SAMPLE) << QSize(1600, 1200);
}

void KisAppimageThumbnailsContractTest::theEntryCopiesTheStoredPreview()
{
    QFETCH(QString, sample);
    QFETCH(QSize, size);

    KisAppimageThumbnails thumbnails(m_locations);
    QVERIFY(thumbnails.install());

    QString command;
    for (const QByteArray &line : read(home(entry)).split('\n')) {
        if (line.startsWith("Exec=")) {
            command = QString::fromUtf8(line.mid(5));
        }
    }
    // GNOME splits by the rules of the shell, KDE by those of QProcess.
    QVERIFY(!command.contains(QLatin1Char('$')) && !command.contains(QLatin1Char('`')));
    QCOMPARE(command.count(QLatin1Char('"')), 2);
    QCOMPARE(command.count(QLatin1Char('%')), 2);
    command.replace(QLatin1String("\\n"), QLatin1String("\n"));
    QVERIFY(!command.contains(QLatin1Char('\\')));

    const QString input = m_dir->filePath("a file with spaces");
    const QString output = m_dir->filePath("output.png");
    QVERIFY(QFile::copy(sample, input));
    QStringList arguments = QProcess::splitCommand(command);
    arguments.replace(arguments.size() - 2, input);
    arguments.replace(arguments.size() - 1, output);
    QCOMPARE(QProcess::execute(arguments.takeFirst(), arguments), 0);
    QCOMPARE(QImage(output).size(), size);
}

void KisAppimageThumbnailsContractTest::leavesTypesWithAnotherProviderAlone()
{
    const QStringList own = {"application/x-krita", "image/openraster"};
    KisAppimageThumbnails thumbnails(m_locations);

    write(system("thumbnailers/other.thumbnailer"), "[Thumbnailer Entry]\nMimeType=image/openraster;image/vnd.clip;\n");
    QCOMPARE(thumbnails.offeredTypes(), QStringList({"application/x-krita", "application/x-procreate"}));

    QVERIFY(QFile::remove(system("thumbnailers/other.thumbnailer")));
    write(system("applications/vendor/viewer.desktop"), "[Desktop Entry]\nMimeType=application/x-procreate;application/x-krita;\n");
    write(m_dir->filePath("config/mimeapps.list"), "[Default Applications]\nimage/vnd.clip=studio.desktop\n");
    QCOMPARE(thumbnails.offeredTypes(), own);

    QVERIFY(thumbnails.install());
    QVERIFY(!QFile::exists(home("mime")));
}

void KisAppimageThumbnailsContractTest::servesATypeThatAnotherPackageDeclares()
{
    write(system("mime/globs2"), "# comment\n50:application/x-clip-studio:*.clip\n");

    KisAppimageThumbnails thumbnails(m_locations);
    QVERIFY(thumbnails.offeredTypes().contains("application/x-clip-studio"));
    QVERIFY(thumbnails.install());
    QVERIFY(!QFile::exists(home(clipDeclaration)));

    write(system("applications/studio.desktop"), "[Desktop Entry]\nMimeType=application/x-clip-studio;\n");
    QVERIFY(!thumbnails.offeredTypes().contains("image/vnd.clip"));
}

void KisAppimageThumbnailsContractTest::ignoresAThumbnailerWhoseProgramIsGone()
{
    write(system("thumbnailers/gone.thumbnailer"),
          "[Thumbnailer Entry]\nTryExec=/nonexistent/thumbnailer\nMimeType=application/x-krita;\n");
    QVERIFY(KisAppimageThumbnails(m_locations).offeredTypes().contains("application/x-krita"));
}

void KisAppimageThumbnailsContractTest::replacesAnEntryOfAnotherVersion()
{
    KisAppimageThumbnails thumbnails(m_locations);
    thumbnails.refresh();
    QVERIFY(!thumbnails.isRegistered());

    write(home(entry), "[Thumbnailer Entry]\nX-LibrePaint-Revision=0\n");
    thumbnails.refresh();
    QVERIFY(read(home(entry)).contains("Exec="));
}

void KisAppimageThumbnailsContractTest::needsPython()
{
    m_locations.python.clear();
    KisAppimageThumbnails thumbnails(m_locations);
    QVERIFY(!thumbnails.isAvailable());
    QVERIFY(!thumbnails.install());
    QVERIFY(!thumbnails.isRegistered());
}

QTEST_GUILESS_MAIN(KisAppimageThumbnailsContractTest)

#include "KisAppimageThumbnailsContractTest.moc"
