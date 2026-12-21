/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisProcreateBinaryPlist.h"

#include <cstring>

namespace {

const int TrailerSize = 32;
const int HeaderSize = 8;

struct Reader {
    const QByteArray &bytes;
    qint64 limit;       ///< first byte of the trailer
    int refSize;
    qint64 objectCount;

    bool readBigEndian(qint64 offset, int size, quint64 *value) const
    {
        if (offset < 0 || size <= 0 || size > 8 || offset > limit - size) {
            return false;
        }
        quint64 result = 0;
        for (int i = 0; i < size; ++i) {
            result = (result << 8) | quint8(bytes[offset + i]);
        }
        *value = result;
        return true;
    }

    /// Reads the element count of a marker whose low nibble is @p low.
    bool readCount(int low, qint64 *pos, qint64 *count) const
    {
        if (low != 0xF) {
            *count = low;
            return true;
        }
        if (*pos >= limit) {
            return false;
        }
        const quint8 marker = quint8(bytes[*pos]);
        if ((marker >> 4) != 0x1) {
            return false;
        }
        const int size = 1 << (marker & 0xF);
        quint64 value = 0;
        if (size > 8 || !readBigEndian(*pos + 1, size, &value) || value > quint64(limit)) {
            return false;
        }
        *pos += 1 + size;
        *count = qint64(value);
        return true;
    }

    bool readRefs(qint64 pos, qint64 count, QVector<int> *refs) const
    {
        if (count < 0 || count > (limit - pos) / refSize) {
            return false;
        }
        refs->reserve(int(count));
        for (qint64 i = 0; i < count; ++i) {
            quint64 ref = 0;
            if (!readBigEndian(pos + i * refSize, refSize, &ref) || ref >= quint64(objectCount)) {
                return false;
            }
            refs->append(int(ref));
        }
        return true;
    }

    bool readObject(qint64 offset, KisProcreateBinaryPlist::Object *object) const
    {
        typedef KisProcreateBinaryPlist P;

        if (offset < HeaderSize || offset >= limit) {
            return false;
        }
        const quint8 marker = quint8(bytes[offset]);
        const int high = marker >> 4;
        const int low = marker & 0xF;
        qint64 pos = offset + 1;
        qint64 count = 0;

        switch (high) {
        case 0x0:
            if (low == 0x8 || low == 0x9) {
                object->type = P::Bool;
                object->integer = low == 0x9 ? 1 : 0;
            } else if (low == 0x0 || low == 0xF) {
                object->type = P::Null;
            } else {
                return false;
            }
            return true;
        case 0x1: {
            const int size = 1 << low;
            quint64 value = 0;
            if (size > 16) {
                return false;
            }
            // A 16 byte integer keeps its value in the low 8 bytes.
            if (!readBigEndian(size == 16 ? pos + 8 : pos, qMin(size, 8), &value)) {
                return false;
            }
            object->type = P::Int;
            object->integer = qint64(value);
            return true;
        }
        case 0x2:
        case 0x3: {
            const int size = high == 0x3 ? 8 : (1 << low);
            quint64 value = 0;
            if ((size != 4 && size != 8) || !readBigEndian(pos, size, &value)) {
                return false;
            }
            if (size == 4) {
                const quint32 bits = quint32(value);
                float real = 0.0f;
                memcpy(&real, &bits, sizeof(real));
                object->real = real;
            } else {
                memcpy(&object->real, &value, sizeof(object->real));
            }
            object->type = high == 0x3 ? P::Date : P::Real;
            return true;
        }
        case 0x4:
        case 0x5:
        case 0x7:
            if (!readCount(low, &pos, &count) || count > limit - pos) {
                return false;
            }
            if (high == 0x4) {
                object->type = P::Data;
                object->data = bytes.mid(int(pos), int(count));
            } else {
                object->type = P::String;
                object->string = high == 0x5
                    ? QString::fromLatin1(bytes.constData() + pos, int(count))
                    : QString::fromUtf8(bytes.constData() + pos, int(count));
            }
            return true;
        case 0x6: {
            if (!readCount(low, &pos, &count) || count > (limit - pos) / 2) {
                return false;
            }
            QString string;
            string.reserve(int(count));
            for (qint64 i = 0; i < count; ++i) {
                const ushort unit = ushort((quint8(bytes[pos + 2 * i]) << 8) | quint8(bytes[pos + 2 * i + 1]));
                string.append(QChar(unit));
            }
            object->type = P::String;
            object->string = string;
            return true;
        }
        case 0x8: {
            quint64 value = 0;
            if (low + 1 > 8 || !readBigEndian(pos, low + 1, &value)) {
                return false;
            }
            object->type = P::Uid;
            object->integer = qint64(value);
            return true;
        }
        case 0xA:
        case 0xC:
            if (!readCount(low, &pos, &count) || !readRefs(pos, count, &object->items)) {
                return false;
            }
            object->type = P::Array;
            return true;
        case 0xD:
            if (!readCount(low, &pos, &count)
                || !readRefs(pos, count, &object->keys)
                || !readRefs(pos + count * refSize, count, &object->items)) {
                return false;
            }
            object->type = P::Dict;
            return true;
        default:
            return false;
        }
    }
};

} // namespace

