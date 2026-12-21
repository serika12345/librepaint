/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Explorer thumbnails of .procreate files: Procreate stores a PNG thumbnail
// at QuickLook/Thumbnail.png inside the document.

#define WIN32_LEAN_AND_MEAN
#include "StoredThumbnailServer.h"

#include "StoredThumbnailArchive.h"

namespace librepaint
{
// {C5328C2E-C31D-494F-AD54-DD66DBA207EC}
const CLSID thumbnailClassId =
    {0xc5328c2e, 0xc31d, 0x494f, {0xad, 0x54, 0xdd, 0x66, 0xdb, 0xa2, 0x07, 0xec}};

std::vector<unsigned char> storedThumbnail(const DocumentReader &read, uint64_t size)
{
    return readArchiveEntry(read, size, "QuickLook/Thumbnail.png");
}
} // namespace librepaint
