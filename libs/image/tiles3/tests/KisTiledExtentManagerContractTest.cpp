/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "KisTiledExtentManager.h"
#include "kis_tile_data_interface.h"

#include <QTest>

namespace
{

bool recoverableAssertTriggered = false;

} // namespace

void kis_assert_recoverable(const char *, const char *, int)
{
    recoverableAssertTriggered = true;
}

void kis_safe_assert_recoverable(const char *, const char *, int)
{
    recoverableAssertTriggered = true;
}

const qint32 KisTileData::WIDTH = __TILE_DATA_WIDTH;
const qint32 KisTileData::HEIGHT = __TILE_DATA_HEIGHT;

class KisTiledExtentManagerContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void concurrentAddsKeepTheWholeExtent();
    void init();
    void cleanup();

    void initialAndClearExposeEmptyExtent();
    void positiveAndNegativeTilesExpandPixelExtent();
    void duplicateCountsDelayLastRemoval();
    void removingEdgesShrinksExtent();
    void replaceUsesAllUnsortedUniqueBounds();
};

void KisTiledExtentManagerContractTest::init()
{
    recoverableAssertTriggered = false;
}

void KisTiledExtentManagerContractTest::cleanup()
{
    QVERIFY(!recoverableAssertTriggered);
}

void KisTiledExtentManagerContractTest::initialAndClearExposeEmptyExtent()
{
    KisTiledExtentManager manager;
    QVERIFY(manager.extent().isEmpty());

    manager.notifyTileAdded(1, 2);
    QCOMPARE(manager.extent(), QRect(64, 128, 64, 64));

    manager.clear();
    QVERIFY(manager.extent().isEmpty());
}

void KisTiledExtentManagerContractTest::positiveAndNegativeTilesExpandPixelExtent()
{
    KisTiledExtentManager manager;

    manager.notifyTileAdded(2, -1);
    QCOMPARE(manager.extent(), QRect(128, -64, 64, 64));

    manager.notifyTileAdded(-2, 1);
    QCOMPARE(manager.extent(), QRect(-128, -64, 320, 192));
}

void KisTiledExtentManagerContractTest::duplicateCountsDelayLastRemoval()
{
    KisTiledExtentManager manager;

    manager.notifyTileAdded(3, 4);
    manager.notifyTileAdded(3, 4);
    manager.notifyTileRemoved(3, 4);
    QCOMPARE(manager.extent(), QRect(192, 256, 64, 64));

    manager.notifyTileRemoved(3, 4);
    QVERIFY(manager.extent().isEmpty());
}

void KisTiledExtentManagerContractTest::removingEdgesShrinksExtent()
{
    KisTiledExtentManager manager;

    manager.notifyTileAdded(-3, -2);
    manager.notifyTileAdded(0, 0);
    manager.notifyTileAdded(4, 3);
    QCOMPARE(manager.extent(), QRect(-192, -128, 512, 384));

    manager.notifyTileRemoved(-3, -2);
    QCOMPARE(manager.extent(), QRect(0, 0, 320, 256));

    manager.notifyTileRemoved(4, 3);
    QCOMPARE(manager.extent(), QRect(0, 0, 64, 64));
}

void KisTiledExtentManagerContractTest::replaceUsesAllUnsortedUniqueBounds()
{
    KisTiledExtentManager manager;
    manager.notifyTileAdded(20, 20);

    manager.replaceTileStats({QPoint(4, -2), QPoint(-1, 3), QPoint(4, -2), QPoint(0, 1)});
    QCOMPARE(manager.extent(), QRect(-64, -128, 384, 384));

    manager.replaceTileStats({QPoint(1, 2)});
    QCOMPARE(manager.extent(), QRect(64, 128, 64, 64));
}

void KisTiledExtentManagerContractTest::concurrentAddsKeepTheWholeExtent()
{
    // A thread that read the bounds earlier must not overwrite a wider extent
    // written by another thread: painting then loses the area outside it.
    const int threadCount = 8;
    const int rounds = 20000;
    std::vector<std::unique_ptr<KisTiledExtentManager>> managers(rounds);
    for (auto &manager : managers) manager.reset(new KisTiledExtentManager());

    std::vector<std::atomic<int>> arrived(rounds);
    std::vector<std::thread> threads;
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([&, t] {
            for (int round = 0; round < rounds; ++round) {
                ++arrived[round];
                while (arrived[round] < threadCount) std::this_thread::yield();
                managers[round]->notifyTileAdded(t, t);
            }
        });
    }
    for (std::thread &thread : threads) thread.join();

    int wrong = 0;
    for (auto &manager : managers) {
        wrong += manager->extent() != QRect(0, 0, 64 * threadCount, 64 * threadCount);
    }
    QCOMPARE(wrong, 0);
}

QTEST_MAIN(KisTiledExtentManagerContractTest)

#include "KisTiledExtentManagerContractTest.moc"
