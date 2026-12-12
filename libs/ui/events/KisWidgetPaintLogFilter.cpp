/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisWidgetPaintLogFilter.h"

#include <QEvent>
#include <QFile>
#include <QMetaObject>
#include <QPoint>
#include <QRect>
#include <QScopedPointer>
#include <QSize>
#include <QWidget>

#include <chrono>

namespace
{
QString sanitizedField(const QString &value)
{
    QString result = value;
    result.replace(QLatin1Char('\t'), QLatin1Char(' '));
    result.replace(QLatin1Char('\n'), QLatin1Char(' '));
    result.replace(QLatin1Char('\r'), QLatin1Char(' '));
    return result;
}
} // namespace

KisWidgetPaintLogFilter *KisWidgetPaintLogFilter::createFromEnvironment(QObject *parent)
{
    const QByteArray path = qgetenv(ENVIRONMENT_VARIABLE);
    if (path.isEmpty()) {
        return nullptr;
    }

    QScopedPointer<KisWidgetPaintLogFilter> filter(
        new KisWidgetPaintLogFilter(QString::fromLocal8Bit(path), parent));
    if (!filter->m_file || !filter->m_file->isOpen()) {
        return nullptr;
    }

    filter->setObjectName(QStringLiteral("KisWidgetPaintLogFilter"));
    return filter.take();
}

KisWidgetPaintLogFilter::KisWidgetPaintLogFilter(const QString &path, QObject *parent)
    : QObject(parent)
    , m_file(new QFile(path, this))
{
    m_file->open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
}

KisWidgetPaintLogFilter::~KisWidgetPaintLogFilter()
{
    if (m_file && m_file->isOpen()) {
        m_file->flush();
        m_file->close();
    }
}

bool KisWidgetPaintLogFilter::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::Paint && event->type() != QEvent::UpdateRequest) {
        return false;
    }

    QWidget *widget = qobject_cast<QWidget *>(watched);
    if (!widget || !m_file || !m_file->isOpen()) {
        return false;
    }

    const qint64 now =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();

    const QWidget *window = widget->window();
    const QRect rect(widget->mapTo(window, QPoint(0, 0)), widget->size());
    const QObject *parentObject = widget->parent();
    const QString parentClass =
        parentObject ? QString::fromLatin1(parentObject->metaObject()->className())
                     : QStringLiteral("-");
    const QString eventName =
        event->type() == QEvent::Paint ? QStringLiteral("Paint")
                                       : QStringLiteral("UpdateRequest");

    QByteArray line;
    line += QByteArray::number(static_cast<qlonglong>(now));
    line += '\t';
    line += eventName.toLatin1();
    line += '\t';
    line += widget->metaObject()->className();
    line += '\t';
    line += sanitizedField(widget->objectName()).toUtf8();
    line += '\t';
    line += QByteArray::number(rect.x());
    line += ',';
    line += QByteArray::number(rect.y());
    line += ',';
    line += QByteArray::number(rect.width());
    line += ',';
    line += QByteArray::number(rect.height());
    line += '\t';
    line += parentClass.toLatin1();
    line += '\n';

    m_file->write(line);
    m_file->flush();

    return false;
}
