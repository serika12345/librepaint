/* This file is part of the KDE project
 *
 *  SPDX-FileCopyrightText: 2012 Arjen Hiemstra <ahiemstra@heimr.nl>
 *  SPDX-FileCopyrightText: 2015 Michael Abrahams <miabraha@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KisLatencyProbe.h>
#include <KisL1Switches.h>
#include <KisStrokeRecorder.h>
#include "kis_input_manager.h"
#include "KisQStringListFwd.h"
#include "KoIntegerMaths.h"
#include "kis_assert.h"

#include "wintab/KisWintabPacketPeeker.h"
#include "KisWindowsPointerTimes.h"

#include <KisMpl.h>
#include <QApplication>
#include <QCursor>
#include <QPointingDevice>
#include <QQueue>
#include <QTouchEvent>
#include <QWidget>
#include <algorithm>
#include <memory>
#include <optional>
#include <kis_debug.h>
#include <klocalizedstring.h>

#include <KoToolManager.h>
#include <KoPointerEvent.h>
#include <KoCanvasBase.h>
#include <KisToolCanvas.h>
#include <QtGlobal>
#include <qlist.h>
#include <qnamespace.h>
#include <qnumeric.h>
#include <qobjectdefs.h>
#include <qpair.h>
#include <type_traits>
#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
#include <KoInputDevice.h>
#endif

#include "kis_tool_proxy.h"

#include "kis_input_config.h"

#include "kis_abstract_input_action.h"
#include "input/ui/KisPopupWidgetInterface.h"

#include "kis_shortcut_matcher.h"
#include "kis_stroke_shortcut.h"
#include "kis_single_action_shortcut.h"
#include "kis_touch_shortcut.h"

#include "kis_input_profile.h"
#include "kis_input_profile_manager.h"

#include <input/ui/kis_tablet_debugger.h>
#include <kis_signal_compressor.h>

#include "kis_extended_modifiers_mapper.h"
#include "kis_canvas_enter_leave_guard.h"
#include "kis_input_manager_p.h"
#include "kis_algebra_2d.h"

#ifdef Q_OS_WIN
#include "KisWindowsPointerEventFilter.h"
#endif


template <typename T>
uint qHash(QPointer<T> value) {
    return reinterpret_cast<quintptr>(value.data());
}

KisInputManager::KisInputManager(QObject *parent)
    : QObject(parent), d(new Private(this))
{
    d->setupActions();

    reloadSettings();

    connect(KoToolManager::instance(), SIGNAL(aboutToChangeTool(KoCanvasController*)), SLOT(slotAboutToChangeTool()));
    connect(KoToolManager::instance(), SIGNAL(changedTool(KoCanvasController*)), SLOT(slotToolChanged()));
    connect(KoToolManager::instance(), SIGNAL(textModeChanged(bool)), SLOT(slotTextModeChanged()));
    connect(&d->moveEventCompressor, SIGNAL(timeout()), SLOT(slotCompressedMoveEvent()));


    QApplication::instance()->
            installEventFilter(new Private::ProximityNotifier(d, this));

    // on macos global Monitor listen to keypresses when krita is not in focus
    // and local monitor listen presses when krita is in focus.
#ifdef Q_OS_MACOS
    KisExtendedModifiersMapper::setLocalMonitor(true, &d->matcher);
#endif
}

KisInputManager::~KisInputManager()
{
#ifdef Q_OS_MACOS
    KisExtendedModifiersMapper::setLocalMonitor(false);
#endif
    delete d;
}

void KisInputManager::registerPopupWidget(KisPopupWidgetInterface *popupWidget)
{
    if (!popupWidget || d->popupWidget == popupWidget) {
        return;
    }

    if (d->popupWidget) {
        deregisterPopupWidget();
    }

    d->popupWidget = popupWidget;

    // FUNKY!
    auto popupObject = dynamic_cast<QObject*>(d->popupWidget);
    KIS_ASSERT(popupObject);
    connect(popupObject,
            SIGNAL(finished()),
            this,
            SLOT(deregisterPopupWidget()),
            Qt::UniqueConnection);
}

void KisInputManager::deregisterPopupWidget()
{
    KisPopupWidgetInterface *popupWidget = d->popupWidget;
    if (!popupWidget) {
        return;
    }

    d->popupWidget = nullptr;

    // FUNKY!
    auto popupObject = dynamic_cast<QObject*>(popupWidget);
    KIS_ASSERT(popupObject);
    if (popupObject) {
        disconnect(popupObject, nullptr, this, nullptr); // Disconnect all.
    }

    if (popupWidget->onScreen()) {
        popupWidget->dismiss();
    }
}

void KisInputManager::reloadSettings()
{
#ifdef Q_OS_WIN
    d->ignoreHighFunctionKeys = KisInputConfig(true).ignoreHighFunctionKeys();
    d->fixShortcutMatcherModifiersState();
#endif
}

void KisInputManager::slotTouchHoldTriggered()
{
    d->cancelTouchHoldTimer();
    d->clearBufferedTouchEvents();
    KIS_SAFE_ASSERT_RECOVER_RETURN(d->originatingTouchBeginEvent);
    if (d->matcher.touchHoldBeginEvent(static_cast<QTouchEvent *>(d->originatingTouchBeginEvent.data()))) {
        d->touchHasBlockedPressEvents = true;
    }
}


void KisInputManager::slotMultiTouchHoldTriggered()
{
    auto *touchEvent = static_cast<QTouchEvent *>(d->multiTouchHoldEvent.data());
    KIS_SAFE_ASSERT_RECOVER_RETURN(touchEvent);

    // A palm that rests beside the pen is no gesture.
    if (d->tabletInProximity || d->touchStrokeStarted || d->matcher.hasRunningShortcut()) {
        return;
    }

    KisAbstractInputAction::setInputManager(this);
    if (d->matcher.touchHoldBeginEvent(touchEvent)) {
        d->touchHasBlockedPressEvents = true;
    }
}

void KisInputManager::toggleTabletLogger()
{
    KisTabletDebugger::instance()->toggleDebugging();
}

void KisInputManager::attachPriorityEventFilter(QObject *filter, int priority)
{
    Private::PriorityList::iterator begin = d->priorityEventFilter.begin();
    Private::PriorityList::iterator it = begin;
    Private::PriorityList::iterator end = d->priorityEventFilter.end();

    it = std::find_if(begin, end,
                      kismpl::mem_equal_to(&Private::PriorityPair::second, filter));

    if (it != end) return;

    it = std::find_if(begin, end,
                      kismpl::mem_greater(&Private::PriorityPair::first, priority));

    d->priorityEventFilter.insert(it, qMakePair(priority, filter));
    d->priorityEventFilterSeqNo++;
}

void KisInputManager::detachPriorityEventFilter(QObject *filter)
{
    Private::PriorityList::iterator it = d->priorityEventFilter.begin();
    Private::PriorityList::iterator end = d->priorityEventFilter.end();

    it = std::find_if(it, end,
                      kismpl::mem_equal_to(&Private::PriorityPair::second, filter));

    if (it != end) {
        d->priorityEventFilter.erase(it);
    }
}

void KisInputManager::setupAsEventFilter(QObject *receiver)
{
    if (d->eventsReceiver) {
        d->eventsReceiver->removeEventFilter(this);
    }

    d->eventsReceiver = receiver;

    if (d->eventsReceiver) {
        d->eventsReceiver->installEventFilter(this);
    }

#ifdef Q_OS_WIN
    if (KisWindowsPointerEventFilter *windowsPointerFilter =
            KisWindowsPointerEventFilter::instance()) {
        windowsPointerFilter->setCanvas(this, qobject_cast<QWidget *>(receiver));
    }
#endif
}

bool KisInputManager::notifyNonClientPointer(bool insideCanvas)
{
#ifdef Q_OS_ANDROID
    Q_UNUSED(insideCanvas);
    return false;
#else
    return d->handleNonClientPointer(insideCanvas);
#endif
}

#if defined (__clang__)
#pragma GCC diagnostic ignored "-Wswitch"
#endif

bool KisInputManager::eventFilter(QObject* object, QEvent* event)
{
    if (object != d->eventsReceiver) return false;

    // Record the input events of a stroke for the replay in the prediction
    // evaluation. The call only observes the event: the event, the return
    // value and the order of the handling stay the same. The recorder is off
    // unless LIBREPAINT_STROKE_RECORD names a file.
    if (KisStrokeRecorder::enabled()) {
        KisStrokeRecordSample sample;
        sample.monotonicNs = KisLatencyProbe::monotonicNowNanos();
        bool recorded = true;

        switch (event->type()) {
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease:
        case QEvent::TabletEnterProximity:
        case QEvent::TabletLeaveProximity: {
            QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
            switch (event->type()) {
            case QEvent::TabletPress: sample.kind = KisStrokeRecordKind::TabletPress; break;
            case QEvent::TabletMove: sample.kind = KisStrokeRecordKind::TabletMove; break;
            case QEvent::TabletRelease: sample.kind = KisStrokeRecordKind::TabletRelease; break;
            case QEvent::TabletEnterProximity: sample.kind = KisStrokeRecordKind::TabletEnterProximity; break;
            default: sample.kind = KisStrokeRecordKind::TabletLeaveProximity; break;
            }
            sample.eventMs = qint64(tabletEvent->timestamp());
            sample.x = tabletEvent->position().x();
            sample.y = tabletEvent->position().y();
            sample.pressure = tabletEvent->pressure();
            sample.xTilt = tabletEvent->xTilt();
            sample.yTilt = tabletEvent->yTilt();
            sample.rotation = tabletEvent->rotation();
            sample.tangentialPressure = tabletEvent->tangentialPressure();
            sample.buttons = int(tabletEvent->buttons());
            sample.pointerType = int(tabletEvent->pointerType());
            sample.deviceType = int(tabletEvent->deviceType());
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
        case QEvent::MouseButtonRelease: {
            QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);
            switch (event->type()) {
            case QEvent::MouseButtonPress: sample.kind = KisStrokeRecordKind::MousePress; break;
            case QEvent::MouseMove: sample.kind = KisStrokeRecordKind::MouseMove; break;
            default: sample.kind = KisStrokeRecordKind::MouseRelease; break;
            }
            sample.eventMs = qint64(mouseEvent->timestamp());
            sample.x = mouseEvent->position().x();
            sample.y = mouseEvent->position().y();
            sample.buttons = int(mouseEvent->buttons());
            break;
        }
        default:
            recorded = false;
            break;
        }

        if (recorded) {
            if (QWidget *widget = qobject_cast<QWidget *>(object)) {
                const QSize size = widget->size();
                KisStrokeRecorder::setViewInfo(size.width(), size.height(),
                                               widget->devicePixelRatioF());
            }
            // Neither the canvas zoom nor the brush size is reachable from
            // the input manager, so the record keeps them at 0.
            KisStrokeRecorder::setCanvasInfo(0.0, 0.0);
            KisStrokeRecorder::record(sample);
        }
    }

    /**
     * Report the fingers on the canvas while an input action is already
     * running, for example a finger tapping the canvas while the user paints
     * with a stylus. Touch events are suppressed in that state, so the
     * notification has to happen before the suppression check. The active
     * tool decides whether the touch carries a meaning.
     */
    if ((event->type() == QEvent::TouchBegin || event->type() == QEvent::TouchUpdate
         || event->type() == QEvent::TouchEnd || event->type() == QEvent::TouchCancel)
        && d->notifyTouchDuringStroke(static_cast<QTouchEvent *>(event))) {
        event->accept();
        return true;
    }

    if (d->filterSuppressedEvent(event)) return false;

    // Q4 stage 4 (fork commit 051139ed72): official Qt scales the Wintab
    // packet to the virtual desktop. The peeker holds the position the
    // driver's tablet range produces, keyed by the packet time that Qt keeps
    // on the event. Only the position changes; pressure, tilt, buttons and
    // the device stay as Qt delivered them.
    std::unique_ptr<QTabletEvent> correctedTabletEvent;
    std::unique_ptr<QTabletEvent> retimedTabletEvent;
    std::optional<KoPointerEvent::SpontaneousEventRegistration> transferredRegistration;
    if (event->type() == QEvent::TabletPress ||
        event->type() == QEvent::TabletMove ||
        event->type() == QEvent::TabletRelease) {

        if (KisWintabPacketPeeker *peeker = KisWintabPacketPeeker::instance()) {
            correctedTabletEvent = peeker->correctedTabletEvent(
                *static_cast<QTabletEvent *>(event), QCursor::pos());
            if (correctedTabletEvent) {
                const bool registered =
                    KoPointerEvent::SpontaneousEventRegistration::isRegistered(event);
                event = correctedTabletEvent.get();
                if (registered) {
                    transferredRegistration.emplace(event);
                }
            }
        }

        // msg.time only moves with the system timer, so several samples of a
        // fast pen arrive with the same time. Windows reports the time of
        // every sample in a performance count; the filter keeps them and the
        // event gets the time of its own sample here.
        bool retimed = false;
        qint64 retimedDeltaMs = 0;

        if (KisWindowsPointerTimes *times = KisWindowsPointerTimes::instance()) {
            QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
            const quint64 originalTimestamp = tabletEvent->timestamp();
            quint64 timestampMs = 0;

            if (times->take(originalTimestamp, tabletEvent->globalPosition(),
                            &timestampMs)) {
                retimedTabletEvent.reset(tabletEvent->clone());
                if (retimedTabletEvent) {
                    retimedTabletEvent->setTimestamp(timestampMs);
                    const bool registered =
                        KoPointerEvent::SpontaneousEventRegistration::isRegistered(event);
                    if (registered) {
                        transferredRegistration.reset();
                        transferredRegistration.emplace(retimedTabletEvent.get());
                    }
                    event = retimedTabletEvent.get();
                    retimed = true;
                    retimedDeltaMs = qint64(timestampMs) - qint64(originalTimestamp);
                }
            }
        }

        KisLatencyProbe::mark("pointer_time", retimed ? 1 : 0, 0,
                              retimed ? retimedDeltaMs : 0);

#ifdef Q_OS_ANDROID
        // Qt's Android plugin passes MotionEvent.getEventTime() (milliseconds,
        // CLOCK_MONOTONIC) to handleTabletEvent; QTabletEvent::timestamp()
        // carries that kernel event time. MainActivity recorded the same
        // event's getEventTimeNanos() before Qt received it, so use that
        // nanosecond time when it is available. The mark's own time is the
        // delivery time, so the analyzer can split input delivery from the
        // app path.
        {
            const QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
            if (tabletEvent->buttons() != Qt::NoButton) {
                const qint64 timestampMs = qint64(tabletEvent->timestamp());
                qint64 eventTimeNanos = KisLatencyProbe::takeAndroidTouchEventTimeNanos(timestampMs);
                if (eventTimeNanos <= 0) {
                    eventTimeNanos = timestampMs * 1000000;
                }
                KisLatencyProbe::mark("android_ink_input",
                                      tabletEvent->position().x(),
                                      tabletEvent->position().y(),
                                      eventTimeNanos);
                KisLatencyProbe::AndroidInkContactInput contactInput;
                contactInput.x = tabletEvent->position().x();
                contactInput.y = tabletEvent->position().y();
                contactInput.kernelTimeNanos = eventTimeNanos;
                KisLatencyProbe::recordAndroidInkContactInput(contactInput);
                if (event->type() == QEvent::TabletPress) {
                    const QPointingDevice *device = tabletEvent->pointingDevice();
                    KisLatencyProbe::mark("android_ink_device", tabletEvent->uniqueId(),
                                          device ? device->uniqueId().numericId() : -1,
                                          device ? int(device->pointerType()) : -1);
                }
            }
        }
#endif
    }

    if (!d->matcher.hasRunningShortcut()) {

        int savedPriorityEventFilterSeqNo = d->priorityEventFilterSeqNo;

        for (auto it = d->priorityEventFilter.begin(); it != d->priorityEventFilter.end(); /*noop*/) {
            const QPointer<QObject> &filter = it->second;

            if (filter.isNull()) {
                it = d->priorityEventFilter.erase(it);

                d->priorityEventFilterSeqNo++;
                savedPriorityEventFilterSeqNo++;
                continue;
            }

            if (filter->eventFilter(object, event)) return true;

            /**
             * If the filter removed itself from the filters list or
             * added something there, just exit the loop
             */
            if (d->priorityEventFilterSeqNo != savedPriorityEventFilterSeqNo) {
                return true;
            }

            ++it;
        }

        // KoToolProxy needs to pre-process some events to ensure the
        // global shortcuts (not the input manager's ones) are not
        // executed, in particular, this line will accept events when the
        // tool is in text editing, preventing shortcut triggering
        if (d->toolProxy) {
            d->toolProxy->processEvent(event);
        }
    }

    // Continue with the actual switch statement...
    return eventFilterImpl(event);
}

