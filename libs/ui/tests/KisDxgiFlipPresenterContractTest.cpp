/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QStringList>
#include <QTest>

#include "opengl/KisDxgiFlipPresenter.h"

namespace
{

class FakeBackend : public KisDxgiFlipBackend
{
public:
    QSize frameSize() const override { return size; }

    bool resize(QSize newSize) override
    {
        calls << QStringLiteral("resize");
        resizedTo = newSize;
        if (!resizeSucceeds) {
            return false;
        }
        size = newSize;
        return true;
    }

    bool waitReady() override
    {
        calls << QStringLiteral("wait");
        return ready;
    }

    bool lock() override
    {
        calls << QStringLiteral("lock");
        return lockSucceeds;
    }

    GLuint framebuffer() const override { return framebufferName; }

    void flush() override { calls << QStringLiteral("flush"); }

    bool unlock() override
    {
        calls << QStringLiteral("unlock");
        return unlockSucceeds;
    }

    bool present() override
    {
        calls << QStringLiteral("present");
        return presentSucceeds;
    }

    void release() override
    {
        calls << QStringLiteral("release");
        ++releases;
    }

    QSize size = QSize(800, 600);
    QSize resizedTo;
    bool ready = true;
    bool lockSucceeds = true;
    bool unlockSucceeds = true;
    bool presentSucceeds = true;
    bool resizeSucceeds = true;
    GLuint framebufferName = 42;
    int releases = 0;
    QStringList calls;
};

const QSize firstFrameSize(800, 600);
const QSize resizedFrameSize(640, 480);

} // namespace

class KisDxgiFlipPresenterContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void drawsIntoTheFlipTargetWhenReady();
    void skipsTheFrameWhenTheWaitableObjectIsNotReady();
    void resizesTheFrameTargetBeforeTheFrame();
    void fallsBackWhenLockFails();
    void fallsBackWhenUnlockFails();
    void fallsBackWhenPresentFails();
    void fallsBackWhenResizeFails();
};

void KisDxgiFlipPresenterContractTest::drawsIntoTheFlipTargetWhenReady()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    QCOMPARE(presenter.targetFramebuffer(), GLuint(42));
    QVERIFY(presenter.isFrameLocked());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("resize"),
                                         QStringLiteral("wait"),
                                         QStringLiteral("lock")}));

    presenter.endFrame();
    QVERIFY(!presenter.isFrameLocked());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("resize"),
                                          QStringLiteral("wait"),
                                          QStringLiteral("lock"),
                                          QStringLiteral("flush"),
                                          QStringLiteral("unlock"),
                                          QStringLiteral("present")}));
    QCOMPARE(backend->releases, 0);
}

void KisDxgiFlipPresenterContractTest::skipsTheFrameWhenTheWaitableObjectIsNotReady()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    backend->ready = false;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Skip);
    QVERIFY(!presenter.isFrameLocked());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("resize"),
                                          QStringLiteral("wait")}));

    // The skip leaves the presenter active: the next frame uses the target.
    backend->ready = true;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    presenter.endFrame();
    QCOMPARE(backend->calls, QStringList({QStringLiteral("resize"),
                                          QStringLiteral("wait"),
                                          QStringLiteral("wait"),
                                          QStringLiteral("lock"),
                                          QStringLiteral("flush"),
                                          QStringLiteral("unlock"),
                                          QStringLiteral("present")}));
}

void KisDxgiFlipPresenterContractTest::resizesTheFrameTargetBeforeTheFrame()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};
    QCOMPARE(backend->size, firstFrameSize);

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    QCOMPARE(backend->resizedTo, firstFrameSize);
    presenter.endFrame();

    backend->calls.clear();
    backend->size = resizedFrameSize;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    QCOMPARE(backend->resizedTo, resizedFrameSize);
    QCOMPARE(backend->calls, QStringList({QStringLiteral("resize"),
                                          QStringLiteral("wait"),
                                          QStringLiteral("lock")}));
}

void KisDxgiFlipPresenterContractTest::fallsBackWhenLockFails()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    backend->lockSucceeds = false;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
    QCOMPARE(backend->releases, 1);

    // The failure lasts for the session: no second release, no retry.
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
    QCOMPARE(backend->releases, 1);
}

void KisDxgiFlipPresenterContractTest::fallsBackWhenUnlockFails()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    backend->unlockSucceeds = false;
    presenter.endFrame();
    QCOMPARE(backend->releases, 1);

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
    QCOMPARE(backend->releases, 1);
}

void KisDxgiFlipPresenterContractTest::fallsBackWhenPresentFails()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    backend->presentSucceeds = false;
    presenter.endFrame();
    QCOMPARE(backend->releases, 1);

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
}

void KisDxgiFlipPresenterContractTest::fallsBackWhenResizeFails()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    backend->resizeSucceeds = false;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
    QCOMPARE(backend->releases, 1);
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
}

QTEST_GUILESS_MAIN(KisDxgiFlipPresenterContractTest)

#include "KisDxgiFlipPresenterContractTest.moc"