bool KisProcreateBinaryPlist::parse(const QByteArray &bytes)
{
    m_objects.clear();
    m_top = -1;

    if (bytes.size() < HeaderSize + TrailerSize || !bytes.startsWith("bplist00")) {
        return false;
    }

    const qint64 trailer = bytes.size() - TrailerSize;
    const int offsetSize = quint8(bytes[trailer + 6]);
    const int refSize = quint8(bytes[trailer + 7]);

    // The trailer fields lie past Reader::limit, so they are read directly.
    auto trailerField = [&bytes, trailer](int index) {
        quint64 value = 0;
        for (int i = 0; i < 8; ++i) {
            value = (value << 8) | quint8(bytes[trailer + 8 + 8 * index + i]);
        }
        return value;
    };
    const quint64 objectCount = trailerField(0);
    const quint64 top = trailerField(1);
    const quint64 tableOffset = trailerField(2);

    if (offsetSize < 1 || offsetSize > 8 || refSize < 1 || refSize > 8) {
        return false;
    }
    if (tableOffset < quint64(HeaderSize) || tableOffset > quint64(trailer)) {
        return false;
    }
    if (objectCount == 0 || objectCount > (quint64(trailer) - tableOffset) / quint64(offsetSize)) {
        return false;
    }
    if (top >= objectCount) {
        return false;
    }

    const Reader reader {bytes, trailer, refSize, qint64(objectCount)};

    QVector<Object> objects;
    objects.resize(int(objectCount));
    for (int i = 0; i < objects.size(); ++i) {
        quint64 offset = 0;
        if (!reader.readBigEndian(qint64(tableOffset) + qint64(i) * offsetSize, offsetSize, &offset)
            || offset >= quint64(trailer)
            || !reader.readObject(qint64(offset), &objects[i])) {
            return false;
        }
    }

    m_objects = objects;
    m_top = int(top);
    return true;
}

int KisProcreateBinaryPlist::objectCount() const
{
    return m_objects.size();
}

int KisProcreateBinaryPlist::topObject() const
{
    return m_top;
}

const KisProcreateBinaryPlist::Object &KisProcreateBinaryPlist::object(int index) const
{
    static const Object invalid;
    return index >= 0 && index < m_objects.size() ? m_objects[index] : invalid;
}

int KisProcreateBinaryPlist::dictValue(int dictIndex, const QString &key) const
{
    const Object &dict = object(dictIndex);
    if (dict.type != Dict) {
        return -1;
    }
    for (int i = 0; i < dict.keys.size(); ++i) {
        const Object &candidate = object(dict.keys[i]);
        if (candidate.type == String && candidate.string == key) {
            return dict.items[i];
        }
    }
    return -1;
}
