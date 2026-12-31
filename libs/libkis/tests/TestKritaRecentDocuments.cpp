/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QTest>

#include <KConfigGroup>
#include <KSharedConfig>

#include <Krita.h>

#include <testui.h>

class TestKritaRecentDocuments : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void listsOnlyTheStoredEntries();
};

// Detects Krita.recentDocuments() adding empty strings for File0 and for the
// extra key counted from maxRecentFileItems.
void TestKritaRecentDocuments::listsOnlyTheStoredEntries()
{
    KConfigGroup group = KSharedConfig::openConfig()->group(QStringLiteral("RecentFiles"));
    group.deleteGroup();
    group.writeEntry("maxRecentFileItems", 100);
    group.writePathEntry("File1", QStringLiteral("/tmp/first.kra"));
    group.writeEntry("Name1", QStringLiteral("first.kra"));
    group.writePathEntry("File2", QStringLiteral("/tmp/second.kra"));
    group.writeEntry("Name2", QStringLiteral("second.kra"));

    QCOMPARE(Krita::instance()->recentDocuments(),
             QStringList({QStringLiteral("/tmp/first.kra"), QStringLiteral("/tmp/second.kra")}));
}

KISTEST_MAIN(TestKritaRecentDocuments)

#include "TestKritaRecentDocuments.moc"
