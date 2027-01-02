/*
 * SPDX-FileCopyrightText: 2027 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <animation/KisPlaybackEngineMLT.h>

#include <QTemporaryDir>
#include <QTest>

class KisPlaybackEngineMLTContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void engineWithoutPluginsIsInvalid();
    void engineWithPluginsIsValid();
};

void KisPlaybackEngineMLTContractTest::engineWithoutPluginsIsInvalid()
{
    /*
     * Consumer: KisPart, which switches playback to this engine when an image becomes animated.
     * Operation: Starts the engine while MLT finds no plugins in its repository.
     * Observable result: The engine reports itself invalid.
     * Failure impact: KisPart switches to an engine whose consumers MLT never created, and the first scrub crashes in MLT.
     */
    QTemporaryDir emptyRepository;
    QVERIFY(emptyRepository.isValid());

    qputenv("MLT_REPOSITORY", QFile::encodeName(emptyRepository.path()));
    KisPlaybackEngineMLT engine;
    qunsetenv("MLT_REPOSITORY");

    QVERIFY(!engine.isValid());
}

void KisPlaybackEngineMLTContractTest::engineWithPluginsIsValid()
{
    /*
     * Consumer: KisPart, which switches playback to this engine when an image becomes animated.
     * Operation: Starts the engine with the MLT plugins of the build.
     * Observable result: The engine reports itself valid.
     * Failure impact: KisPart keeps the QTimer-based engine, and animations play without audio.
     */
    KisPlaybackEngineMLT engine;
    QVERIFY(engine.isValid());
}

QTEST_GUILESS_MAIN(KisPlaybackEngineMLTContractTest)

#include "KisPlaybackEngineMLTContractTest.moc"