template <class Event>
bool KisInputManager::compressMoveEventCommon(Event *event)
{
    /**
     * We construct a copy of this event object, so we must ensure it
     * has a correct type.
     */
    static_assert(std::is_same<Event, QMouseEvent>::value ||
                  std::is_same<Event, QTabletEvent>::value ||
                  std::is_same<Event, QTouchEvent>::value,
                  "event should be a mouse or a tablet event");


    bool retval = false;

    /**
     * Compress the events if the tool doesn't need high resolution input
     */
    if ((event->type() == QEvent::MouseMove ||
         event->type() == QEvent::TabletMove ||
         event->type() == QEvent::TouchUpdate) &&
            (d->matcher.compressesMoveEvents() ||
             d->testingCompressBrushEvents) &&
            // H5 (hover event decimation): hover moves are dispatched
            // immediately by the condition above. The compression stays for
            // a running action that does not consume hi-res input, because
            // Krita added it for BUG:327581 (the warp transform on Windows
            // blocked when every tablet move was processed). Freehand paint
            // already bypassed it through supportsHiResInputEvents, so the
            // ink path is unchanged. LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION
            // is for the L1 measurements only; KisL1Switches.h owns the
            // removal condition.
            !KisL1Switches::disableMoveCompression()) {
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        KoPointerEvent::copyQtPointerEvent(event, d->compressedMoveEvent);
#else
        d->compressedMoveEvent.reset(event->clone());
#endif
        d->moveEventCompressor.start();
        KisLatencyProbe::mark("move_compressed");

        /**
         * On Linux Qt eats the rest of unneeded events if we
         * ignore the first of the chunk of tablet events. So
         * generally we should never activate this feature. Only
         * for testing purposes!
         */
        if (d->testingAcceptCompressedTabletEvents) {
            event->setAccepted(true);
        }

        retval = true;
    } else {
        slotCompressedMoveEvent();
        retval = d->handleCompressedTabletEvent(event);
    }

    return retval;
}

