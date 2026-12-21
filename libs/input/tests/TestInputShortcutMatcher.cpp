/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QEventPoint>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QTest>
#include <QtGui/private/qeventpoint_p.h>
#include <QTouchEvent>

#include <KisInputAction.h>
#include <KisInputActionGroup.h>
#include <KisTouchGestureType.h>
#include <kis_native_gesture_shortcut.h>
#include <kis_shortcut_matcher.h>
#include <kis_single_action_shortcut.h>
#include <kis_stroke_shortcut.h>
#include <kis_touch_shortcut.h>

#include <memory>

class RecordingInputAction final : public KisInputAction
{
public:
    void activate(int shortcut) override
    {
        events.append(QStringLiteral("activate:%1").arg(shortcut));
    }

    void deactivate(int shortcut) override
    {
        events.append(QStringLiteral("deactivate:%1").arg(shortcut));
    }

    void begin(int shortcut, QEvent *) override
    {
        events.append(QStringLiteral("begin:%1").arg(shortcut));
    }

    void end(QEvent *) override
    {
        events.append(QStringLiteral("end"));
    }

    void inputEvent(QEvent *) override
    {
        events.append(QStringLiteral("input"));
    }

    bool supportsHiResInputEvents(int) const override
    {
        return supportsHiRes;
    }

    KisInputActionGroup inputActionGroup(int) const override
    {
        return group;
    }

    int priority() const override
    {
        return priorityValue;
    }

    bool canIgnoreModifiers() const override
    {
        return ignoresModifiers;
    }

    bool isAvailable() const override
    {
        return available;
    }

    QStringList events;
    KisInputActionGroup group {ModifyingActionGroup};
    bool available {true};
    bool supportsHiRes {true};
    bool ignoresModifiers {false};
    int priorityValue {0};
};

class InputActionGroupsMaskState final
    : public KisInputActionGroupsMaskInterface
{
public:
    KisInputActionGroupsMask inputActionGroupsMask() const override
    {
        return mask;
    }

    void setInputActionGroupsMask(KisInputActionGroupsMask value) override
    {
        mask = value;
    }

    KisInputActionGroupsMask mask {AllActionGroup};
};

class TestInputShortcutMatcher : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void replaysMouseStroke();
    void cancelsIncompleteMouseStrokeOnFocusLoss();
    void recoversPressWhenEnterWasMissed();
    void restoresHoverAfterConfirmedLeave();
    void restoresInputActionMask();
    void dispatchesAtomicKeyAndWheelActionsWithSuppressions();
    void synchronizesAndReinitializesModifierState();
    void reinitializesTrackedButtons();
    void toolActivationReevaluatesSuppressionAndMaskGatesRunning();
    void replaysTouchHoldLifecycle();
    void cancelsTouchHoldLifecycle();
    void multiFingerHoldReplacesTheTap();
    void aTapCountsFingersThatLandAndLiftOneByOne();
    void anUpdateWithoutABeginHasNoCandidate();
    void strokesFireWhenTheFingersLift();
    void replaysNativeGestureLifecycle();
};

static KisStrokeShortcut *createStrokeShortcut(KisInputAction *action)
{
    auto *shortcut = new KisStrokeShortcut(action, 7);
    shortcut->setButtons({Qt::Key_Shift}, {Qt::LeftButton});
    return shortcut;
}

static QTouchEvent touchEvent(QEvent::Type type, int pointCount)
{
    QList<QEventPoint> points;
    for (int i = 0; i < pointCount; ++i) {
        points.append(QEventPoint(i));
    }
    return QTouchEvent(type, nullptr, Qt::NoModifier, points);
}

static QNativeGestureEvent nativeGestureEvent(Qt::NativeGestureType type)
{
    return QNativeGestureEvent(type,
                               QPointingDevice::primaryPointingDevice(),
                               2,
                               QPointF(),
                               QPointF(),
                               QPointF(),
                               1.0,
                               QPointF(),
                               1);
}

