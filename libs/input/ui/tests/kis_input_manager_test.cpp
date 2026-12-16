/*
 *  SPDX-FileCopyrightText: 2012 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_input_manager_test.h"

#include <simpletest.h>

#include <QMouseEvent>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>

#include <KConfig>
#include <KConfigGroup>

#include <KisInputAction.h>
#include <kis_single_action_shortcut.h>
#include <kis_stroke_shortcut.h>
#include "input/ui/kis_abstract_input_action.h"
#include "input/ui/kis_input_event_normalizer_p.h"
#include "input/ui/kis_input_profile_manager.h"
#include <kis_shortcut_matcher.h>

namespace
{
void writeProfile(const QString &path, const QString &name, int version)
{
    KConfig config(path, KConfig::SimpleConfig);
    KConfigGroup general = config.group(QStringLiteral("General"));
    general.writeEntry(QStringLiteral("name"), name);
    general.writeEntry(QStringLiteral("version"), version);
    config.sync();
}
}

void KisInputManagerTest::testProfileStorageLifecycle()
{
    QTemporaryDir temporaryDir;
    QVERIFY(temporaryDir.isValid());

    const QString installedDirectory = temporaryDir.filePath(QStringLiteral("installed"));
    const QString localDirectory = temporaryDir.filePath(QStringLiteral("local"));
    QVERIFY(QDir().mkpath(installedDirectory));
    QVERIFY(QDir().mkpath(localDirectory));

    const QString defaultProfile = installedDirectory + QStringLiteral("/kritadefault.profile");
    const QString legacyProfile = localDirectory + QStringLiteral("/legacy.profile");
    writeProfile(defaultProfile, QStringLiteral("LibrePaint Default"), PROFILE_VERSION);
    writeProfile(legacyProfile, QStringLiteral("Migrated Profile"), PROFILE_VERSION - 1);

    KisInputProfileManager manager;
    manager.setProfileLocations({legacyProfile, defaultProfile}, localDirectory);
    manager.loadProfiles();

    QVERIFY(manager.profile(QStringLiteral("LibrePaint Default")));
    QVERIFY(manager.profile(QStringLiteral("Migrated Profile")));
    QVERIFY(QFileInfo::exists(localDirectory + QStringLiteral("/legacy5.profile")));
    QVERIFY(QFileInfo::exists(localDirectory + QStringLiteral("/migratedprofile.profile")));

    KisInputProfile *savedProfile = manager.addProfile(QStringLiteral("Saved Profile"));
    manager.setCurrentProfile(savedProfile);
    manager.saveProfiles();
    QVERIFY(QFileInfo::exists(localDirectory + QStringLiteral("/savedprofile.profile")));

    manager.resetAll();
    QCOMPARE(manager.profileNames(), QStringList({QStringLiteral("LibrePaint Default")}));
    QCOMPARE(manager.currentProfile(), manager.profile(QStringLiteral("LibrePaint Default")));
    QCOMPARE(QDir(localDirectory).entryList({QStringLiteral("*.profile")}, QDir::Files), QStringList());
}


void KisInputManagerTest::testSingleActionShortcut()
{
    KisSingleActionShortcut s(0,0);
    s.setKey(QSet<Qt::Key>() << Qt::Key_Shift, Qt::Key_Space);

    QVERIFY(s.match(QSet<Qt::Key>() << Qt::Key_Shift, Qt::Key_Space));
    QVERIFY(!s.match(QSet<Qt::Key>() << Qt::Key_Control, Qt::Key_Space));
    QVERIFY(!s.match(QSet<Qt::Key>(), Qt::Key_Space));
    QVERIFY(!s.match(QSet<Qt::Key>() << Qt::Key_Shift, Qt::Key_Escape));
    QVERIFY(!s.match(QSet<Qt::Key>() << Qt::Key_Shift, KisSingleActionShortcut::WheelUp));

    s.setWheel(QSet<Qt::Key>() << Qt::Key_Shift, KisSingleActionShortcut::WheelUp);

    QVERIFY(!s.match(QSet<Qt::Key>() << Qt::Key_Shift, Qt::Key_Space));
    QVERIFY(!s.match(QSet<Qt::Key>() << Qt::Key_Control, Qt::Key_Space));
    QVERIFY(!s.match(QSet<Qt::Key>(), Qt::Key_Space));
    QVERIFY(!s.match(QSet<Qt::Key>() << Qt::Key_Shift, Qt::Key_Escape));
    QVERIFY(s.match(QSet<Qt::Key>() << Qt::Key_Shift, KisSingleActionShortcut::WheelUp));
}

void KisInputManagerTest::testStrokeShortcut()
{
    KisStrokeShortcut s(0,0);
    s.setButtons(QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                 QSet<Qt::MouseButton>() << Qt::LeftButton);

    QVERIFY(s.matchReady(QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                         QSet<Qt::MouseButton>() << Qt::LeftButton));

    QVERIFY(s.matchReady(QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                         QSet<Qt::MouseButton>()));

    QVERIFY(!s.matchReady(QSet<Qt::Key>() << Qt::Key_Control << Qt::Key_Alt,
                         QSet<Qt::MouseButton>()));

    QVERIFY(!s.matchReady(QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                         QSet<Qt::MouseButton>() << Qt::RightButton));

    QVERIFY(s.matchBegin(Qt::LeftButton));
    QVERIFY(!s.matchBegin(Qt::RightButton));
}

struct TestingAction : public KisAbstractInputAction, public KisInputAction
{
    TestingAction() : KisAbstractInputAction("TestingAction"), m_isHighResolution(false) { reset(); }
    ~TestingAction() {}

    void begin(int shortcut, QEvent *event) override { m_beginIndex = shortcut; m_beginNonNull = event;}
    void end(QEvent *event) override { m_ended = true; m_endNonNull = event; }
    void inputEvent(QEvent* event) override { Q_UNUSED(event); m_gotInput = true; }
    void activate(int shortcut) override { KisAbstractInputAction::activate(shortcut); }
    void deactivate(int shortcut) override { KisAbstractInputAction::deactivate(shortcut); }
    KisInputActionGroup inputActionGroup(int shortcut) const override { return KisAbstractInputAction::inputActionGroup(shortcut); }
    int priority() const override { return KisAbstractInputAction::priority(); }
    bool canIgnoreModifiers() const override { return KisAbstractInputAction::canIgnoreModifiers(); }
    bool isAvailable() const override { return KisAbstractInputAction::isAvailable(); }

    void reset() {
        m_beginIndex = -1;
        m_ended = false;
        m_gotInput = false;
        m_beginNonNull = false;
        m_endNonNull = false;
    }

    bool supportsHiResInputEvents(int /*shortcut*/) const override {
        return m_isHighResolution;
    }

    void setHighResInputEvents(bool value) {
        m_isHighResolution = value;
    }

    int m_beginIndex;
    bool m_ended;
    bool m_gotInput;
    bool m_beginNonNull;
    bool m_endNonNull;

    bool m_isHighResolution;
};

