/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "LibrePaintStoredPreview.h"

#import "UnzipTask.h"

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
