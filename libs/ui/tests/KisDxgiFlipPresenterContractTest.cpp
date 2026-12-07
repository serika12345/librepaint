/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QByteArray>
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

    bool beginGpuQuery() override
    {
        calls << QStringLiteral("beginGpuQuery");
        return gpuQueryStarts;
    }

    bool gpuQueryDone() override { return gpuQueryComplete; }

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
    bool gpuQueryComplete = false;
    bool gpuQueryStarts = true;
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
    void locksTheFrameBeforeTheIssue();
    void resizesAPreparedFrameBeforeDrawing();
    void skipsTheFrameWhenTheWaitableObjectIsNotReady();
    void resizesTheFrameTargetBeforeTheFrame();
    void fallsBackWhenLockFails();
    void fallsBackWhenUnlockFails();
    void fallsBackWhenPresentFails();
    void fallsBackWhenResizeFails();
    void reportsTheGpuCompletionOfThePresentedFrame();
    void selectsTheDxgiFlipPathOnlyWhenTheSwitchAsksForIt();
};

void KisDxgiFlipPresenterContractTest::drawsIntoTheFlipTargetWhenReady()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    // The backend created the swap chain at this size, so the first frame
    // does not resize it.
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    QCOMPARE(presenter.targetFramebuffer(), GLuint(42));
    QVERIFY(presenter.isFrameLocked());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("wait"),
                                          QStringLiteral("lock")}));

    presenter.endFrame();
    QVERIFY(!presenter.isFrameLocked());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("wait"),
                                          QStringLiteral("lock"),
                                          QStringLiteral("unlock"),
                                          QStringLiteral("present")}));
    QCOMPARE(backend->releases, 0);
    QVERIFY(!presenter.hasFailed());
}

void KisDxgiFlipPresenterContractTest::locksTheFrameBeforeTheIssue()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    // The pacer prepares the target before the issue: the waitable check and
    // the lock happen here, not in beginFrame().
    presenter.prepareFrame();
    QVERIFY(presenter.isFrameLocked());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("wait"),
                                          QStringLiteral("lock")}));

    backend->calls.clear();
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    QVERIFY(backend->calls.isEmpty());

    presenter.endFrame();
    QCOMPARE(backend->calls, QStringList({QStringLiteral("unlock"),
                                          QStringLiteral("present")}));
}

void KisDxgiFlipPresenterContractTest::resizesAPreparedFrameBeforeDrawing()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    presenter.prepareFrame();
    QVERIFY(presenter.isFrameLocked());

    // The window changed size while the early lock was held. The lock is
    // released, the buffers are resized and the frame locks again.
    backend->calls.clear();
    backend->size = resizedFrameSize;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    QCOMPARE(backend->calls, QStringList({QStringLiteral("unlock"),
                                          QStringLiteral("resize"),
                                          QStringLiteral("wait"),
                                          QStringLiteral("lock")}));
    QCOMPARE(backend->resizedTo, resizedFrameSize);
    presenter.endFrame();
}

void KisDxgiFlipPresenterContractTest::skipsTheFrameWhenTheWaitableObjectIsNotReady()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    backend->ready = false;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Skip);
    QVERIFY(!presenter.isFrameLocked());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("wait")}));

    // The skip leaves the presenter active: the next frame uses the target.
    backend->ready = true;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    presenter.endFrame();
    QCOMPARE(backend->calls, QStringList({QStringLiteral("wait"),
                                          QStringLiteral("wait"),
                                          QStringLiteral("lock"),
                                          QStringLiteral("unlock"),
                                          QStringLiteral("present")}));
}

void KisDxgiFlipPresenterContractTest::resizesTheFrameTargetBeforeTheFrame()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};
    QCOMPARE(backend->size, firstFrameSize);

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    QVERIFY(!backend->calls.contains(QStringLiteral("resize")));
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
    QVERIFY(presenter.hasFailed());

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
    QVERIFY(presenter.hasFailed());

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
    QVERIFY(presenter.hasFailed());

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
}

void KisDxgiFlipPresenterContractTest::fallsBackWhenResizeFails()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    backend->resizeSucceeds = false;
    backend->size = resizedFrameSize;
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
    QCOMPARE(backend->releases, 1);
    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Fallback);
}

void KisDxgiFlipPresenterContractTest::reportsTheGpuCompletionOfThePresentedFrame()
{
    FakeBackend *backend = new FakeBackend;
    KisDxgiFlipPresenter presenter{std::unique_ptr<FakeBackend>(backend)};

    QCOMPARE(presenter.beginFrame(), KisDxgiFlipPresenter::BeginResult::Ready);
    presenter.endFrame();
    backend->calls.clear();

    // The frame is presented, so the query starts after it and reports the
    // completion once the GPU finished.
    QVERIFY(presenter.startGpuQuery());
    QCOMPARE(backend->calls, QStringList({QStringLiteral("beginGpuQuery")}));

    qint64 usFromIssue = -1;
    QVERIFY(!presenter.pollGpuDone(&usFromIssue));
    backend->gpuQueryComplete = true;
    QVERIFY(presenter.pollGpuDone(&usFromIssue));
    QVERIFY(usFromIssue >= 0);
    QVERIFY(!presenter.pollGpuDone(&usFromIssue));
}

void KisDxgiFlipPresenterContractTest::selectsTheDxgiFlipPathOnlyWhenTheSwitchAsksForIt()
{
    // The default is the WGL SwapBuffers path: only "1" asks for DXGI.
    QVERIFY(!KisDxgiFlipPresenter::dxgiFlipEnabled(QByteArray()));
    QVERIFY(!KisDxgiFlipPresenter::dxgiFlipEnabled(QByteArrayLiteral("0")));
    QVERIFY(!KisDxgiFlipPresenter::dxgiFlipEnabled(QByteArrayLiteral("true")));
    QVERIFY(!KisDxgiFlipPresenter::dxgiFlipEnabled(QByteArrayLiteral("01")));
    QVERIFY(KisDxgiFlipPresenter::dxgiFlipEnabled(QByteArrayLiteral("1")));
}

QTEST_GUILESS_MAIN(KisDxgiFlipPresenterContractTest)

#include "KisDxgiFlipPresenterContractTest.moc"
