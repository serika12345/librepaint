/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISWIDGETPAINTLOGFILTER_H
#define KISWIDGETPAINTLOGFILTER_H

#include <QObject>

class QFile;

/**
 * Records QEvent::Paint and QEvent::UpdateRequest delivery for widgets.
 *
 * The filter is active only when LIBREPAINT_WIDGET_PAINT_LOG names a file.
 * Each line contains the steady clock time in nanoseconds, the event type,
 * the class name, the object name, the rectangle mapped into the top-level
 * window, and the parent class name, separated by tabs.
 */
class KisWidgetPaintLogFilter : public QObject
{
    Q_OBJECT

public:
    static constexpr char ENVIRONMENT_VARIABLE[] = "LIBREPAINT_WIDGET_PAINT_LOG";

    /**
     * Returns a filter that appends to the path named by the environment
     * variable, or nullptr when the variable is unset or the file cannot be
     * opened. The caller owns the returned filter.
     */
    static KisWidgetPaintLogFilter *createFromEnvironment(QObject *parent = nullptr);

    explicit KisWidgetPaintLogFilter(const QString &path, QObject *parent = nullptr);
    ~KisWidgetPaintLogFilter() override;

    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QFile *m_file {nullptr};
};

#endif // KISWIDGETPAINTLOGFILTER_H
