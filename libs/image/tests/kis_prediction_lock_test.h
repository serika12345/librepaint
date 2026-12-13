/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_PREDICTION_LOCK_TEST_H
#define KIS_PREDICTION_LOCK_TEST_H

#include <simpletest.h>

class KisPredictionLockTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:

    void predictionQueriesReturnWhileWriteLocked();
};

#endif /* KIS_PREDICTION_LOCK_TEST_H */
