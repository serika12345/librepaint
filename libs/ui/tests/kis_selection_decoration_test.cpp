/*
 *  SPDX-FileCopyrightText: 2014 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_selection_decoration_test.h"

#include <simpletest.h>
#include <kis_image.h>
#include <stroke_testing_utils.h>
#include "kis_processing_applicator.h"
#include "commands/kis_deselect_global_selection_command.h"
#include "commands/kis_set_global_selection_command.h"
#include "canvas/kis_selection_decoration.h"
#include "kis_coordinates_converter.h"
#include <QPainterPath>

void KisSelectionDecorationTest::testConcurrentSelectionFetches()
{
    KisImageSP image = utils::createImage(0, QSize(3000, 3000));

    for (int i = 0; i < 10000; i++) {
        KisProcessingApplicator applicator(image,
                                           0 /* we need no automatic updates */,
                                           KisProcessingApplicator::SUPPORTS_WRAPAROUND_MODE,
                                           KisImageSignalVector(),
                                           kundo2_noi18n("test stroke"));


        applicator.applyCommand(new KisSetEmptyGlobalSelectionCommand(image), KisStrokeJobData::SEQUENTIAL, KisStrokeJobData::EXCLUSIVE);
        applicator.applyCommand(new KisDeselectGlobalSelectionCommand(image), KisStrokeJobData::SEQUENTIAL, KisStrokeJobData::EXCLUSIVE);

        applicator.end();

        for (int j = 0; j < 100; j++) {
            KisSelectionSP selection = image->globalSelection();
        }
    }

    image->waitForDone();
}

void KisSelectionDecorationTest::testAnimationRequestsOnlyTheSelectionOutline()
{
    KisCoordinatesConverter converter;
    converter.setImageResolution(2.0, 2.0);

    QPainterPath outline;
    outline.addRect(QRectF(100.0, 200.0, 300.0, 150.0));

    const QRectF documentRect =
        KisSelectionDecoration::animationUpdateDocumentRect(outline, &converter);

    QCOMPARE(documentRect, converter.imageToDocument(outline.boundingRect()));
    QCOMPARE(documentRect, QRectF(50.0, 100.0, 150.0, 75.0));

    QPainterPath empty;
    QVERIFY(KisSelectionDecoration::animationUpdateDocumentRect(empty, &converter).isEmpty());
    QVERIFY(KisSelectionDecoration::animationUpdateDocumentRect(outline, nullptr).isEmpty());
}

SIMPLE_TEST_MAIN(KisSelectionDecorationTest)