bool shouldResetWheelDelta(QEvent * event)
{
    return
        event->type() == QEvent::FocusIn ||
        event->type() == QEvent::FocusOut ||
        event->type() == QEvent::MouseButtonPress ||
        event->type() == QEvent::MouseButtonRelease ||
        event->type() == QEvent::MouseButtonDblClick ||
        event->type() == QEvent::TabletPress ||
        event->type() == QEvent::TabletRelease ||
        event->type() == QEvent::Enter ||
        event->type() == QEvent::Leave ||
        event->type() == QEvent::TouchBegin ||
        event->type() == QEvent::TouchEnd ||
        event->type() == QEvent::TouchCancel ||
        event->type() == QEvent::NativeGesture;

}

bool KisInputManager::eventFilterImpl(QEvent * event)
{
    bool retval = false;

    // Record the focus and press events that decide whether a pen press can
    // start a stroke. In 2 of 8 official Qt Windows runs (2026-11-11) the
    // canvas stopped repainting after the first press, and the probe log could
    // not tell a lost focus from a press that never reached the tool.
    // x = event code, y = the active tool mode, extra bit 1 = the pointer is
    // inside the canvas, bit 2 = mouse events are blocked, bit 4 = the
    // shortcut matcher has seen the pointer enter, bit 8 = all actions are
    // suppressed, bit 16 = a popup widget is registered, bit 32 = the press
    // reached the matcher (recorded again just before the call).
    {
        int code = 0;
        switch (event->type()) {
        case QEvent::FocusIn: code = 1; break;
        case QEvent::FocusOut: code = 2; break;
        case QEvent::TabletPress: code = 3; break;
        case QEvent::TabletRelease: code = 4; break;
        case QEvent::MouseButtonPress: code = 5; break;
        case QEvent::MouseButtonRelease: code = 6; break;
        case QEvent::Enter: code = 7; break;
        case QEvent::Leave: code = 8; break;
        default: break;
        }
        if (code) {
            KisLatencyProbe::mark("qt_event", code,
                d->toolProxy ? d->toolProxy->activeToolMode() : -1,
                (d->containsPointer ? 1 : 0) |
                    (d->eventSuppressor.isBlockingMouseEvents() ? 2 : 0) |
                    (d->matcher.cursorEntered() ? 4 : 0) |
                    (d->matcher.suppressAllActions() ? 8 : 0) |
                    (d->popupWidget ? 16 : 0));
        }
    }

    // Try closing any open popup widget and
    // consume input if possible.
    if (d->popupWidget) {
        QEvent::Type type = event->type();

        if (type == QEvent::MouseButtonPress
         || type == QEvent::MouseButtonDblClick
         || type == QEvent::TabletPress
         || type == QEvent::TouchBegin
         || type == QEvent::NativeGesture) {
            bool wasVisible = d->popupWidget->onScreen();
            deregisterPopupWidget();

            if (wasVisible) {
                d->popupWasActive = true;
                event->setAccepted(true);
                return true; // Event consumed.
            }
        }
    }

    if (shouldResetWheelDelta(event)) {
        d->accumulatedScrollDelta = 0;
    }

    if (event->type() == QEvent::MouseMove ||
        event->type() == QEvent::MouseButtonPress ||
        event->type() == QEvent::MouseButtonRelease ||
        event->type() == QEvent::TabletMove ||
        event->type() == QEvent::TabletPress ||
        event->type() == QEvent::TabletRelease ||
        event->type() == QEvent::Wheel) {

        /**
         * When Krita (as an application) has no input focus, we cannot
         * handle key events. But at the same time, when the user hovers
         * Krita canvas, we should still show him the correct cursor.
         *
         * So here we just add a simple workaround to resync shortcut
         * matcher's state at least against the basic modifiers, like
         * Shift, Control and Alt.
         */
        QWidget *receivingWidget = dynamic_cast<QWidget*>(d->eventsReceiver);
        if (receivingWidget && !receivingWidget->hasFocus()) {
            d->fixShortcutMatcherModifiersState();
        } else {
            /**
             * On Windows, when the user presses some global window manager shortcuts,
             * e.g. Alt+Space (to show window title menu), events for these key presses
             * and releases are not delivered (see bug 424319). This code is a workaround
             * for this problem. It checks consistency of standard modifiers and resets
             * shortcut's matcher state in case of a trouble.
             */
            QInputEvent *inputEvent = static_cast<QInputEvent*>(event);
            if (event->type() != QEvent::ShortcutOverride &&
                !d->matcher.sanityCheckModifiersCorrectness(inputEvent->modifiers())) {

                d->fixShortcutMatcherModifiersState();
            } else if (d->matcher.hasPolledKeys()) {
                /**
                 * Re-check the native platform key API against keys we are unsure about,
                 * and fix them in case they now show as released.
                 *
                 * The other part of the fix is placed in the handler of ShortcutOverride,
                 * because it needs a custom set of the presset keys.
                 */
                d->fixShortcutMatcherModifiersState();
            }
        }
    }

    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick: {
        d->debugEvent<QMouseEvent, true>(event);
        if (d->touchHasBlockedPressEvents) break;

        QMouseEvent *mouseEvent = static_cast<QMouseEvent*>(event);

        if (d->popupWidget) {
            retval = true;
        } else {
            //Make sure the input actions know we are active.
            KisAbstractInputAction::setInputManager(this);
            retval = d->matcher.buttonPressed(mouseEvent->button(), mouseEvent);
        }
        //Reset signal compressor to prevent processing events before press late
        d->resetCompressor();
        event->setAccepted(retval);
        break;
    }
    case QEvent::MouseButtonRelease: {
        d->debugEvent<QMouseEvent, true>(event);
        if (d->touchHasBlockedPressEvents) break;

        QMouseEvent *mouseEvent = static_cast<QMouseEvent*>(event);
        retval = d->matcher.buttonReleased(mouseEvent->button(), mouseEvent);
        event->setAccepted(retval);
        break;
    }
    case QEvent::ShortcutOverride: {
        d->debugEvent<QKeyEvent, false>(event);
        QKeyEvent *keyEvent = static_cast<QKeyEvent*>(event);

        Qt::Key key = KisExtendedModifiersMapper::workaroundShiftAltMetaHell(keyEvent);

        /** See a comment in the handler of KeyRelease event for
         * shouldSynchronizeOnNextKeyPress explanation
         *
         * There is also a case when Krita gets focus via Win+1 key, then
         * the polled key '1' gets into the matcher, but OS does not deliver any
         * signals for it (see bug 451424)
         */
        if (d->shouldSynchronizeOnNextKeyPress || d->matcher.hasPolledKeys()) {
            QVector<Qt::Key> guessedKeys;
            KisExtendedModifiersMapper mapper;
            Qt::KeyboardModifiers modifiers = mapper.queryStandardModifiers();
            Q_FOREACH (Qt::Key key, mapper.queryExtendedModifiers()) {
                QKeyEvent kevent(QEvent::ShortcutOverride, key, modifiers);
                guessedKeys << KisExtendedModifiersMapper::workaroundShiftAltMetaHell(&kevent);
            }

            if (!d->matcher.debugPressedKeys().contains(key)) {
                guessedKeys.removeOne(key);
            }

            d->fixShortcutMatcherModifiersState(guessedKeys, modifiers);
            d->shouldSynchronizeOnNextKeyPress = false;
        }

        if (!keyEvent->isAutoRepeat()) {
            retval = d->matcher.keyPressed(key);
        } else {
            retval = d->matcher.autoRepeatedKeyPressed(key);
        }

        // In case we matched a shortcut we should accept the event to
        // notify Qt that it shouldn't try to trigger its partially matched
        // shortcuts.
        if (retval) {
            keyEvent->setAccepted(true);
        }

        break;
    }
    case QEvent::KeyRelease: {
        d->debugEvent<QKeyEvent, false>(event);
        QKeyEvent *keyEvent = static_cast<QKeyEvent*>(event);

        if (!keyEvent->isAutoRepeat()) {
            Qt::Key key = KisExtendedModifiersMapper::workaroundShiftAltMetaHell(keyEvent);
            retval = d->matcher.keyReleased(key);

            /**
             * On some systems Qt fails to generate a correct
             * sequence of events when the user releases a
             * modifier key while some other key is pressed.
             *
             * In such cases Qt doesn't understand that the key
             * has changed its name in the meantime and sends
             * incorrect key-release event for it (or an auto-
             * repeated key-release/key-press pair).
             *
             * Example (on en-US keyboard):
             *
             * 1) Press Shift (Key_Shift-press is delivered)
             * 2) Press '2' (Key_At-press is delivered)
             * 3) Release Shift (Key_Shift-release is delivered)
             * 4) Release '2' (Key_2-release is delivered,
             *                 which is unbalanced)
             *
             * The same issue happens with non-latin keyboards,
             * where Qt does auto-key-replace routines when
             * Control modifier is pressed.
             *
             * https://bugs.kde.org/show_bug.cgi?id=454256
             * https://bugreports.qt.io/browse/QTBUG-103868
             */

            if (d->useUnbalancedKeyPressEventWorkaround &&
                !d->matcher.debugPressedKeys().isEmpty() &&
                (key == Qt::Key_Shift || key == Qt::Key_Alt ||
                 key == Qt::Key_Control || key == Qt::Key_Meta)) {

                d->shouldSynchronizeOnNextKeyPress = true;
            }
        }
        break;
    }
    case QEvent::MouseMove: {
        d->debugEvent<QMouseEvent, true>(event);

        QMouseEvent *mouseEvent = static_cast<QMouseEvent*>(event);
        KisLatencyProbe::mark("qt_mouse_move", mouseEvent->position().x(), mouseEvent->position().y(), int(mouseEvent->buttons()));
        retval = compressMoveEventCommon(mouseEvent);

        break;
    }
    case QEvent::Wheel: {
        d->debugEvent<QWheelEvent, false>(event);
        QWheelEvent *wheelEvent = static_cast<QWheelEvent*>(event);

#ifdef Q_OS_MACOS
        // Some QT wheel events are actually touch pad pan events. From the QT docs:
        // "Wheel events are generated for both mouse wheels and trackpad scroll gestures."

        // We differentiate between touchpad events and real mouse wheels by inspecting the
        // event source.

        if (wheelEvent->source() == Qt::MouseEventSource::MouseEventSynthesizedBySystem) {
            KisAbstractInputAction::setInputManager(this);
            retval = d->matcher.wheelEvent(KisSingleActionShortcut::WheelTrackpad, wheelEvent);
            break;
        }
#endif

        d->accumulatedScrollDelta += wheelEvent->angleDelta().y();
        KisSingleActionShortcut::WheelAction action;

        /**
         * Ignore delta 0 events on OSX, since they are triggered by tablet
         * proximity when using Wacom devices.
         */
#ifdef Q_OS_MACOS
        if (wheelEvent->angleDelta().isNull()) {
            retval = true;
            break;
        }
#endif

        if (wheelEvent->angleDelta().x() < 0) {
            action = KisSingleActionShortcut::WheelRight;
        } else if (wheelEvent->angleDelta().x() >0) {
            action = KisSingleActionShortcut::WheelLeft;
        }

        if (wheelEvent->angleDelta().y() < 0) {
            action = KisSingleActionShortcut::WheelDown;
        } else if (wheelEvent->angleDelta().y() > 0) {
            action = KisSingleActionShortcut::WheelUp;
        }

        bool wasScrolled = false;

        while (qAbs(d->accumulatedScrollDelta) >= QWheelEvent::DefaultDeltasPerStep) {
            //Make sure the input actions know we are active.
            KisAbstractInputAction::setInputManager(this);
            retval = d->matcher.wheelEvent(action, wheelEvent);
            d->accumulatedScrollDelta -=
                KisAlgebra2D::signPZ(d->accumulatedScrollDelta) *
                QWheelEvent::DefaultDeltasPerStep;
            wasScrolled = true;
        }

        if (wasScrolled) {
            d->accumulatedScrollDelta = 0;
        }

        retval = !wasScrolled;
        break;
    }
#ifndef Q_OS_ANDROID
    case QEvent::Enter:
        d->debugEvent<QEvent, false>(event);
        //Make sure the input actions know we are active.
        KisAbstractInputAction::setInputManager(this);
        if (!d->containsPointer) {
            d->containsPointer = true;

            d->allowMouseEvents();
            d->touchHasBlockedPressEvents = false;
        }
        d->matcher.enterEvent();
        break;
    case QEvent::Leave:
        d->debugEvent<QEvent, false>(event);

        // Qt on Windows sends an unbalanced Leave when the stylus enters
        // (df3a678309), after the last finger of a touch sequence leaves
        // (c132390390), and when an accepted tablet event does not synthesize
        // mouse events (41adadd8db). Keep the canvas entered while the stylus
        // is pressed, a finger is down, or the cursor is still over the
        // canvas; confirm a real leave otherwise.
        if (!d->shouldIgnoreCanvasLeave()) {
            d->confirmCanvasLeave();
        }
        break;
#endif
    case QEvent::FocusIn:
        d->debugEvent<QEvent, false>(event);
        KisAbstractInputAction::setInputManager(this);

        d->fixShortcutMatcherModifiersState();
        d->matcher.reinitializeButtons();

        d->allowMouseEvents();
        break;

    case QEvent::FocusOut: {
        d->debugEvent<QEvent, false>(event);
        KisAbstractInputAction::setInputManager(this);

        QPointF currentLocalPos =
                canvas()->canvasWidget()->mapFromGlobal(QCursor::pos());

        d->matcher.lostFocusEvent(currentLocalPos);

        break;
    }
    case QEvent::TabletPress: {
        d->debugEvent<QTabletEvent, false>(event);
        QTabletEvent *tabletEvent = static_cast<QTabletEvent*>(event);

        d->setTabletInProximity(true);
        d->tabletPressed = true;

        {
            //Make sure the input actions know we are active.
            KisAbstractInputAction::setInputManager(this);

#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
            // Apple Pencil can press without a preceding hover/enter event, and
            // on Android the hover does not reach a canvas whose window lost the
            // focus to a control window. Switch to its CanvasData before the
            // matcher starts a stroke; switching from the mouse tool during
            // begin() would cancel that first stroke through the tool-change
            // signals.
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
            const qint64 uniqueId = tabletEvent->uniqueId();
#else
            const qint64 uniqueId = tabletEvent->pointingDevice()
                ? tabletEvent->pointingDevice()->uniqueId().numericId() : -1;
#endif
            const KoInputDevice inputDevice(
                KoInputDevice::convertDeviceType(tabletEvent),
                KoInputDevice::convertPointerType(tabletEvent),
                uniqueId);
            KoToolManager::instance()->switchInputDeviceRequested(inputDevice);
#endif

#ifndef Q_OS_ANDROID
            // A tablet press delivered to this event filter proves that the
            // pointer is inside the canvas. Qt sometimes drops the Enter event
            // (2026-11-11: 2 of 8 official Qt Windows runs stopped repainting
            // after the first press because the matcher never saw the pointer
            // enter), while the shortcut matcher requires it before enabling
            // the Tool Invocation action. Recover before the press; a run
            // where Enter arrived already has containsPointer set and takes
            // the same path as before. L1 experiment for the Q4 (official Qt)
            // preset; remove it once a measurement session of 10 runs shows no
            // stalled first press.
            d->synthesizeCanvasEnter();
#endif

            KisLatencyProbe::mark("qt_event", 3,
                d->toolProxy ? d->toolProxy->activeToolMode() : -1,
                (d->containsPointer ? 1 : 0) |
                    (d->eventSuppressor.isBlockingMouseEvents() ? 2 : 0) |
                    (d->matcher.cursorEntered() ? 4 : 0) |
                    (d->matcher.suppressAllActions() ? 8 : 0) |
                    (d->popupWidget ? 16 : 0) |
                    32);

            retval = d->matcher.buttonPressed(tabletEvent->button(), tabletEvent);
        }

        event->setAccepted(true);
        retval = true;
        d->blockMouseEvents();
        d->startBlockingTouch();
        //Reset signal compressor to prevent processing events before press late
        d->resetCompressor();


#if defined Q_OS_LINUX
        // remove this hack when this patch is integrated:
        // https://codereview.qt-project.org/#/c/255384/
        event->setAccepted(false);
        d->eatOneMousePress();
#elif defined Q_OS_WIN32
        /**
         * Windows is the only platform that synthesizes mouse events for
         * the tablet on OS-level, that is, even when we accept the event
         */
        d->eatOneMousePress();
#endif

        break;
    }
    case QEvent::TabletMove: {
        d->debugEvent<QTabletEvent, false>(event);

        d->setTabletInProximity(true);
        // A tablet move proves that the pointer is inside the canvas even when
        // Qt dropped the Enter event. Synthesize the Enter for the hover the
        // same way as for the press (41adadd8db with public Qt events).
        d->synthesizeCanvasEnter();
        if (d->toolProxy) {
            d->toolProxy->setHoverOutlineVisible(true);
        }

        QTabletEvent *tabletEvent = static_cast<QTabletEvent*>(event);
        KisLatencyProbe::mark("qt_tablet_move", tabletEvent->position().x(), tabletEvent->position().y(), int(tabletEvent->buttons()));
        retval = compressMoveEventCommon(tabletEvent);

        if (d->tabletLatencyTracker) {
            d->tabletLatencyTracker->push(tabletEvent->timestamp());
        }

        /**
         * The flow of tablet events means the tablet is in the
         * proximity area, so activate it even when the
         * TabletEnterProximity event was missed (may happen when
         * changing focus of the window with tablet in the proximity
         * area)
         */
        d->blockMouseEvents();

#if defined Q_OS_LINUX
        // remove this hack when this patch is integrated:
        // https://codereview.qt-project.org/#/c/255384/
#if defined Q_OS_ANDROID
        const bool isAndroid = true;
#else
        const bool isAndroid = false;
#endif
        event->setAccepted(!KisInputManagerDetail::leavesTabletMoveUnaccepted(
            true, isAndroid, d->tabletPressed));
#endif

        break;
    }
    case QEvent::TabletRelease: {
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
        d->allowMouseEvents();
#endif
        d->tabletPressed = false;
        d->stopBlockingTouch();
        d->debugEvent<QTabletEvent, false>(event);

        QTabletEvent *tabletEvent = static_cast<QTabletEvent*>(event);
        retval = d->matcher.buttonReleased(tabletEvent->button(), tabletEvent);
        retval = true;
        event->setAccepted(true);

#if defined Q_OS_LINUX
        // remove this hack when this patch is integrated:
        // https://codereview.qt-project.org/#/c/255384/
        event->setAccepted(false);
#endif

        break;
    }

    case QEvent::TouchBegin:
    {
        d->debugEvent<QTouchEvent, false>(event);
        d->touchActive = true;
        // A finger brings no Enter event, and on iPadOS it does not move
        // QCursor::pos(), so the end of the last touch may have counted as a
        // leave. The matcher starts no stroke before the pointer enters.
        d->synthesizeCanvasEnter();
        // The popup was dismissed in previous TouchBegin->TouchEnd sequence. We now have a new TouchBegin.
        d->popupWasActive = false;
        if (startTouch(retval)) {
            QTouchEvent *touchEvent = static_cast<QTouchEvent *>(event);
            KisAbstractInputAction::setInputManager(this);
            d->lastPointCount = touchEvent->touchPoints().size();
            d->startingPos = touchEvent->touchPoints().at(0).pos();
            d->previousPos = d->startingPos;
            d->touchStrokeBlocked = d->lastPointCount > 1;
            d->cancelMultiTouchHold();
            d->updateMultiTouchHold(touchEvent);
            // we don't want to lose this event
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
            KoPointerEvent::copyQtPointerEvent(touchEvent, d->originatingTouchBeginEvent);
#else
            d->originatingTouchBeginEvent.reset(touchEvent->clone());
#endif

            // In the face of a touch and hold shortcut being present, we need
            // to disambiguate whether this is a touch being held or the user
            // is doing something else. For that purpose, we start buffering
            // received touch events until we can actually make a decision.
            d->clearBufferedTouchEvents();
            if (d->matcher.hasTouchHoldShortcut() && touchEvent->touchPoints().length() == 1) {
                d->bufferTouchEvent(touchEvent);
                d->restartTouchHoldTimer();
                retval = true;
            } else {
                d->cancelTouchHoldTimer();
                retval = handleTouchBegin(touchEvent);
            }

            KIS_SAFE_ASSERT_RECOVER(!d->touchStrokeStarted) {
                d->touchStrokeStarted = false;
            }
            d->resetCompressor();
            event->accept();
        }
        break;
    }

    case QEvent::TouchUpdate:
    {
        if (d->popupWasActive) {
            event->setAccepted(true);
            return true;
        }
        QTouchEvent *touchEvent = static_cast<QTouchEvent*>(event);
        d->debugEvent<QTouchEvent, false>(event);

        int eventPointCount = touchEvent->touchPoints().size();
        d->lastPointCount = eventPointCount;
        d->updateMultiTouchHold(touchEvent);
        if (!d->touchStrokeStarted && !d->touchStrokeBlocked) {
            d->touchStrokeBlocked = d->lastPointCount > 1;
        }

#ifdef Q_OS_MACOS
        int count = 0;
        Q_FOREACH (const QTouchEvent::TouchPoint &point, touchEvent->touchPoints()) {
            if (point.state() != Qt::TouchPointReleased) {
                count++;
            }
        }

        if (count < 2 && eventPointCount > count) {
            d->touchHasBlockedPressEvents = false;
            d->cancelTouchHoldTimer();
            retval = d->matcher.touchEndEvent(touchEvent);
        } else {
#endif
            // Touch hold shortcuts need to buffer events, see TouchBegin.
            if (touchHoldBufferUpdate(touchEvent)) {
                retval = true; // Event was buffered.
            } else {
                retval = handleTouchUpdate(touchEvent);
            }
#ifdef Q_OS_MACOS
        }
#endif
        // if the event isn't handled, Qt starts to send MouseEvents
        if (!KisInputConfig(true).disableTouchOnCanvas())
            retval = true;

        event->accept();
        break;
    }

    case QEvent::TouchEnd:
    {
        d->cancelTouchHoldTimer();
        d->cancelMultiTouchHold();
        d->flushBufferedTouchEvents();

        if (d->popupWasActive) {
            event->setAccepted(true);
            return true;
        }
        d->debugEvent<QTouchEvent, false>(event);
        QTouchEvent *touchEvent = static_cast<QTouchEvent*>(event);

        retval = d->matcher.touchEndEvent(touchEvent);
        if (d->touchStrokeStarted) {
            retval = d->matcher.buttonReleased(Qt::LeftButton, touchEvent);
            d->startingPos = {0, 0};
            d->previousPos = {0, 0};
            d->touchStrokeStarted = false; // stroke ended
        } else if (!d->touchStrokeBlocked
                   && !KisInputConfig(true).disableTouchOnCanvas() && !d->touchHasBlockedPressEvents
                   && touchEvent->touchPoints().count() == 1) {
            // If no stroke has been started while touch painting is enabled,
            // the user tapped with one finger, but didn't make any motion that
            // caused us to start a stroke. We produce a press and release in
            // response so that the tool responds to their input.
            d->matcher.buttonPressed(Qt::LeftButton, d->originatingTouchBeginEvent.data());
            d->matcher.buttonReleased(Qt::LeftButton, touchEvent);
        }

        endTouch();
        d->allowMouseEvents();
        d->touchStrokeBlocked = false;

        // The last finger is up. When it left the canvas, confirm the Leave
        // here; when it is still over the canvas, the Leave that Qt sends
        // after the touch sequence is ignored by shouldIgnoreCanvasLeave().
        if (!d->tabletInProximity && !d->pointerInsideCanvas()) {
            d->confirmCanvasLeave();
        }

        // if the event isn't handled, Qt starts to send MouseEvents
        if (!KisInputConfig(true).disableTouchOnCanvas())
            retval = true;

        event->accept();
        break;
    }
    case QEvent::TouchCancel:
    {
        // On some Android devices, such as Xiaomi Pads, the system always eats
        // multitouch inputs with more than two fingers, even if the user
        // disables all gestures related to them in their system settings or
        // uses the game boost mode that is supposed to disable gestures. So we
        // handle those inputs even when they are cancelled, if the user wants
        // to use it for a system gesture, they can disable the Krita shortcut.
#ifdef Q_OS_ANDROID
        bool ignoreCancel = d->lastPointCount > 2;
#else
        bool ignoreCancel = false;
#endif

        d->cancelTouchHoldTimer();
        d->cancelMultiTouchHold();
        if (ignoreCancel) {
            d->flushBufferedTouchEvents();
        } else {
            d->clearBufferedTouchEvents();
        }

        if (d->popupWasActive) {
            event->setAccepted(true);
            return true;
        }
        d->debugEvent<QTouchEvent, false>(event);
        endTouch();
        d->allowMouseEvents();
        if (!d->tabletInProximity && !d->pointerInsideCanvas()) {
            d->confirmCanvasLeave();
        }
        QTouchEvent *touchEvent = static_cast<QTouchEvent*>(event);
        if (ignoreCancel) {
            d->matcher.touchEndEvent(touchEvent);
        } else {
            d->matcher.touchCancelEvent(touchEvent);
        }
        // reset state
        d->lastPointCount = 0;
        d->startingPos = {0, 0};
        d->previousPos = {0, 0};
        d->touchStrokeStarted = false;
        d->touchStrokeBlocked = false;
        retval = true;
        event->accept();
        break;
    }

    case QEvent::NativeGesture:
    {
        QNativeGestureEvent *gevent = static_cast<QNativeGestureEvent*>(event);
        switch (gevent->gestureType()) {
            case Qt::BeginNativeGesture:
            {
                if (startTouch(retval)) {
                    KisAbstractInputAction::setInputManager(this);
                    retval = d->matcher.nativeGestureBeginEvent(gevent);
                    event->accept();
                }
                break;
            }
            case Qt::EndNativeGesture:
            {
                endTouch();
                retval = d->matcher.nativeGestureEndEvent(gevent);
                event->accept();
                break;
            }
            default:
            {
                KisAbstractInputAction::setInputManager(this);
                retval = d->matcher.nativeGestureEvent(gevent);
                event->accept();
                break;
            }
        }
        break;
    }

    default:
        break;
    }

    return !retval ? d->processUnhandledEvent(event) : true;
}

