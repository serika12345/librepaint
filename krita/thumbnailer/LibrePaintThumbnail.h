/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef LIBREPAINTTHUMBNAIL_H
#define LIBREPAINTTHUMBNAIL_H

#include <QImage>
#include <QString>

/**
 * Reads the preview image stored inside a .kra, .ora, .procreate or .clip
 * document and scales it down to fit a square of @p size pixels. The document
 * itself is not rendered: the first three formats are ZIP archives that carry
 * a preview as a PNG file, and .clip carries one in its SQLite database.
 *
 * @return a null image when the file holds no readable preview.
 */
QImage librepaintThumbnail(const QString &path, int size);

#endif // LIBREPAINTTHUMBNAIL_H
