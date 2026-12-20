/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Explorer thumbnails of .clip files: CLIP STUDIO PAINT stores a PNG preview
// in the SQLite database inside the document.

#define WIN32_LEAN_AND_MEAN
#include "StoredThumbnailServer.h"

#include <cstdlib>

#include "clipstoredpreview.h"

namespace librepaint
{
// {D8029AFA-BF15-46B3-8D15-EC53EBB7A641}
const CLSID thumbnailClassId =
    {0xd8029afa, 0xbf15, 0x46b3, {0x8d, 0x15, 0xec, 0x53, 0xeb, 0xb7, 0xa6, 0x41}};

std::vector<unsigned char> storedThumbnail(const DocumentReader &read, uint64_t size)
{
    const ClipReadAt readAt = [](void *context, uint64_t offset, void *buffer, size_t count) -> int {
        return (*static_cast<const DocumentReader *>(context))(offset, buffer, count);
    };
    size_t pngSize = 0;
    unsigned char *png = clipStoredPreview(readAt, const_cast<DocumentReader *>(&read), size, &pngSize);
    std::vector<unsigned char> result(png, png + pngSize);
    std::free(png);
    return result;
}
} // namespace librepaint
