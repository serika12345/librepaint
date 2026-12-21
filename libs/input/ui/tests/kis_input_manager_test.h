/*
 *  SPDX-FileCopyrightText: 2012 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef __KIS_INPUT_MANAGER_TEST_H
#define __KIS_INPUT_MANAGER_TEST_H

#include <simpletest.h>

class KisInputManagerTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void testProfileStorageLifecycle();
    void testSingleActionShortcut();
    void testStrokeShortcut();
    void testKeyEvents();
    void testReleaseUnnecessaryModifiers();
    void testMouseMoves();
    void testMoveEventCompressionDecision();
    void testSuppressionEventNormalization();
    void testCanvasLeaveGuard();
    void testTabletMoveAcceptance();
    void testWintabPacketCorrection();
    void testWintabTrustRejectsCorrection();

    void testIncrementalAverage();
};

#endif /* __KIS_INPUT_MANAGER_TEST_H */