void TestInputShortcutMatcher::replaysMouseStroke()
{
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    matcher.addShortcut(createStrokeShortcut(&action));
    matcher.enterEvent();

    QMouseEvent press(QEvent::MouseButtonPress,
                      QPointF(10.0, 20.0),
                      QPointF(10.0, 20.0),
                      QPointF(10.0, 20.0),
                      Qt::LeftButton,
                      Qt::LeftButton,
                      Qt::ShiftModifier);
    QMouseEvent move(QEvent::MouseMove,
                     QPointF(12.0, 24.0),
                     QPointF(12.0, 24.0),
                     QPointF(12.0, 24.0),
                     Qt::NoButton,
                     Qt::LeftButton,
                     Qt::ShiftModifier);
    QMouseEvent release(QEvent::MouseButtonRelease,
                        QPointF(12.0, 24.0),
                        QPointF(12.0, 24.0),
                        QPointF(12.0, 24.0),
                        Qt::LeftButton,
                        Qt::NoButton,
                        Qt::ShiftModifier);

    QVERIFY(!matcher.keyPressed(Qt::Key_Shift));
    QVERIFY(matcher.buttonPressed(Qt::LeftButton, &press));
    QVERIFY(matcher.pointerMoved(&move));
    QVERIFY(matcher.buttonReleased(Qt::LeftButton, &release));
    QVERIFY(!matcher.keyReleased(Qt::Key_Shift));

    QCOMPARE(action.events,
             QStringList({QStringLiteral("activate:7"),
                          QStringLiteral("begin:7"),
                          QStringLiteral("input"),
                          QStringLiteral("end"),
                          QStringLiteral("deactivate:7"),
                          QStringLiteral("activate:7"),
                          QStringLiteral("deactivate:7")}));
}

void TestInputShortcutMatcher::cancelsIncompleteMouseStrokeOnFocusLoss()
{
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    matcher.addShortcut(createStrokeShortcut(&action));
    matcher.enterEvent();

    QMouseEvent press(QEvent::MouseButtonPress,
                      QPointF(10.0, 20.0),
                      QPointF(10.0, 20.0),
                      QPointF(10.0, 20.0),
                      Qt::LeftButton,
                      Qt::LeftButton,
                      Qt::ShiftModifier);

    matcher.keyPressed(Qt::Key_Shift);
    QVERIFY(matcher.buttonPressed(Qt::LeftButton, &press));
    QVERIFY(matcher.hasRunningShortcut());

    matcher.lostFocusEvent(QPointF(14.0, 28.0));

    QVERIFY(!matcher.hasRunningShortcut());
    QCOMPARE(action.events.count(QStringLiteral("end")), 1);
    QCOMPARE(action.events.count(QStringLiteral("deactivate:7")), 1);
}

