/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_CANVAS_ENTER_LEAVE_GUARD_H
#define KIS_CANVAS_ENTER_LEAVE_GUARD_H

namespace KisInputManagerDetail
{

/**
 * State that decides whether a QEvent::Leave delivered to the canvas is real.
 *
 * The Qt fork patches df3a678309 (a spurious WM_MOUSELEAVE when the stylus
 * enters the window), c132390390 (an unbalanced Leave after the last finger
 * leaves the touch screen) and 41adadd8db (accepted tablet events do not
 * synthesize mouse events) are reimplemented here with public Qt events.
 */
struct CanvasPointerState {
    bool tabletInProximity {false};
    bool tabletPressed {false};
    bool touchActive {false};
};

enum class CanvasLeaveAction {
    Ignore,
    Confirm
};

/**
 * A pressed stylus or a finger on the screen owns the pointer, so a Leave in
 * the middle of the stroke or the touch sequence is ignored. Otherwise the
 * cursor position is the truth: a Leave that arrives while the cursor is still
 * over the canvas is the unbalanced event that Qt sends around tablet and
 * touch input. L1 experiment for Q4 (official Qt). L2 removes it if the
 * official Qt starts to send balanced Enter/Leave events.
 */
inline CanvasLeaveAction canvasLeaveAction(const CanvasPointerState &state,
                                           bool pointerInsideCanvas)
{
    if (state.tabletPressed || state.touchActive) {
        return CanvasLeaveAction::Ignore;
    }
    if (pointerInsideCanvas) {
        return CanvasLeaveAction::Ignore;
    }
    return CanvasLeaveAction::Confirm;
}

/**
 * After the stylus leaves the tablet's proximity, confirm the Leave only when
 * the cursor is outside the canvas. Otherwise the mouse events that follow
 * the proximity carry the real Enter/Leave pair. On a platform where the
 * cursor follows the stylus hover (Android's synthetic stylus), the cursor
 * still reports the canvas after the pen left, so the proximity out is the
 * only leave signal and is always confirmed.
 */
inline bool confirmLeaveAfterProximity(bool pointerInsideCanvas,
                                       bool cursorFollowsStylusHover = true)
{
    return !cursorFollowsStylusHover || !pointerInsideCanvas;
}

/**
 * Qt synthesizes a mouse event for every tablet event that stays unaccepted.
 * The Linux desktop leaves the moves unaccepted on purpose, see the reference
 * to Qt change 255384 in KisInputManager. Android also defines Q_OS_LINUX, but
 * the synthesized moves of a stroke only travel through the parent widgets of
 * the canvas there, because the input manager blocks mouse events while the
 * pen draws. A hover keeps its mouse moves: QCursor::pos() follows them.
 */
inline bool leavesTabletMoveUnaccepted(bool isLinux, bool isAndroid, bool tabletPressed)
{
    return isLinux && !(isAndroid && tabletPressed);
}

} // namespace KisInputManagerDetail

#endif // KIS_CANVAS_ENTER_LEAVE_GUARD_H
