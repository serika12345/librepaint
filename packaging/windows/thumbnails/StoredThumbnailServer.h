/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef LIBREPAINT_STORED_THUMBNAIL_SERVER_H
#define LIBREPAINT_STORED_THUMBNAIL_SERVER_H

// The part of an Explorer thumbnail provider that depends on the document
// format. StoredThumbnailServer.cpp implements the COM server around it, and
// each format is built as a DLL of its own with its own class identifier, so
// that the installer can register one format without the other.

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace librepaint
{
extern const CLSID thumbnailClassId;

// Reads exactly size bytes at offset into buffer; returns false otherwise.
using DocumentReader = std::function<bool(uint64_t offset, void *buffer, size_t size)>;

// The PNG that the application stored in the document, or nothing.
std::vector<unsigned char> storedThumbnail(const DocumentReader &read, uint64_t size);
} // namespace librepaint

#endif // LIBREPAINT_STORED_THUMBNAIL_SERVER_H
