/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PROCREATE_DOCUMENT_H
#define KIS_PROCREATE_DOCUMENT_H

#include <QByteArray>
#include <QSize>
#include <QString>
#include <QVector>

/**
 * One entry of the Procreate layer tree: a SilicaLayer or a SilicaGroup.
 */
struct KisProcreateLayer {
    bool isGroup {false};
    QString uuid;               ///< folder of the layer's tiles
    QString name;
    double opacity {1.0};
    bool hidden {false};
    bool locked {false};
    bool clipped {false};       ///< clipping mask onto the layer below
    bool alphaLocked {false};
    bool collapsed {false};
    int blendMode {0};
    QString maskUuid;           ///< folder of the layer mask's tiles, or empty
    QVector<KisProcreateLayer> children;    ///< groups only, top-most first
};

/**
 * The contents of Document.archive, the NSKeyedArchiver property list of a
 * .procreate file.
 *
 * The key names and value layouts follow the silica crate of the silicate
 * project (Copyright (c) 2021-2026 An Tran, MIT License).
 */
struct KisProcreateDocument {
    QSize size;                 ///< stored canvas size, before the orientation
    int tileSize {0};
    int orientation {1};        ///< 1: upright, 2: 180, 3: 270 and 4: 90 degrees clockwise
    bool flippedHorizontally {false};
    bool flippedVertically {false};
    bool backgroundHidden {false};
    float backgroundColor[4] {1.0f, 1.0f, 1.0f, 1.0f};  ///< RGBA
    QString name;
    double dpi {0.0};           ///< 0 when the file carries no resolution
    QString colorProfileName;
    QByteArray colorProfileData;
    QVector<KisProcreateLayer> layers;  ///< top-most first

    static bool parse(const QByteArray &archive, KisProcreateDocument *document);

    /// Maps a Procreate blend mode number to a composite op id.
    static QString compositeOpId(int blendMode);
};

#endif // KIS_PROCREATE_DOCUMENT_H
