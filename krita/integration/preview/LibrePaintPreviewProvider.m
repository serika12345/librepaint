/*
 * This file is part of LibrePaint
 *
 * SPDX-FileCopyrightText: 2025 Iván Yossi
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Objective-C port of krita-preview/PreviewProvider.swift.
 */

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <Quartz/Quartz.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "LibrePaintStoredPreview.h"

@interface LibrePaintPreviewProvider : QLPreviewProvider <QLPreviewingController>
@end

@implementation LibrePaintPreviewProvider

- (void)providePreviewForFileRequest:(QLFilePreviewRequest *)request
                   completionHandler:(void (^)(QLPreviewReply *_Nullable, NSError *_Nullable))handler
{
    NSData *data = LibrePaintStoredPreview(request.fileURL.path, LibrePaintStoredPreviewFullSize, NULL);

    CGSize size = CGSizeZero;
    if (data) {
        CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
        if (source) {
            NSDictionary *properties = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, NULL));
            size = CGSizeMake([properties[(__bridge NSString *)kCGImagePropertyPixelWidth] doubleValue],
                              [properties[(__bridge NSString *)kCGImagePropertyPixelHeight] doubleValue]);
            CFRelease(source);
        }
    }
    if (size.width <= 0 || size.height <= 0) {
        handler(nil, [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileReadNoSuchFileError userInfo:nil]);
        return;
    }

    // The stored image is already a PNG; Quick Look displays the data as is.
    QLPreviewReply *reply =
        [[QLPreviewReply alloc] initWithDataOfContentType:UTTypePNG
                                              contentSize:size
                                        dataCreationBlock:^NSData *(QLPreviewReply *replyToUpdate, NSError **error) {
                                            return data;
                                        }];
    handler(reply, nil);
}

@end
