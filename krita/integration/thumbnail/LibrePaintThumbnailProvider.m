/*
 * This file is part of LibrePaint
 *
 * SPDX-FileCopyrightText: 2020 L. E. Segovia <amy@amyspark.me>
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Objective-C port of krita-thumbnailer/ThumbnailProvider.swift.
 */

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <QuickLookThumbnailing/QuickLookThumbnailing.h>

#import "LibrePaintStoredPreview.h"

@interface LibrePaintThumbnailProvider : QLThumbnailProvider
@end

@implementation LibrePaintThumbnailProvider

- (void)provideThumbnailForFileRequest:(QLFileThumbnailRequest *)request
                     completionHandler:(void (^)(QLThumbnailReply *_Nullable, NSError *_Nullable))handler
{
    const CGSize maximumSize = request.maximumSize;
    const CGFloat scale = request.scale > 0 ? request.scale : 1;
    const NSInteger requestedPixels = (NSInteger)ceil(MAX(maximumSize.width, maximumSize.height) * scale);

    id image = nil;
    NSData *data = LibrePaintStoredPreview(request.fileURL.path, requestedPixels, NULL);
    if (data) {
        CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
        if (source) {
            // Decode at the requested size: a full decode of a large merged
            // image can exceed the memory that iPadOS grants to an extension.
            // A stored image below that size keeps its pixels.
            image = CFBridgingRelease(CGImageSourceCreateThumbnailAtIndex(source, 0, (__bridge CFDictionaryRef)@{
                (__bridge NSString *)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
                (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize : @(requestedPixels),
            }));
            CFRelease(source);
        }
    }
    if (!image) {
        handler(nil, [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileReadCorruptFileError userInfo:nil]);
        return;
    }

    // Fit the stored image into the requested size, keeping its aspect ratio
    // and its own pixels when it is smaller than the request.
    const CGFloat width = CGImageGetWidth((__bridge CGImageRef)image);
    const CGFloat height = CGImageGetHeight((__bridge CGImageRef)image);
    CGFloat ratio = MIN(maximumSize.width / width, maximumSize.height / height);
    ratio = MIN(ratio, 1 / scale);
    const CGSize contextSize = CGSizeMake(MAX(1, floor(width * ratio)), MAX(1, floor(height * ratio)));

    handler([QLThumbnailReply replyWithContextSize:contextSize
                                      drawingBlock:^BOOL(CGContextRef context) {
                                          CGContextDrawImage(context,
                                                             CGRectMake(0, 0, contextSize.width, contextSize.height),
                                                             (__bridge CGImageRef)image);
                                          return YES;
                                      }],
            nil);
}

@end
