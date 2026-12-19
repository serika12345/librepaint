/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef LIBREPAINT_STORED_THUMBNAIL_ARCHIVE_H
#define LIBREPAINT_STORED_THUMBNAIL_ARCHIVE_H

// Reads one entry of a ZIP archive through a positioned read function, so
// that a large document is never loaded whole: only the end of the archive,
// the central directory and the entry itself are read. The code depends on
// zlib only, which lets the Windows shell extension and its test on the
// build host share it.

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <zlib.h>

namespace librepaint
{

// Reads exactly size bytes at offset into buffer; returns false otherwise.
using ArchiveReader = std::function<bool(uint64_t offset, void *buffer, size_t size)>;

// Larger entries are refused: a thumbnail never comes near this size.
constexpr uint32_t maximumEntrySize = 64u * 1024u * 1024u;

namespace detail
{
inline uint16_t le16(const unsigned char *p)
{
    return uint16_t(p[0] | (p[1] << 8));
}

inline uint32_t le32(const unsigned char *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

inline bool inflateRaw(const std::vector<unsigned char> &input, std::vector<unsigned char> &output)
{
    z_stream stream;
    std::memset(&stream, 0, sizeof(stream));
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        return false;
    }
    stream.next_in = const_cast<unsigned char *>(input.data());
    stream.avail_in = uInt(input.size());
    stream.next_out = output.data();
    stream.avail_out = uInt(output.size());
    const int result = inflate(&stream, Z_FINISH);
    const bool complete = result == Z_STREAM_END && stream.total_out == output.size();
    inflateEnd(&stream);
    return complete;
}
} // namespace detail

// Returns the uncompressed bytes of the entry called name, or an empty
// vector when the archive cannot be read or holds no such entry. Stored
// and deflated entries are supported; ZIP64 archives are not, because the
// documents that carry a thumbnail stay far below 4 GiB.
inline std::vector<unsigned char> readArchiveEntry(const ArchiveReader &read, uint64_t archiveSize,
                                                   const std::string &name)
{
    using namespace detail;
    const std::vector<unsigned char> none;

    // The end of central directory record is 22 bytes followed by a comment
    // of at most 65535 bytes.
    const uint64_t tailSize = archiveSize < 22 + 65535 ? archiveSize : 22 + 65535;
    if (tailSize < 22) {
        return none;
    }
    std::vector<unsigned char> tail(static_cast<size_t>(tailSize));
    if (!read(archiveSize - tailSize, tail.data(), tail.size())) {
        return none;
    }
    size_t end = tail.size() - 22 + 1;
    const unsigned char *record = nullptr;
    while (end-- > 0) {
        if (le32(&tail[end]) == 0x06054b50u) {
            record = &tail[end];
            break;
        }
    }
    if (!record) {
        return none;
    }
    const uint16_t entryCount = le16(record + 10);
    const uint32_t directorySize = le32(record + 12);
    const uint32_t directoryOffset = le32(record + 16);
    if (uint64_t(directoryOffset) + directorySize > archiveSize || directorySize > maximumEntrySize) {
        return none;
    }
    std::vector<unsigned char> directory(directorySize);
    if (!read(directoryOffset, directory.data(), directory.size())) {
        return none;
    }

    size_t position = 0;
    for (uint16_t index = 0; index < entryCount; ++index) {
        if (position + 46 > directory.size() || le32(&directory[position]) != 0x02014b50u) {
            return none;
        }
        const unsigned char *header = &directory[position];
        const uint16_t method = le16(header + 10);
        const uint32_t compressedSize = le32(header + 20);
        const uint32_t uncompressedSize = le32(header + 24);
        const uint16_t nameLength = le16(header + 28);
        const uint16_t extraLength = le16(header + 30);
        const uint16_t commentLength = le16(header + 32);
        const uint32_t localOffset = le32(header + 42);
        const size_t next = position + 46 + nameLength + extraLength + commentLength;
        if (next > directory.size()) {
            return none;
        }
        const std::string entryName(reinterpret_cast<const char *>(header + 46), nameLength);
        position = next;
        if (entryName != name) {
            continue;
        }

        if (compressedSize > maximumEntrySize || uncompressedSize > maximumEntrySize
            || (method != 0 && method != 8)) {
            return none;
        }
        unsigned char local[30];
        if (!read(localOffset, local, sizeof(local)) || le32(local) != 0x04034b50u) {
            return none;
        }
        const uint64_t dataOffset = uint64_t(localOffset) + 30 + le16(local + 26) + le16(local + 28);
        if (dataOffset + compressedSize > archiveSize) {
            return none;
        }
        std::vector<unsigned char> data(compressedSize);
        if (compressedSize > 0 && !read(dataOffset, data.data(), data.size())) {
            return none;
        }
        if (method == 0) {
            return compressedSize == uncompressedSize ? data : none;
        }
        std::vector<unsigned char> output(uncompressedSize);
        return inflateRaw(data, output) ? output : none;
    }
    return none;
}

} // namespace librepaint

#endif // LIBREPAINT_STORED_THUMBNAIL_ARCHIVE_H