void TestInputShortcutMatcher::recoversPressWhenEnterWasMissed()
{
    // A tablet press that reaches the canvas proves the pointer is inside it.
    // Qt can drop the Enter event, then the matcher suppresses the Tool
    // Invocation action and the canvas stops accepting strokes (2026-11-11:
    // 2 of 8 official Qt Windows runs). KisInputManager now calls
    // enterEvent() before the press when it never saw the pointer enter.
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    matcher.addShortcut(createStrokeShortcut(&action));

    QVERIFY(!matcher.cursorEntered());
    QVERIFY(!matcher.suppressAllActions());

    QMouseEvent press(QEvent::MouseButtonPress,
                      QPointF(10.0, 20.0),
                      QPointF(10.0, 20.0),
                      QPointF(10.0, 20.0),
                      Qt::LeftButton,
                      Qt::LeftButton,
                      Qt::ShiftModifier);
    QMouseEvent release(QEvent::MouseButtonRelease,
                        QPointF(10.0, 20.0),
                        QPointF(10.0, 20.0),
                        QPointF(10.0, 20.0),
                        Qt::LeftButton,
                        Qt::NoButton,
                        Qt::ShiftModifier);

    QVERIFY(!matcher.keyPressed(Qt::Key_Shift));
    QVERIFY(!matcher.buttonPressed(Qt::LeftButton, &press));
    QVERIFY(!matcher.hasRunningShortcut());
    QCOMPARE(action.events.count(QStringLiteral("begin:7")), 0);
    QVERIFY(!matcher.buttonReleased(Qt::LeftButton, &release));

    // The recovery KisInputManager performs when containsPointer is false.
    matcher.enterEvent();
    QVERIFY(matcher.cursorEntered());

    QMouseEvent hover(QEvent::MouseMove,
                      QPointF(11.0, 22.0),
                      QPointF(11.0, 22.0),
                      QPointF(11.0, 22.0),
                      Qt::NoButton,
                      Qt::NoButton,
                      Qt::ShiftModifier);
    QVERIFY(!matcher.pointerMoved(&hover));
    QVERIFY(matcher.cursorEntered());

    QVERIFY(matcher.buttonPressed(Qt::LeftButton, &press));
    QVERIFY(matcher.hasRunningShortcut());
    QCOMPARE(action.events.count(QStringLiteral("begin:7")), 1);
    QVERIFY(matcher.buttonReleased(Qt::LeftButton, &release));
    QVERIFY(!matcher.hasRunningShortcut());

    // A real leave ends the synthesized hover; the recovery does not pin the
    // canvas entered until focus loss.
    matcher.leaveEvent();
    QVERIFY(!matcher.cursorEntered());
    QVERIFY(!matcher.buttonPressed(Qt::LeftButton, &press));

    matcher.suppressAllActions(true);
    QVERIFY(matcher.suppressAllActions());
    matcher.suppressAllActions(false);
    QVERIFY(!matcher.suppressAllActions());
    QVERIFY(!matcher.keyReleased(Qt::Key_Shift));
}

void TestInputShortcutMatcher::restoresHoverAfterConfirmedLeave()
{
    // Q4 stage 1 (2026-11-11 12:13, runs 121350 and 121939): Qt sent a Leave
    // just after the Enter, the tool action stayed deactivated, and the hover
    // outline was never drawn for the rest of the pass. The canvas guard
    // ignores that Leave while the pointer is still inside; if a Leave is
    // confirmed anyway, the next tablet move synthesizes Enter. The hover
    // action must come back without waiting for a press.
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    matcher.addShortcut(createStrokeShortcut(&action));

    matcher.enterEvent();
    QVERIFY(!matcher.keyPressed(Qt::Key_Shift));
    matcher.toolHasBeenActivated();
    QCOMPARE(action.events, QStringList({QStringLiteral("activate:7")}));

    matcher.leaveEvent();
    QVERIFY(!matcher.cursorEntered());
    QCOMPARE(action.events,
             QStringList({QStringLiteral("activate:7"), QStringLiteral("deactivate:7")}));

    // KisInputManager::synthesizeCanvasEnter() from the next TabletMove.
    matcher.enterEvent();
    QVERIFY(matcher.cursorEntered());
    matcher.toolHasBeenActivated();
    QCOMPARE(action.events,
             QStringList({QStringLiteral("activate:7"), QStringLiteral("deactivate:7"),
                          QStringLiteral("activate:7")}));

    QMouseEvent hover(QEvent::MouseMove,
                      QPointF(11.0, 22.0),
                      QPointF(11.0, 22.0),
                      QPointF(11.0, 22.0),
                      Qt::NoButton,
                      Qt::NoButton,
                      Qt::ShiftModifier);
    QVERIFY(!matcher.pointerMoved(&hover));
    QVERIFY(matcher.cursorEntered());
}

void TestInputShortcutMatcher::restoresInputActionMask()
{
    const KisInputActionGroupsMaskInterface::SharedInterface state =
        QSharedPointer<InputActionGroupsMaskState>::create();

    {
        KisInputActionGroupsMaskGuard guard(state, ViewTransformActionGroup);
        QCOMPARE(state->inputActionGroupsMask(),
                 KisInputActionGroupsMask(ViewTransformActionGroup));
    }

    QCOMPARE(state->inputActionGroupsMask(),
             KisInputActionGroupsMask(AllActionGroup));
}