bool KisInputManager::startTouch(bool &retval)
{
    Q_UNUSED(retval);

    // Touch rejection: if touch is disabled on canvas, no need to block mouse press events
    if (KisInputConfig(true).disableTouchOnCanvas()) {
        d->eatOneMousePress();
    }

    return true;
}

void KisInputManager::endTouch()
{
    d->touchActive = false;
    d->touchHasBlockedPressEvents = false;
}

bool KisInputManager::touchHoldBufferUpdate(QTouchEvent *touchEvent)
{
    if (d->isPendingTouchHold()) {
        if (touchEvent->touchPoints().length() == 1 && d->isWithinTouchHoldSlopRange(touchEvent->touchPoints().at(0).pos())) {
            d->bufferTouchEvent(touchEvent);
            return true;
        } else {
            d->cancelTouchHoldTimer();
            d->flushBufferedTouchEvents();
        }
    }
    return false;
}

bool KisInputManager::handleTouchBegin(QTouchEvent *touchEvent)
{
    return d->matcher.touchBeginEvent(touchEvent);
}

bool KisInputManager::handleTouchUpdate(QTouchEvent *touchEvent)
{
    QPointF currentPos = touchEvent->touchPoints().at(0).pos();
    if (d->touchStrokeStarted
        || (!d->touchStrokeBlocked
            && !KisInputConfig(true).disableTouchOnCanvas() && !d->touchHasBlockedPressEvents
            && touchEvent->touchPoints().count() == 1 && touchEvent->touchPointStates() != Qt::TouchPointStationary
            && (qAbs(currentPos.x() - d->previousPos.x()) > 1 // stop wobbliness which Qt sends us
                || qAbs(currentPos.y() - d->previousPos.y()) > 1))) {
        d->previousPos = currentPos;
        if (!d->touchStrokeStarted) {
            // we start it here not in TouchBegin, because Qt::TouchPointStationary doesn't work with hpdi devices.
            bool retval = d->matcher.buttonPressed(Qt::LeftButton, d->originatingTouchBeginEvent.data());
            d->touchStrokeStarted = retval;
            return retval;
        } else {
            // if it is a full-fledged stroke, then ignore (currentPos.x - previousPos.x)
            bool retval = compressMoveEventCommon(touchEvent);
            d->blockMouseEvents();
            return retval;
        }
    } else {
        KisAbstractInputAction::setInputManager(this);
        bool retval = d->matcher.touchUpdateEvent(touchEvent);
        d->touchHasBlockedPressEvents = retval;
        return retval;
    }
}

