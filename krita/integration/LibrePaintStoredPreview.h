/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef LibrePaintStoredPreview_h
#define LibrePaintStoredPreview_h

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

// Requested size that selects the largest stored image.
FOUNDATION_EXPORT const NSInteger LibrePaintStoredPreviewFullSize;

// Names of the archive entries to try, in order, for an image whose longer
// side has requestedSize pixels. .kra stores preview.png and .ora stores
// Thumbnails/thumbnail.png, both at most 256 pixels; both formats store
// mergedimage.png, which is read first only for larger requests. .krz stores
// preview.png only, and .procreate stores only QuickLook/Thumbnail.png, which
// Procreate wrote. The rule is the one of
// krita/thumbnailer/LibrePaintThumbnail.cpp.
FOUNDATION_EXPORT NSArray<NSString *> *LibrePaintStoredPreviewCandidates(NSInteger requestedSize);

// PNG data of the first candidate stored in the document at path, or nil.
// entryName receives the name of the entry that was read. On macOS a .clip
// document gives the preview that CLIP STUDIO PAINT stored in the table
// CanvasPreview, whatever the requested size.
FOUNDATION_EXPORT NSData *_Nullable LibrePaintStoredPreview(NSString *path,
                                                            NSInteger requestedSize,
                                                            NSString *_Nullable *_Nullable entryName);

NS_ASSUME_NONNULL_END

#endif /* LibrePaintStoredPreview_h */