void TestInputShortcutMatcher::dispatchesAtomicKeyAndWheelActionsWithSuppressions()
{
    RecordingInputAction keyAction;
    KisShortcutMatcher keyMatcher;
    auto *keyShortcut = new KisSingleActionShortcut(&keyAction, 11);
    keyShortcut->setKey({}, Qt::Key_K);
    keyMatcher.addShortcut(keyShortcut);

    QVERIFY(keyMatcher.keyPressed(Qt::Key_K));
    QVERIFY(keyMatcher.autoRepeatedKeyPressed(Qt::Key_K));
    QVERIFY(!keyMatcher.keyReleased(Qt::Key_K));
    QCOMPARE(keyAction.events.count(QStringLiteral("begin:11")), 2);
    QCOMPARE(keyAction.events.count(QStringLiteral("end")), 2);

    keyMatcher.suppressAllKeyboardActions(true);
    QVERIFY(!keyMatcher.keyPressed(Qt::Key_K));
    keyMatcher.keyReleased(Qt::Key_K);

    keyMatcher.suppressAllKeyboardActions(false);
    keyMatcher.suppressConflictingKeyActions({QKeySequence(Qt::Key_K)});
    QVERIFY(!keyMatcher.keyPressed(Qt::Key_K));
    keyMatcher.keyReleased(Qt::Key_K);

    keyMatcher.suppressConflictingKeyActions({});
    keyMatcher.suppressAllActions(true);
    QVERIFY(!keyMatcher.keyPressed(Qt::Key_K));
    keyMatcher.keyReleased(Qt::Key_K);

    keyMatcher.suppressAllActions(false);
    QVERIFY(keyMatcher.keyPressed(Qt::Key_K));
    keyMatcher.keyReleased(Qt::Key_K);

    keyMatcher.clearShortcuts();
    QVERIFY(!keyMatcher.keyPressed(Qt::Key_K));
    keyMatcher.keyReleased(Qt::Key_K);

    RecordingInputAction wheelAction;
    KisShortcutMatcher wheelMatcher;
    auto *wheelShortcut = new KisSingleActionShortcut(&wheelAction, 12);
    wheelShortcut->setWheel({}, KisSingleActionShortcut::WheelUp);
    wheelMatcher.addShortcut(wheelShortcut);
    wheelMatcher.suppressAllKeyboardActions(true);

    QVERIFY(wheelMatcher.wheelEvent(KisSingleActionShortcut::WheelUp, nullptr));
    QVERIFY(!wheelMatcher.wheelEvent(KisSingleActionShortcut::WheelDown, nullptr));
    QCOMPARE(wheelAction.events,
             QStringList({QStringLiteral("begin:12"), QStringLiteral("end")}));
}

void TestInputShortcutMatcher::synchronizesAndReinitializesModifierState()
{
    KisShortcutMatcher matcher;

    matcher.keyPressed(Qt::Key_Shift);
    matcher.keyPressed(Qt::Key_Control);
    const QVector<Qt::Key> pressedKeys = matcher.debugPressedKeys();
    QCOMPARE(pressedKeys.size(), 2);
    QVERIFY(pressedKeys.contains(Qt::Key_Shift));
    QVERIFY(pressedKeys.contains(Qt::Key_Control));
    QVERIFY(matcher.sanityCheckModifiersCorrectness(Qt::ShiftModifier | Qt::ControlModifier));
    QVERIFY(!matcher.sanityCheckModifiersCorrectness(Qt::ShiftModifier));

    matcher.reinitialize();
    QVERIFY(matcher.debugPressedKeys().isEmpty());
    QVERIFY(matcher.sanityCheckModifiersCorrectness(Qt::NoModifier));

    matcher.handlePolledKeys({Qt::Key_Alt, Qt::Key_Meta});
    QVERIFY(matcher.hasPolledKeys());
    const QVector<Qt::Key> polledKeys = matcher.debugPressedKeys();
    QCOMPARE(polledKeys.size(), 2);
    QVERIFY(polledKeys.contains(Qt::Key_Alt));
    QVERIFY(polledKeys.contains(Qt::Key_Meta));

    matcher.handlePolledKeys({});
    QVERIFY(!matcher.hasPolledKeys());
    QVERIFY(matcher.debugPressedKeys().isEmpty());
}

