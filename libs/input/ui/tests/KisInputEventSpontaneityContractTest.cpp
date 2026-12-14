/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QPointingDevice>
#include <QTabletEvent>
#include <QTest>
#include <QWidget>

#include <KisWindowsPointerTimes.h>
#include <KoPointerEvent.h>
#include <kis_input_manager.h>

namespace
{

class TabletSpontaneityRecorder : public QObject
{
public:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(watched);

        if (event->type() != QEvent::TabletRelease) {
            return false;
        }

        QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
        KoPointerEvent pointerEvent(tabletEvent, tabletEvent->position());
        m_seen = true;
        m_spontaneous = pointerEvent.spontaneous();
        m_timestamp = tabletEvent->timestamp();
        return false;
    }

    bool seen() const
    {
        return m_seen;
    }

    bool spontaneous() const
    {
        return m_spontaneous;
    }

    qint64 timestamp() const
    {
        return m_timestamp;
    }

private:
    bool m_seen = false;
    bool m_spontaneous = false;
    qint64 m_timestamp = 0;
};

} // namespace

class KisInputEventSpontaneityContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void keepsAForwardedReleaseSpontaneousWhenTheInputManagerRetimesIt();
};

void KisInputEventSpontaneityContractTest::
    keepsAForwardedReleaseSpontaneousWhenTheInputManagerRetimesIt()
{
    QWidget target;
    TabletSpontaneityRecorder recorder;

    KisInputManager inputManager(nullptr);
    inputManager.setupAsEventFilter(&target);
    inputManager.attachPriorityEventFilter(&recorder);

    KisWindowsPointerTimes times;
    times.setFrequency(10000000);
    times.addSamples({KisWindowsPointerTimes::Sample{
                          400, QPointF(40.0, 60.0), 4000000},
                      KisWindowsPointerTimes::Sample{
                          500, QPointF(40.0, 60.0), 5080000}});
    KisWindowsPointerTimes::install(&times);

    const QPointF localPosition(20.0, 30.0);
    const QPointF globalPosition(40.0, 60.0);
    QTabletEvent release(QEvent::TabletRelease,
                         QPointingDevice::primaryPointingDevice(),
                         localPosition, globalPosition,
                         0.0, 0.0f, 0.0f, 0.0f, 0.0, 0.0f,
                         Qt::NoModifier, Qt::LeftButton, Qt::NoButton);
    release.setTimestamp(500);

    // The child window registers the event it forwards because
    // QCoreApplication::sendEvent() clears the spontaneous flag.
    KoPointerEvent::SpontaneousEventRegistration registration(&release);
    QVERIFY(KoPointerEvent(&release, localPosition).spontaneous());

    QCoreApplication::sendEvent(&target, &release);

    KisWindowsPointerTimes::install(nullptr);

    QVERIFY(recorder.seen());
    QCOMPARE(recorder.timestamp(), qint64(508));
    QVERIFY(recorder.spontaneous());
}

QTEST_MAIN(KisInputEventSpontaneityContractTest)

#include "KisInputEventSpontaneityContractTest.moc"
