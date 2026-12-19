/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "LibrePaintStoredPreview.h"

#import "UnzipTask.h"

#ifdef LIBREPAINT_CLIP_PREVIEW
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "clipstoredpreview.h"

static int readClip(void *context, uint64_t offset, void *buffer, size_t size)
{
    char *target = buffer;
    while (size > 0) {
        const ssize_t count = pread(*(const int *)context, target, size, (off_t)offset);
        if (count <= 0) {
            return 0;
        }
        target += count;
        offset += (uint64_t)count;
        size -= (size_t)count;
    }
    return 1;
}

static NSData *clipPreview(NSString *path)
{
    int file = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        return nil;
    }
    struct stat status;
    size_t size = 0;
    unsigned char *png = NULL;
    if (fstat(file, &status) == 0) {
        png = clipStoredPreview(readClip, &file, (uint64_t)status.st_size, &size);
    }
    close(file);
    return png ? [NSData dataWithBytesNoCopy:png length:size freeWhenDone:YES] : nil;
}
#endif

const NSInteger LibrePaintStoredPreviewFullSize = NSIntegerMax;

// The stored previews are at most this large on their longer side.
static const NSInteger storedPreviewSize = 256;

NSArray<NSString *> *LibrePaintStoredPreviewCandidates(NSInteger requestedSize)
{
    if (requestedSize > storedPreviewSize) {
        return @[@"mergedimage.png", @"preview.png", @"Thumbnails/thumbnail.png", @"QuickLook/Thumbnail.png"];
    }
    return @[@"preview.png", @"Thumbnails/thumbnail.png", @"QuickLook/Thumbnail.png", @"mergedimage.png"];
}

NSData *LibrePaintStoredPreview(NSString *path, NSInteger requestedSize, NSString **entryName)
{
    if (requestedSize <= 0) {
        return nil;
    }
#ifdef LIBREPAINT_CLIP_PREVIEW
    NSData *preview = clipPreview(path);
    if (preview) {
        if (entryName) {
            *entryName = @"CanvasPreview";
        }
        return preview;
    }
#endif
    for (NSString *name in LibrePaintStoredPreviewCandidates(requestedSize)) {
        NSData *data = UnzipTask(path, name);
        if (data.length > 0) {
            if (entryName) {
                *entryName = name;
            }
            return data;
        }
    }
    return nil;
}