void KisInputManager::slotCompressedMoveEvent()
{
    if (d->compressedMoveEvent) {
        KisLatencyProbe::mark("compressed_dispatch");
        // d->touchHasBlockedPressEvents = false;

        (void) d->handleCompressedTabletEvent(d->compressedMoveEvent.data());
        d->compressedMoveEvent.reset();
        //dbgInput << "Compressed move event received.";
    } else {
        //dbgInput << "Unexpected empty move event";
    }
}

KoCanvasBase *KisInputManager::canvas() const
{
    return d->canvas;
}

KisToolCanvas *KisInputManager::toolCanvas() const
{
    return dynamic_cast<KisToolCanvas *>(d->canvas.data());
}

QPointer<KisToolProxy> KisInputManager::toolProxy() const
{
    return d->toolProxy;
}

void KisInputManager::slotAboutToChangeTool()
{
    QPointF currentLocalPos;
    if (canvas() && canvas()->canvasWidget()) {
        currentLocalPos = canvas()->canvasWidget()->mapFromGlobal(QCursor::pos());
    }
    // once more, don't forget the global state whenever matcher may trigger a KisAbstractInputAction
    KisAbstractInputAction::setInputManager(this);

    d->matcher.lostFocusEvent(currentLocalPos);
}

void KisInputManager::slotToolChanged()
{
    if (!d->canvas) return;
    KoToolManager *toolManager = KoToolManager::instance();
    KoToolBase *tool = toolManager->toolById(canvas(), toolManager->activeToolId());
    if (tool) {
        // once more, don't forget the global state whenever matcher may trigger a KisAbstractInputAction
        KisAbstractInputAction::setInputManager(this);

        d->setMaskSyntheticEvents(tool->maskSyntheticEvents());
        if (tool->isInTextMode()) {
            d->forwardAllEventsToTool = true;
            d->matcher.suppressAllKeyboardActions(true);
        } else {
            d->forwardAllEventsToTool = false;
            d->matcher.suppressAllKeyboardActions(false);
        }

        d->matcher.suppressConflictingKeyActions(toolProxy()->toolPriorityShortcuts());
        d->matcher.toolHasBeenActivated();
    }
}

void KisInputManager::slotTextModeChanged()
{
    if (!d->canvas) return;
    KoToolManager *toolManager = KoToolManager::instance();
    KoToolBase *tool = toolManager->toolById(canvas(), toolManager->activeToolId());
    if (tool) {
        if (tool->isInTextMode()) {
            d->forwardAllEventsToTool = true;
            d->matcher.suppressAllKeyboardActions(true);
        } else {
            d->forwardAllEventsToTool = false;
            d->matcher.suppressAllKeyboardActions(false);
        }
    }
}


void KisInputManager::profileChanged()
{
    d->matcher.clearShortcuts();
    d->inputActionAdapters.clear();
    KisInputProfile *profile = KisInputProfileManager::instance()->currentProfile();
    if (profile) {
        const QList<KisShortcutConfiguration*> shortcuts = profile->allShortcuts();

        for (KisShortcutConfiguration * const shortcut : shortcuts) {
            d->installShortcut(*shortcut);
        }
    }
    else {
        dbgInput << "No Input Profile Found: canvas interaction will be impossible";
    }
}
