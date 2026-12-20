/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QFile>
#include <QFontMetrics>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPrinter>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <StoryboardUtils.h>

/**
 * The exported storyboard pages keep the geometry that
 * QPrinter(QPrinter::HighResolution) gives a PDF: page size, orientation,
 * margins, resolution and font metrics.
 */
class StoryboardPdfExportContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void testGeometryMatchesPrinter_data();
    void testGeometryMatchesPrinter();
    void testWrittenPages_data();
    void testWrittenPages();

private:
    static void addPageRows();
    static QPageSize pageSizeOfRow();
    static void paintTwoPages(QPagedPaintDevice *device, const QFont &font);
    static QStringList mediaBoxes(const QString &fileName);

    QTemporaryDir m_dir;
};

void StoryboardPdfExportContractTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
}

void StoryboardPdfExportContractTest::addPageRows()
{
    QTest::addColumn<int>("pageSizeId");
    QTest::addColumn<QSizeF>("customMillimeters");
    QTest::addColumn<int>("orientation");

    const QList<QPair<const char *, QPageSize::PageSizeId>> sizes {
        {"A0", QPageSize::A0},
        {"A1", QPageSize::A1},
        {"A2", QPageSize::A2},
        {"A3", QPageSize::A3},
        {"A4", QPageSize::A4},
        {"A5", QPageSize::A5},
        {"Letter", QPageSize::Letter},
    };
    for (const auto &size : sizes) {
        QTest::addRow("%s portrait", size.first) << int(size.second) << QSizeF() << int(QPageLayout::Portrait);
        QTest::addRow("%s landscape", size.first) << int(size.second) << QSizeF() << int(QPageLayout::Landscape);
    }

    // An SVG layout file gives the page size in millimetres.
    QTest::newRow("SVG layout, wide") << -1 << QSizeF(297.0, 210.0) << int(QPageLayout::Portrait);
    QTest::newRow("SVG layout, square") << -1 << QSizeF(150.0, 150.0) << int(QPageLayout::Portrait);
}

QPageSize StoryboardPdfExportContractTest::pageSizeOfRow()
{
    QFETCH(int, pageSizeId);
    QFETCH(QSizeF, customMillimeters);
    return pageSizeId < 0 ? QPageSize(customMillimeters, QPageSize::Millimeter)
                          : QPageSize(QPageSize::PageSizeId(pageSizeId));
}

void StoryboardPdfExportContractTest::testGeometryMatchesPrinter_data()
{
    addPageRows();
}

void StoryboardPdfExportContractTest::testGeometryMatchesPrinter()
{
    QFETCH(int, orientation);
    const QPageSize pageSize = pageSizeOfRow();

    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setPageSize(pageSize);
    printer.setPageOrientation(QPageLayout::Orientation(orientation));

    QPdfWriter writer(m_dir.filePath("unused.pdf"));
    setupStoryboardPdfWriter(&writer);
    writer.setPageSize(pageSize);
    writer.setPageOrientation(QPageLayout::Orientation(orientation));

    QCOMPARE(writer.resolution(), printer.resolution());
    QCOMPARE(writer.logicalDpiX(), printer.logicalDpiX());
    QCOMPARE(writer.logicalDpiY(), printer.logicalDpiY());
    QCOMPARE(writer.pageLayout().orientation(), printer.pageLayout().orientation());
    QCOMPARE(writer.pageLayout().mode(), printer.pageLayout().mode());
    QCOMPARE(writer.pageLayout().margins(QPageLayout::Point), printer.pageLayout().margins(QPageLayout::Point));
    QCOMPARE(writer.pageLayout().fullRect(QPageLayout::Point), printer.pageLayout().fullRect(QPageLayout::Point));
    QCOMPARE(writer.pageLayout().paintRectPixels(writer.resolution()),
             printer.pageLayout().paintRectPixels(printer.resolution()));

    // Measuring a font on the device opens no output file.
    QFont font;
    font.setPointSize(15);
    const QFontMetrics writerMetrics(font, &writer);
    const QFontMetrics printerMetrics(font, &printer);
    QCOMPARE(writerMetrics.height(), printerMetrics.height());
    QCOMPARE(writerMetrics.horizontalAdvance("0"), printerMetrics.horizontalAdvance("0"));
    QVERIFY(!QFile::exists(m_dir.filePath("unused.pdf")));
}

void StoryboardPdfExportContractTest::testWrittenPages_data()
{
    addPageRows();
}

void StoryboardPdfExportContractTest::testWrittenPages()
{
    QFETCH(int, orientation);
    const QPageSize pageSize = pageSizeOfRow();
    const QString printerFile = m_dir.filePath("printer.pdf");
    const QString writerFile = m_dir.filePath("writer.pdf");

    QFont font;
    font.setPointSize(15);

    {
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFileName(printerFile);
        printer.setPageSize(pageSize);
        printer.setPageOrientation(QPageLayout::Orientation(orientation));
        paintTwoPages(&printer, font);
    }
    {
        QPdfWriter writer(writerFile);
        setupStoryboardPdfWriter(&writer);
        writer.setPageSize(pageSize);
        writer.setPageOrientation(QPageLayout::Orientation(orientation));
        paintTwoPages(&writer, font);
    }

    const QStringList written = mediaBoxes(writerFile);
    QCOMPARE(written.size(), 2);
    QCOMPARE(written, mediaBoxes(printerFile));
}

void StoryboardPdfExportContractTest::paintTwoPages(QPagedPaintDevice *device, const QFont &font)
{
    QPainter painter;
    QVERIFY(painter.begin(device));
    painter.setFont(font);
    painter.drawRect(QRect(0, 0, 1200, 1200));
    QVERIFY(device->newPage());
    painter.drawRect(QRect(0, 0, 1200, 1200));
    QVERIFY(painter.end());
}

QStringList StoryboardPdfExportContractTest::mediaBoxes(const QString &fileName)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QString content = QString::fromLatin1(file.readAll());
    if (!content.startsWith("%PDF-")) {
        return {};
    }

    QStringList boxes;
    const QRegularExpression expression("/MediaBox\\s*\\[([^\\]]*)\\]");
    QRegularExpressionMatchIterator it = expression.globalMatch(content);
    while (it.hasNext()) {
        boxes << it.next().captured(1).simplified();
    }
    return boxes;
}

QTEST_MAIN(StoryboardPdfExportContractTest)

#include "StoryboardPdfExportContractTest.moc"
