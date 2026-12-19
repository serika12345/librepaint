/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PROCREATE_BINARY_PLIST_H
#define KIS_PROCREATE_BINARY_PLIST_H

#include <QByteArray>
#include <QString>
#include <QVector>

/**
 * Reader for Apple's binary property list format ("bplist00"), the container
 * of Document.archive in a .procreate file.
 *
 * Objects are kept in the flat table of the file. Arrays and dictionaries
 * hold indices into that table, so reference cycles in a malformed file stay
 * harmless.
 */
class KisProcreateBinaryPlist
{
public:
    enum Type {
        Invalid,
        Null,
        Bool,
        Int,
        Real,
        Date,
        Data,
        String,
        Uid,
        Array,
        Dict
    };

    struct Object {
        Type type {Invalid};
        qint64 integer {0};     ///< Bool, Int and Uid
        double real {0.0};      ///< Real and Date
        QByteArray data;        ///< Data
        QString string;         ///< String
        QVector<int> items;     ///< Array elements, or Dict values
        QVector<int> keys;      ///< Dict keys, parallel to items
    };

    bool parse(const QByteArray &bytes);

    int objectCount() const;
    int topObject() const;

    /// Returns an Invalid object for an index outside the table.
    const Object &object(int index) const;

    /// Returns the index of the value stored under @p key, or -1.
    int dictValue(int dictIndex, const QString &key) const;

private:
    QVector<Object> m_objects;
    int m_top {-1};
};

#endif // KIS_PROCREATE_BINARY_PLIST_H