void TestInputShortcutMatcher::reinitializesTrackedButtons()
{
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    auto *shortcut = new KisStrokeShortcut(&action, 13);
    shortcut->setButtons({}, {Qt::LeftButton, Qt::RightButton});
    matcher.addShortcut(shortcut);
    matcher.enterEvent();
    QMouseEvent leftPress(QEvent::MouseButtonPress,
                          QPointF(),
                          QPointF(),
                          QPointF(),
                          Qt::LeftButton,
                          Qt::LeftButton,
                          Qt::NoModifier);
    QMouseEvent rightPress(QEvent::MouseButtonPress,
                           QPointF(),
                           QPointF(),
                           QPointF(),
                           Qt::RightButton,
                           Qt::RightButton,
                           Qt::NoModifier);

    QVERIFY(!matcher.buttonPressed(Qt::LeftButton, &leftPress));
    QCOMPARE(action.events, QStringList({QStringLiteral("activate:13")}));

    matcher.reinitializeButtons();
    QCOMPARE(action.events,
             QStringList({QStringLiteral("activate:13"), QStringLiteral("deactivate:13")}));

    QVERIFY(!matcher.buttonPressed(Qt::RightButton, &rightPress));
    QVERIFY(!matcher.hasRunningShortcut());
}

void TestInputShortcutMatcher::toolActivationReevaluatesSuppressionAndMaskGatesRunning()
{
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    KisInputActionGroupsMask mask = AllActionGroup;
    matcher.setInputActionGroupsMaskCallback([&mask]() { return mask; });
    matcher.addShortcut(createStrokeShortcut(&action));
    matcher.suppressAllActions(true);
    matcher.enterEvent();
    matcher.keyPressed(Qt::Key_Shift);

    QCOMPARE(action.events, QStringList());

    matcher.suppressAllActions(false);
    matcher.toolHasBeenActivated();
    QCOMPARE(action.events, QStringList({QStringLiteral("activate:7")}));

    matcher.leaveEvent();
    QCOMPARE(action.events,
             QStringList({QStringLiteral("activate:7"), QStringLiteral("deactivate:7")}));

    mask = NoActionGroup;
    matcher.enterEvent();
    QMouseEvent press(QEvent::MouseButtonPress,
                      QPointF(),
                      QPointF(),
                      QPointF(),
                      Qt::LeftButton,
                      Qt::LeftButton,
                      Qt::ShiftModifier);
    QMouseEvent release(QEvent::MouseButtonRelease,
                        QPointF(),
                        QPointF(),
                        QPointF(),
                        Qt::LeftButton,
                        Qt::NoButton,
                        Qt::ShiftModifier);
    const int beginCount = action.events.count(QStringLiteral("begin:7"));

    QVERIFY(!matcher.buttonPressed(Qt::LeftButton, &press));
    QCOMPARE(action.events.count(QStringLiteral("begin:7")), beginCount);
    matcher.buttonReleased(Qt::LeftButton, &release);

    mask = AllActionGroup;
    QVERIFY(matcher.buttonPressed(Qt::LeftButton, &press));
    QCOMPARE(action.events.count(QStringLiteral("begin:7")), beginCount + 1);
    QVERIFY(matcher.buttonReleased(Qt::LeftButton, &release));
    matcher.keyReleased(Qt::Key_Shift);
}

