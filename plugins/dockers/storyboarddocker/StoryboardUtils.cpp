#include "StoryboardUtils.h"
#include <QPageLayout>
#include <QPdfWriter>
#include <qabstractitemmodel.h>

QModelIndex siblingAtRow(const QModelIndex &index, int row)
{
    return index.siblingAtRow(row);
}

void setupStoryboardPdfWriter(QPdfWriter *writer)
{
    writer->setResolution(1200);
    writer->setPageMargins(QMarginsF(10.0, 10.0, 10.0, 10.0), QPageLayout::Point);
}
