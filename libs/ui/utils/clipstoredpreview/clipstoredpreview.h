/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef LIBREPAINT_CLIP_STORED_PREVIEW_H
#define LIBREPAINT_CLIP_STORED_PREVIEW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Reads exactly size bytes at offset into buffer; returns 0 otherwise. */
typedef int (*ClipReadAt)(void *context, uint64_t offset, void *buffer, size_t size);

/*
 * The preview that CLIP STUDIO PAINT stored in a .clip file, as the bytes of
 * a PNG file. The caller releases them with free(). NULL when the file holds
 * no preview or is not a .clip file.
 *
 * Only the chunk headers and the embedded SQLite database are read, so the
 * file manager extensions of macOS and Windows never load the pixel data.
 * The code depends on SQLite only.
 */
unsigned char *clipStoredPreview(ClipReadAt readAt, void *context, uint64_t fileSize, size_t *pngSize);

#ifdef __cplusplus
}
#endif

#endif /* LIBREPAINT_CLIP_STORED_PREVIEW_H */