void TestInputShortcutMatcher::replaysTouchHoldLifecycle()
{
    QCOMPARE(KisShortcutMatcher::TOUCH_SLOP_SQUARED, 256);
    RecordingInputAction action;
    action.group = ViewTransformActionGroup;
    KisShortcutMatcher matcher;
    QVERIFY(!matcher.hasTouchHoldShortcut());
    auto *shortcut = new KisTouchShortcut(&action, 21, KisTouchGestureType::Hold);
    shortcut->setMinimumTouchPoints(1);
    shortcut->setMaximumTouchPoints(1);
    matcher.addShortcut(shortcut);
    QVERIFY(matcher.hasTouchHoldShortcut());
    matcher.enterEvent();
    QTouchEvent begin = touchEvent(QEvent::TouchBegin, 1);
    QTouchEvent update = touchEvent(QEvent::TouchUpdate, 1);
    QTouchEvent end = touchEvent(QEvent::TouchEnd, 1);

    QVERIFY(matcher.touchBeginEvent(&begin));
    QVERIFY(matcher.touchHoldBeginEvent(&begin));
    QVERIFY(matcher.hasRunningShortcut());
    QVERIFY(matcher.supportsHiResInputEvents());
    QVERIFY(matcher.touchUpdateEvent(&update));
    QVERIFY(matcher.touchEndEvent(&end));
    QVERIFY(!matcher.hasRunningShortcut());
    QCOMPARE(action.events,
             QStringList({QStringLiteral("activate:21"),
                          QStringLiteral("begin:21"),
                          QStringLiteral("input"),
                          QStringLiteral("end"),
                          QStringLiteral("deactivate:21")}));
}

void TestInputShortcutMatcher::cancelsTouchHoldLifecycle()
{
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    auto *shortcut = new KisTouchShortcut(&action, 22, KisTouchGestureType::Hold);
    shortcut->setMinimumTouchPoints(1);
    shortcut->setMaximumTouchPoints(1);
    matcher.addShortcut(shortcut);
    matcher.enterEvent();
    QTouchEvent begin = touchEvent(QEvent::TouchBegin, 1);
    QTouchEvent cancel = touchEvent(QEvent::TouchCancel, 0);

    QVERIFY(matcher.touchBeginEvent(&begin));
    QVERIFY(matcher.touchHoldBeginEvent(&begin));
    matcher.touchCancelEvent(&cancel);

    QVERIFY(!matcher.hasRunningShortcut());
    QCOMPARE(action.events.count(QStringLiteral("end")), 1);
    QCOMPARE(action.events.count(QStringLiteral("deactivate:22")), 1);
}

void TestInputShortcutMatcher::multiFingerHoldReplacesTheTap()
{
    RecordingInputAction tapAction;
    RecordingInputAction holdAction;
    KisShortcutMatcher matcher;
    auto *tap = new KisTouchShortcut(&tapAction, 1, KisTouchGestureType::Tap);
    tap->setMinimumTouchPoints(2);
    tap->setMaximumTouchPoints(2);
    matcher.addShortcut(tap);
    auto *hold = new KisTouchShortcut(&holdAction, 2, KisTouchGestureType::Hold);
    hold->setMinimumTouchPoints(2);
    hold->setMaximumTouchPoints(2);
    matcher.addShortcut(hold);
    matcher.enterEvent();

    QVERIFY(!matcher.hasTouchHoldShortcut());
    QVERIFY(matcher.hasTouchHoldShortcut(2));
    QVERIFY(!matcher.hasTouchHoldShortcut(3));

    QTouchEvent begin = touchEvent(QEvent::TouchBegin, 2);
    QTouchEvent end = touchEvent(QEvent::TouchEnd, 2);
    QVERIFY(matcher.touchBeginEvent(&begin));
    QVERIFY(matcher.touchHoldBeginEvent(&begin));
    QVERIFY(matcher.touchEndEvent(&end));
    QCOMPARE(holdAction.events.count(QStringLiteral("begin:2")), 1);
    QCOMPARE(holdAction.events.count(QStringLiteral("end")), 1);
    QCOMPARE(tapAction.events, QStringList());

    QVERIFY(matcher.touchBeginEvent(&begin));
    matcher.touchEndEvent(&end);
    QCOMPARE(tapAction.events.count(QStringLiteral("begin:1")), 1);
    QCOMPARE(holdAction.events.count(QStringLiteral("begin:2")), 1);
}

