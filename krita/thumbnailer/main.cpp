/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Thumbnailer for file managers that follow the freedesktop.org thumbnailer
// entry convention: librepaint-thumbnailer <input file> <output PNG> <size>.

#include <QCoreApplication>
#include <QTextStream>

#include "LibrePaintThumbnail.h"

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    if (arguments.size() != 4) {
        QTextStream(stderr) << "usage: librepaint-thumbnailer <input file> <output PNG> <size>\n";
        return 2;
    }

    bool sizeIsNumber = false;
    const int size = arguments.at(3).toInt(&sizeIsNumber);
    const QImage thumbnail = sizeIsNumber ? librepaintThumbnail(arguments.at(1), size) : QImage();
    if (thumbnail.isNull() || !thumbnail.save(arguments.at(2), "PNG")) {
        return 1;
    }
    return 0;
}
