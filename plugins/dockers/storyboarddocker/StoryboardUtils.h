#ifndef STORYBOARD_UTILS_H
#define STORYBOARD_UTILS_H

#include <QModelIndex>

class QPdfWriter;

QModelIndex siblingAtRow(const QModelIndex& index, int row);

/**
 * Gives @p writer the resolution and margins of the exported storyboard
 * pages: 1200 dpi and 10 pt on every side, with the painter origin at the
 * top-left corner of the area inside the margins. The page size and
 * orientation are set by the caller and keep these margins.
 */
void setupStoryboardPdfWriter(QPdfWriter *writer);

#endif