KisSingleActionShortcut* createKeyShortcut(KisInputAction *action,
                                  int shortcutIndex,
                                  const QSet<Qt::Key> &modifiers,
                                  Qt::Key key)
{
    KisSingleActionShortcut *s = new KisSingleActionShortcut(action, shortcutIndex);
    s->setKey(modifiers, key);
    return s;
}

KisStrokeShortcut* createStrokeShortcut(KisInputAction *action,
                                     int shortcutIndex,
                                     const QSet<Qt::Key> &modifiers,
                                     Qt::MouseButton button)
{
    KisStrokeShortcut *s = new KisStrokeShortcut(action, shortcutIndex);
    s->setButtons(modifiers, QSet<Qt::MouseButton>() << button);
    return s;
}

void KisInputManagerTest::testKeyEvents()
{
    KisShortcutMatcher m;
    m.enterEvent();

    TestingAction *a = new TestingAction();


    m.addShortcut(
        createKeyShortcut(a, 10,
                          QSet<Qt::Key>() << Qt::Key_Shift,
                          Qt::Key_Enter));

    m.addShortcut(
        createKeyShortcut(a, 11,
                          QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                          Qt::Key_Enter));

    m.addShortcut(
        createStrokeShortcut(a, 12,
                             QSet<Qt::Key>() << Qt::Key_Shift,
                             Qt::RightButton));

    m.addShortcut(
        createStrokeShortcut(a, 13,
                             QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                             Qt::LeftButton));

    QCOMPARE(a->m_beginIndex, -1);

    // Test event with random values
    QMouseEvent mouseEvent(QEvent::MouseMove, QPoint(),
                           Qt::LeftButton, Qt::NoButton, Qt::NoModifier);

    // Press Ctrl+Shift
    QVERIFY(!m.keyPressed(Qt::Key_Shift));
    QCOMPARE(a->m_beginIndex, -1);

    QVERIFY(!m.keyPressed(Qt::Key_Control));
    QCOMPARE(a->m_beginIndex, -1);


    // Complete Ctrl+Shift+Enter shortcut
    QVERIFY(m.keyPressed(Qt::Key_Enter));
    QCOMPARE(a->m_beginIndex, 11);
    QCOMPARE(a->m_ended, true);
    QCOMPARE(a->m_beginNonNull, false);
    QCOMPARE(a->m_endNonNull, false);
    a->reset();


    // Pressing mouse buttons is disabled since Enter is pressed
    QVERIFY(!m.buttonPressed(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);
    QVERIFY(!m.buttonReleased(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);


    // Release Enter, so the system should be ready for new shortcuts
    QVERIFY(!m.keyReleased(Qt::Key_Enter));
    QCOMPARE(a->m_beginIndex, -1);


    // Complete Ctrl+Shift+LB shortcut
    QVERIFY(m.buttonPressed(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, 13);
    QCOMPARE(a->m_ended, false);
    QCOMPARE(a->m_beginNonNull, true);
    QCOMPARE(a->m_endNonNull, false);
    a->reset();

    QVERIFY(m.buttonReleased(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, true);
    QCOMPARE(a->m_beginNonNull, false);
    QCOMPARE(a->m_endNonNull, true);
    a->reset();


    // There is no Ctrl+Shift+RB shortcut
    QVERIFY(!m.buttonPressed(Qt::RightButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);

    QVERIFY(!m.buttonReleased(Qt::RightButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);


    // Check that Ctrl+Shift+Enter is still enabled
    QVERIFY(m.keyPressed(Qt::Key_Enter));
    QCOMPARE(a->m_beginIndex, 11);
    QCOMPARE(a->m_ended, true);
    QCOMPARE(a->m_beginNonNull, false);
    QCOMPARE(a->m_endNonNull, false);
    a->reset();

    // Check autorepeat
    QVERIFY(m.autoRepeatedKeyPressed(Qt::Key_Enter));
    QCOMPARE(a->m_beginIndex, 11);
    QCOMPARE(a->m_ended, true);
    QCOMPARE(a->m_beginNonNull, false);
    QCOMPARE(a->m_endNonNull, false);
    a->reset();

    QVERIFY(!m.keyReleased(Qt::Key_Enter));
    QCOMPARE(a->m_beginIndex, -1);


    // Release Ctrl
    QVERIFY(!m.keyReleased(Qt::Key_Control));
    QCOMPARE(a->m_beginIndex, -1);


    // There is no Shift+LB shortcut
    QVERIFY(!m.buttonPressed(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);

    QVERIFY(!m.buttonReleased(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);


    // But there *is* Shift+RB shortcut
    QVERIFY(m.buttonPressed(Qt::RightButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, 12);
    QCOMPARE(a->m_ended, false);
    QCOMPARE(a->m_beginNonNull, true);
    QCOMPARE(a->m_endNonNull, false);
    a->reset();

    QVERIFY(m.buttonReleased(Qt::RightButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, true);
    QCOMPARE(a->m_beginNonNull, false);
    QCOMPARE(a->m_endNonNull, true);
    a->reset();


    // Check that Shift+Enter still works
    QVERIFY(m.keyPressed(Qt::Key_Enter));
    QCOMPARE(a->m_beginIndex, 10);
    QCOMPARE(a->m_ended, true);
    QCOMPARE(a->m_beginNonNull, false);
    QCOMPARE(a->m_endNonNull, false);
    a->reset();

    m.leaveEvent();
}

void KisInputManagerTest::testReleaseUnnecessaryModifiers()
{
    KisShortcutMatcher m;
    m.enterEvent();

    TestingAction *a = new TestingAction();

    m.addShortcut(
        createStrokeShortcut(a, 13,
                             QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                             Qt::LeftButton));

    // Test event with random values
    QMouseEvent mouseEvent(QEvent::MouseMove, QPoint(),
                           Qt::LeftButton, Qt::NoButton, Qt::NoModifier);

    // Press Ctrl+Shift
    QVERIFY(!m.keyPressed(Qt::Key_Shift));
    QCOMPARE(a->m_beginIndex, -1);

    QVERIFY(!m.keyPressed(Qt::Key_Control));
    QCOMPARE(a->m_beginIndex, -1);

    // Complete Ctrl+Shift+LB shortcut
    QVERIFY(m.buttonPressed(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, 13);
    QCOMPARE(a->m_ended, false);
    a->reset();

    // Release Ctrl
    QVERIFY(!m.keyReleased(Qt::Key_Control));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, false);

    // Release Shift
    QVERIFY(!m.keyReleased(Qt::Key_Shift));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, false);

    // Release LB, now it should end
    QVERIFY(m.buttonReleased(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, true);
    a->reset();

    m.leaveEvent();
}

void KisInputManagerTest::testMouseMoves()
{
    KisShortcutMatcher m;
    m.enterEvent();

    TestingAction *a = new TestingAction();

    m.addShortcut(
        createStrokeShortcut(a, 13,
                             QSet<Qt::Key>() << Qt::Key_Shift << Qt::Key_Control,
                             Qt::LeftButton));

    // Test event with random values
    QMouseEvent mouseEvent(QEvent::MouseMove, QPoint(),
                           Qt::LeftButton, Qt::NoButton, Qt::NoModifier);


    // Press Ctrl+Shift
    QVERIFY(!m.keyPressed(Qt::Key_Shift));
    QCOMPARE(a->m_beginIndex, -1);

    QVERIFY(!m.keyPressed(Qt::Key_Control));
    QCOMPARE(a->m_beginIndex, -1);

    QVERIFY(!m.pointerMoved(&mouseEvent));
    QCOMPARE(a->m_gotInput, false);

    // Complete Ctrl+Shift+LB shortcut
    QVERIFY(m.buttonPressed(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, 13);
    QCOMPARE(a->m_ended, false);
    QCOMPARE(a->m_gotInput, false);
    a->reset();

    QVERIFY(m.pointerMoved(&mouseEvent));
    QCOMPARE(a->m_gotInput, true);
    a->reset();

    // Release Ctrl
    QVERIFY(!m.keyReleased(Qt::Key_Control));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, false);
    QCOMPARE(a->m_gotInput, false);

    // Release Shift
    QVERIFY(!m.keyReleased(Qt::Key_Shift));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, false);

    // Release LB, now it should end
    QVERIFY(m.buttonReleased(Qt::LeftButton, &mouseEvent));
    QCOMPARE(a->m_beginIndex, -1);
    QCOMPARE(a->m_ended, true);
    a->reset();

    m.leaveEvent();
}

void KisInputManagerTest::testMoveEventCompressionDecision()
{
    KisShortcutMatcher m;
    m.enterEvent();

    TestingAction *a = new TestingAction();

    m.addShortcut(
        createStrokeShortcut(a, 13,
                             QSet<Qt::Key>(),
                             Qt::LeftButton));

    QMouseEvent moveEvent(QEvent::MouseMove, QPoint(),
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QMouseEvent pressEvent(QEvent::MouseButtonPress, QPoint(),
                           Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);

    // Hover: no action is running, so every move must reach the canvas
    // immediately. This is H5 (hover event decimation) removed by default.
    QVERIFY(!m.hasRunningShortcut());
    QVERIFY(!m.supportsHiResInputEvents());
    QVERIFY(!m.compressesMoveEvents());

    // A running action that does not consume hi-res input keeps the
    // compression that Krita added for BUG:327581.
    QVERIFY(m.buttonPressed(Qt::LeftButton, &pressEvent));
    QVERIFY(m.hasRunningShortcut());
    QVERIFY(!m.supportsHiResInputEvents());
    QVERIFY(m.compressesMoveEvents());
    QVERIFY(m.buttonReleased(Qt::LeftButton, &moveEvent));
    QVERIFY(!m.compressesMoveEvents());

    // Freehand painting consumes hi-res input, so its moves are already
    // dispatched directly; the ink path is unchanged.
    a->setHighResInputEvents(true);
    QVERIFY(m.buttonPressed(Qt::LeftButton, &pressEvent));
    QVERIFY(m.supportsHiResInputEvents());
    QVERIFY(!m.compressesMoveEvents());
    QVERIFY(m.buttonReleased(Qt::LeftButton, &moveEvent));

    m.leaveEvent();
}

void KisInputManagerTest::testSuppressionEventNormalization()
{
    using Event = KisInputEventSuppressor::Event;
    using EventType = KisInputEventSuppressor::EventType;
    using Button = KisInputEventSuppressor::Button;
    using Reason = KisInputEventSuppressor::SuppressionReason;

    const auto normalizedMouseEvent = [](QEvent::Type type,
                                         Qt::MouseButton button,
                                         Qt::MouseButtons buttons,
                                         Qt::MouseEventSource source) {
        QMouseEvent event(type,
                          QPointF(10.0, 20.0),
                          QPointF(30.0, 40.0),
                          QPointF(50.0, 60.0),
                          button,
                          buttons,
                          Qt::NoModifier,
                          source);
        return KisInputManagerDetail::normalizedSuppressionEvent(&event);
    };

    const auto compareEvent = [](const Event &event,
                                 EventType type,
                                 Button button,
                                 bool synthesized) {
        QCOMPARE(event.type, type);
        QCOMPARE(event.button, button);
        QCOMPARE(event.synthesized, synthesized);
    };

    compareEvent(normalizedMouseEvent(QEvent::MouseMove,
                                      Qt::NoButton,
                                      Qt::LeftButton,
                                      Qt::MouseEventNotSynthesized),
                 EventType::MouseMove,
                 Button::None,
                 false);
    compareEvent(normalizedMouseEvent(QEvent::MouseButtonPress,
                                      Qt::LeftButton,
                                      Qt::LeftButton,
                                      Qt::MouseEventNotSynthesized),
                 EventType::MousePress,
                 Button::Left,
                 false);
    compareEvent(normalizedMouseEvent(QEvent::MouseButtonRelease,
                                      Qt::RightButton,
                                      Qt::NoButton,
                                      Qt::MouseEventNotSynthesized),
                 EventType::MouseRelease,
                 Button::Other,
                 false);
    compareEvent(normalizedMouseEvent(QEvent::MouseButtonDblClick,
                                      Qt::MiddleButton,
                                      Qt::MiddleButton,
                                      Qt::MouseEventNotSynthesized),
                 EventType::MouseDoubleClick,
                 Button::Other,
                 false);

    const QList<Qt::MouseEventSource> synthesizedSources{
        Qt::MouseEventSynthesizedBySystem,
        Qt::MouseEventSynthesizedByQt,
        Qt::MouseEventSynthesizedByApplication,
    };
    for (Qt::MouseEventSource source : synthesizedSources) {
        const Event event = normalizedMouseEvent(
            QEvent::MouseMove, Qt::NoButton, Qt::NoButton, source);
        QCOMPARE(event.type, EventType::MouseMove);
        QCOMPARE(event.button, Button::None);
        QVERIFY(event.synthesized);
    }

    QEvent otherEvent(QEvent::User);
    compareEvent(KisInputManagerDetail::normalizedSuppressionEvent(&otherEvent),
                 EventType::Other,
                 Button::None,
                 false);

    KisInputEventSuppressor blocking(false, true);
    blocking.startBlockingMouseEvents();
    const QList<QEvent::Type> blockedMouseTypes{
        QEvent::MouseMove,
        QEvent::MouseButtonPress,
        QEvent::MouseButtonRelease,
        QEvent::MouseButtonDblClick,
    };
    for (QEvent::Type type : blockedMouseTypes) {
        QCOMPARE(blocking.filter(normalizedMouseEvent(type,
                                                      type == QEvent::MouseMove
                                                          ? Qt::NoButton
                                                          : Qt::LeftButton,
                                                      Qt::LeftButton,
                                                      Qt::MouseEventNotSynthesized)),
                 Reason::MouseEvent);
    }

    KisInputEventSuppressor synthetic(false, true);
    synthetic.setSuppressSyntheticMouseEvents(true);
    QCOMPARE(synthetic.filter(normalizedMouseEvent(QEvent::MouseMove,
                                                   Qt::NoButton,
                                                   Qt::NoButton,
                                                   Qt::MouseEventSynthesizedBySystem)),
             Reason::MouseEvent);
    QCOMPARE(synthetic.filter(normalizedMouseEvent(QEvent::MouseMove,
                                                   Qt::NoButton,
                                                   Qt::NoButton,
                                                   Qt::MouseEventNotSynthesized)),
             Reason::None);
}

#include <input/ui/wintab/kis_incremental_average.h>
#include <input/ui/kis_canvas_enter_leave_guard.h>
#include <input/ui/wintab/KisWintabMapping.h>
#include <input/ui/wintab/KisWintabPacketPeeker.h>

#include <QTabletEvent>

namespace
{

class FakeWintabApi : public KisWintabApi
{
public:
    KisWintabApi::Context context;
    QVector<KisWintabApi::Packet> packets;
    int peekCalls = 0;

    bool getContext(quintptr contextHandle,
                    KisWintabApi::Context *data) override
    {
        Q_UNUSED(contextHandle);
        *data = context;
        return true;
    }

    int packetsPeek(quintptr contextHandle,
                    KisWintabApi::Packet *out,
                    int maxPackets) override
    {
        Q_UNUSED(contextHandle);
        ++peekCalls;
        const int count = qMin(maxPackets, packets.size());
        for (int i = 0; i < count; ++i) {
            out[i] = packets.at(i);
        }
        return count;
    }
};

} // namespace

void KisInputManagerTest::testWintabPacketCorrection()
{
    using Mode = KisWintabMapping::Mode;

    const Mode savedMode = KisWintabMapping::configuredMode();
    const QRect savedRect = KisWintabMapping::configuredCustomRect();

    // The settings page maps the tablet to the left half of a 1000x500
    // native desktop. The packet position (250, 125) is the centre of it.
    KisWintabMapping::setConfiguredMode(Mode::Custom, QRect(0, 0, 500, 250));

    FakeWintabApi api;
    api.context.packetData = KisWintabPacketPeeker::PacketData;
    api.context.inExtX = 1000;
    api.context.inExtY = 500;
    api.context.sysExtX = 1000;
    api.context.sysExtY = 500;
    api.packets = {KisWintabApi::Packet{250, 125, 777}};

    KisWintabPacketPeeker peeker(&api);

    KisWintabMapping::Screen screen;
    screen.nativeRect = QRect(0, 0, 1000, 500);
    screen.logicalRect = QRect(0, 0, 1000, 500);
    screen.devicePixelRatio = 1.0;
    peeker.setScreensForTesting({screen});

    QVERIFY(peeker.handleNativeMessage(
        KisWintabPacketPeeker::PacketMessage, 0, 1));
    QCOMPARE(api.peekCalls, 1);

    QTabletEvent event(QEvent::TabletMove,
                       QPointingDevice::primaryPointingDevice(),
                       QPointF(40, 60), QPointF(140, 160),
                       0.5, 1.0f, -2.0f, 0.25f, 10.0, 0.0f,
                       Qt::ShiftModifier, Qt::NoButton, Qt::NoButton);
    event.setTimestamp(777);

    const std::unique_ptr<QTabletEvent> corrected =
        peeker.correctedTabletEvent(event, QPointF());
    QVERIFY(corrected);

    // The packet maps to (125, 62.5) in logical pixels. Only the position
    // and the global position change.
    QCOMPARE(corrected->globalPosition(), QPointF(125, 62.5));
    QCOMPARE(corrected->position(), QPointF(25, -37.5));
    QCOMPARE(corrected->pressure(), 0.5);
    QCOMPARE(corrected->xTilt(), 1.0);
    QCOMPARE(corrected->yTilt(), -2.0);
    QCOMPARE(corrected->tangentialPressure(), 0.25);
    QCOMPARE(corrected->rotation(), 10.0);
    QCOMPARE(corrected->modifiers(), Qt::ShiftModifier);
    QCOMPARE(corrected->timestamp(), quint64(777));

    // No packet with this time: the event stays as it is.
    event.setTimestamp(778);
    QVERIFY(!peeker.correctedTabletEvent(event, QPointF()));
    QCOMPARE(event.position(), QPointF(40, 60));
    QCOMPARE(event.globalPosition(), QPointF(140, 160));

    KisWintabMapping::setConfiguredMode(savedMode, savedRect);
}

void KisInputManagerTest::testWintabTrustRejectsCorrection()
{
    using Mode = KisWintabMapping::Mode;

    const Mode savedMode = KisWintabMapping::configuredMode();
    const QRect savedRect = KisWintabMapping::configuredCustomRect();

    // The settings page maps the tablet to the left half of a 1000x500
    // native desktop. Every packet maps to (125, 62.5).
    KisWintabMapping::setConfiguredMode(Mode::Custom, QRect(0, 0, 500, 250));

    FakeWintabApi api;
    api.context.packetData = KisWintabPacketPeeker::PacketData;
    api.context.inExtX = 1000;
    api.context.inExtY = 500;
    api.context.sysExtX = 1000;
    api.context.sysExtY = 500;
    api.packets = {
        KisWintabApi::Packet{250, 125, 900},
        KisWintabApi::Packet{250, 125, 901},
        KisWintabApi::Packet{250, 125, 902},
        KisWintabApi::Packet{250, 125, 903}
    };

    KisWintabPacketPeeker peeker(&api);

    KisWintabMapping::Screen screen;
    screen.nativeRect = QRect(0, 0, 1000, 500);
    screen.logicalRect = QRect(0, 0, 1000, 500);
    screen.devicePixelRatio = 1.0;
    peeker.setScreensForTesting({screen});

    QVERIFY(peeker.handleNativeMessage(
        KisWintabPacketPeeker::PacketMessage, 0, 1));

    // The hover before the first press is still undecided and is corrected.
    QTabletEvent hover(QEvent::TabletMove,
                       QPointingDevice::primaryPointingDevice(),
                       QPointF(40, 60), QPointF(140, 160),
                       0.5, 1.0f, -2.0f, 0.25f, 10.0, 0.0f,
                       Qt::NoModifier, Qt::NoButton, Qt::NoButton);
    hover.setTimestamp(900);
    const std::unique_ptr<QTabletEvent> correctedHover =
        peeker.correctedTabletEvent(hover, QPointF(125, 65.0));
    QVERIFY(correctedHover);
    QCOMPARE(correctedHover->globalPosition(), QPointF(125, 62.5));

    // The first press maps 2.5 px away from the cursor: the driver's range
    // is not trusted and the Qt position stays.
    QTabletEvent press(QEvent::TabletPress,
                       QPointingDevice::primaryPointingDevice(),
                       QPointF(40, 60), QPointF(140, 160),
                       0.5, 1.0f, -2.0f, 0.25f, 10.0, 0.0f,
                       Qt::NoModifier, Qt::NoButton, Qt::NoButton);
    press.setTimestamp(901);
    QVERIFY(!peeker.correctedTabletEvent(press, QPointF(125, 65.0)));

    // The rest of the proximity keeps the Qt position.
    QTabletEvent move(QEvent::TabletMove,
                      QPointingDevice::primaryPointingDevice(),
                      QPointF(40, 60), QPointF(140, 160),
                      0.5, 1.0f, -2.0f, 0.25f, 10.0, 0.0f,
                      Qt::NoModifier, Qt::NoButton, Qt::NoButton);
    move.setTimestamp(902);
    QVERIFY(!peeker.correctedTabletEvent(move, QPointF(125, 62.5)));

    // A new proximity is undecided and corrects again.
    peeker.beginProximity();
    QTabletEvent nextProximityMove(QEvent::TabletMove,
                                   QPointingDevice::primaryPointingDevice(),
                                   QPointF(40, 60), QPointF(140, 160),
                                   0.5, 1.0f, -2.0f, 0.25f, 10.0, 0.0f,
                                   Qt::NoModifier, Qt::NoButton, Qt::NoButton);
    nextProximityMove.setTimestamp(902);
    const std::unique_ptr<QTabletEvent> correctedNext =
        peeker.correctedTabletEvent(nextProximityMove, QPointF(125, 62.5));
    QVERIFY(correctedNext);
    QCOMPARE(correctedNext->globalPosition(), QPointF(125, 62.5));

    KisWintabMapping::setConfiguredMode(savedMode, savedRect);
}


void KisInputManagerTest::testTabletMoveAcceptance()
{
    using KisInputManagerDetail::leavesTabletMoveUnaccepted;

    // Only a move of a pressed pen on Android differs from the other Linux
    // platforms: its synthesized mouse move would be discarded anyway.
    QVERIFY(!leavesTabletMoveUnaccepted(true, true, true));
    QVERIFY(leavesTabletMoveUnaccepted(true, true, false));
    QVERIFY(leavesTabletMoveUnaccepted(true, false, true));
    QVERIFY(leavesTabletMoveUnaccepted(true, false, false));
    QVERIFY(!leavesTabletMoveUnaccepted(false, false, true));
    QVERIFY(!leavesTabletMoveUnaccepted(false, false, false));
}

void KisInputManagerTest::testCanvasLeaveGuard()
{
    using KisInputManagerDetail::CanvasLeaveAction;
    using KisInputManagerDetail::CanvasPointerState;
    using KisInputManagerDetail::canvasLeaveAction;
    using KisInputManagerDetail::confirmLeaveAfterProximity;

    // A spurious Leave while the cursor is still over the canvas must not end
    // the hover (Qt sends one when the stylus enters, df3a678309, and after a
    // touch sequence, c132390390).
    QVERIFY(canvasLeaveAction(CanvasPointerState{}, true) == CanvasLeaveAction::Ignore);
    QVERIFY(canvasLeaveAction(CanvasPointerState{}, false) == CanvasLeaveAction::Confirm);

    CanvasPointerState tabletNear;
    tabletNear.tabletInProximity = true;
    QVERIFY(canvasLeaveAction(tabletNear, true) == CanvasLeaveAction::Ignore);
    QVERIFY(canvasLeaveAction(tabletNear, false) == CanvasLeaveAction::Confirm);

    // A pressed stylus keeps the canvas entered even if the cursor position
    // is not inside it yet.
    CanvasPointerState pressed;
    pressed.tabletInProximity = true;
    pressed.tabletPressed = true;
    QVERIFY(canvasLeaveAction(pressed, true) == CanvasLeaveAction::Ignore);
    QVERIFY(canvasLeaveAction(pressed, false) == CanvasLeaveAction::Ignore);

    // Fingers still on the screen keep the canvas entered.
    CanvasPointerState touching;
    touching.touchActive = true;
    QVERIFY(canvasLeaveAction(touching, true) == CanvasLeaveAction::Ignore);
    QVERIFY(canvasLeaveAction(touching, false) == CanvasLeaveAction::Ignore);

    // When the tablet leaves proximity, confirm only if the cursor is outside.
    QVERIFY(!confirmLeaveAfterProximity(true));
    QVERIFY(confirmLeaveAfterProximity(false));

    // Android has no cursor that follows the stylus independently: QCursor
    // keeps the last hover, so the proximity out must always confirm.
    QVERIFY(confirmLeaveAfterProximity(true, false));
    QVERIFY(confirmLeaveAfterProximity(false, false));
}

void KisInputManagerTest::testIncrementalAverage()
{
    KisIncrementalAverage avg(3);

    QCOMPARE(avg.pushThrough(10), 10);
    QCOMPARE(avg.pushThrough(20), 13);
    QCOMPARE(avg.pushThrough(30), 20);
    QCOMPARE(avg.pushThrough(30), 26);
    QCOMPARE(avg.pushThrough(30), 30);

}

SIMPLE_TEST_MAIN(KisInputManagerTest)