void TestInputShortcutMatcher::anUpdateWithoutABeginHasNoCandidate()
{
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    auto *tap = new KisTouchShortcut(&action, 2, KisTouchGestureType::Tap);
    tap->setMinimumTouchPoints(2);
    tap->setMaximumTouchPoints(2);
    matcher.addShortcut(tap);
    matcher.enterEvent();

    QTouchEvent begin = touchEvent(QEvent::TouchBegin, 2);
    QTouchEvent end = touchEvent(QEvent::TouchEnd, 2);
    QVERIFY(matcher.touchBeginEvent(&begin));
    matcher.touchEndEvent(&end);

    // The sequence went on after its end: first without touch points, then
    // with fingers that never began.
    QTouchEvent empty = touchEvent(QEvent::TouchUpdate, 0);
    QVERIFY(!matcher.touchUpdateEvent(&empty));
    QTouchEvent late = touchEvent(QEvent::TouchUpdate, 2);
    matcher.touchUpdateEvent(&late);
    matcher.touchEndEvent(&end);
}

void TestInputShortcutMatcher::aTapCountsFingersThatLandAndLiftOneByOne()
{
    RecordingInputAction action;
    KisShortcutMatcher matcher;
    for (int fingers = 1; fingers <= 5; ++fingers) {
        auto *tap = new KisTouchShortcut(&action, fingers, KisTouchGestureType::Tap);
        tap->setMinimumTouchPoints(fingers);
        tap->setMaximumTouchPoints(fingers);
        matcher.addShortcut(tap);
    }
    matcher.enterEvent();

    // One finger slides by 19 units and one lifts before the last one lands,
    // so the events hold at most three fingers.
    const QPointF starts[] = {{100, 483}, {300, 373}, {500, 360}, {700, 367}};
    const auto point = [&](int finger, QEventPoint::State state, const QPointF &offset = QPointF()) {
        QEventPoint result(finger, state, starts[finger] + offset, starts[finger] + offset);
        QMutableEventPoint::setPosition(result, starts[finger] + offset);
        QMutableEventPoint::setGlobalPressPosition(result, starts[finger]);
        return result;
    };
    const auto event = [](QEvent::Type type, const QList<QEventPoint> &points) {
        return QTouchEvent(type, nullptr, Qt::NoModifier, points);
    };
    const auto Pressed = QEventPoint::Pressed;
    const auto Updated = QEventPoint::Updated;
    const auto Released = QEventPoint::Released;

    QTouchEvent begin = event(QEvent::TouchBegin, {point(0, Pressed)});
    QTouchEvent three = event(QEvent::TouchUpdate, {point(0, Updated), point(1, Pressed), point(2, Pressed)});
    QTouchEvent lifted = event(QEvent::TouchUpdate, {point(0, Updated), point(1, Updated), point(2, Released)});
    QTouchEvent rest = event(QEvent::TouchUpdate, {point(0, Updated), point(1, Updated)});
    QTouchEvent fourth = event(QEvent::TouchUpdate, {point(0, Updated), point(1, Updated, {-19, 0}), point(3, Pressed)});
    QTouchEvent end = event(QEvent::TouchEnd, {point(0, Released), point(1, Released), point(3, Released)});

    matcher.touchBeginEvent(&begin);
    matcher.touchUpdateEvent(&three);
    matcher.touchUpdateEvent(&lifted);
    for (int i = 0; i < 12; ++i) {
        matcher.touchUpdateEvent(&rest);
    }
    matcher.touchUpdateEvent(&fourth);
    QVERIFY(!action.events.contains(QStringLiteral("begin:4")));
    matcher.touchEndEvent(&end);

    QCOMPARE(action.events.filter(QStringLiteral("begin")), QStringList({QStringLiteral("begin:4")}));
}

void TestInputShortcutMatcher::strokesFireWhenTheFingersLift()
{
    RecordingInputAction scrubAction;
    RecordingInputAction swipeAction;
    RecordingInputAction tapAction;
    KisShortcutMatcher matcher;
    const auto add = [&matcher](RecordingInputAction *action, KisTouchGestureType type) {
        auto *shortcut = new KisTouchShortcut(action, 1, type);
        shortcut->setMinimumTouchPoints(3);
        shortcut->setMaximumTouchPoints(3);
        matcher.addShortcut(shortcut);
    };
    add(&scrubAction, KisTouchGestureType::Scrub);
    add(&swipeAction, KisTouchGestureType::SwipeDown);
    add(&tapAction, KisTouchGestureType::Tap);
    matcher.enterEvent();

    int eventsBefore = 0;
    const auto send = [&](const QVector<QPointF> &path) {
        for (int step = 0; step <= path.size(); ++step) {
            const bool last = step == path.size();
            const QPointF offset = path[qMin(step, path.size() - 1)];
            QList<QEventPoint> points;
            for (int i = 0; i < 3; ++i) {
                const QPointF start(100 + 80 * i, 300);
                QEventPoint point(i,
                                  last ? QEventPoint::Released : step ? QEventPoint::Updated : QEventPoint::Pressed,
                                  start + offset,
                                  start + offset);
                QMutableEventPoint::setPosition(point, start + offset);
                QMutableEventPoint::setGlobalPressPosition(point, start);
                points.append(point);
            }
            QTouchEvent event(last ? QEvent::TouchEnd : step ? QEvent::TouchUpdate : QEvent::TouchBegin,
                              nullptr, Qt::NoModifier, points);
            if (last) {
                matcher.touchEndEvent(&event);
            } else if (step) {
                matcher.touchUpdateEvent(&event);
                QCOMPARE(scrubAction.events.size() + swipeAction.events.size(), eventsBefore);
            } else {
                eventsBefore = scrubAction.events.size() + swipeAction.events.size();
                matcher.touchBeginEvent(&event);
            }
        }
    };

    send({{0, 0}, {40, 0}, {80, 0}, {40, 0}, {0, 0}, {40, 0}, {80, 0}});
    QCOMPARE(scrubAction.events.count(QStringLiteral("begin:1")), 1);
    QCOMPARE(swipeAction.events, QStringList());

    send({{0, 0}, {0, 40}, {0, 80}, {0, 120}});
    QCOMPARE(scrubAction.events.count(QStringLiteral("begin:1")), 1);
    QCOMPARE(swipeAction.events.count(QStringLiteral("begin:1")), 1);

    QTouchEvent strayEnd = touchEvent(QEvent::TouchEnd, 1);
    matcher.touchEndEvent(&strayEnd);
    QCOMPARE(swipeAction.events.count(QStringLiteral("begin:1")), 1);

    send({{0, 0}, {40, 40}, {80, 80}});
    QCOMPARE(scrubAction.events.count(QStringLiteral("begin:1")), 1);
    QCOMPARE(swipeAction.events.count(QStringLiteral("begin:1")), 1);
    QCOMPARE(tapAction.events, QStringList());
}

void TestInputShortcutMatcher::replaysNativeGestureLifecycle()
{
    RecordingInputAction action;
    std::unique_ptr<KisNativeGestureShortcut> shortcut(
        new KisNativeGestureShortcut(&action, 23, Qt::ZoomNativeGesture));
    KisShortcutMatcher matcher;
    matcher.addShortcut(shortcut.get());
    matcher.enterEvent();
    QNativeGestureEvent begin = nativeGestureEvent(Qt::BeginNativeGesture);
    QNativeGestureEvent zoom = nativeGestureEvent(Qt::ZoomNativeGesture);
    QNativeGestureEvent rotate = nativeGestureEvent(Qt::RotateNativeGesture);

    QVERIFY(matcher.nativeGestureBeginEvent(&begin));
    QVERIFY(!matcher.supportsHiResInputEvents());
    QVERIFY(matcher.nativeGestureEvent(&zoom));
    QVERIFY(matcher.hasRunningShortcut());
    QVERIFY(matcher.supportsHiResInputEvents());
    QVERIFY(matcher.nativeGestureEvent(&zoom));
    QVERIFY(matcher.nativeGestureEndEvent(&rotate));
    QVERIFY(!matcher.hasRunningShortcut());
    QVERIFY(!matcher.supportsHiResInputEvents());
    QCOMPARE(action.events,
             QStringList({QStringLiteral("activate:23"),
                          QStringLiteral("begin:23"),
                          QStringLiteral("input"),
                          QStringLiteral("end"),
                          QStringLiteral("deactivate:23")}));
}

QTEST_GUILESS_MAIN(TestInputShortcutMatcher)

#include "TestInputShortcutMatcher.moc"
