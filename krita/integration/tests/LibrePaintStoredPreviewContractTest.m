/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Contract: which stored image the macOS thumbnail and preview extensions
// read from a document, for each combination of stored images and each
// requested size. The fixture entries hold their own names as content.

#import <Foundation/Foundation.h>

#import "LibrePaintStoredPreview.h"

static int failures = 0;

static void expectEntry(NSString *directory, NSString *file, NSInteger size, NSString *expected)
{
    NSString *entry = nil;
    NSData *data = LibrePaintStoredPreview([directory stringByAppendingPathComponent:file], size, &entry);
    NSString *content = data ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : nil;

    const BOOL ok = expected ? ([entry isEqualToString:expected] && [content isEqualToString:expected])
                             : (data == nil && entry == nil);
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAIL %s size %ld: expected %s, read entry %s with content %s\n", file.UTF8String,
                (long)size, expected ? expected.UTF8String : "(none)", entry ? entry.UTF8String : "(none)",
                content ? content.UTF8String : "(none)");
    }
}

int main(int argc, const char *argv[])
{
    @autoreleasepool {
        if (argc != 2) {
            fprintf(stderr, "usage: %s <fixture directory>\n", argv[0]);
            return 2;
        }
        NSString *fixtures = [NSString stringWithUTF8String:argv[1]];
        const NSInteger full = LibrePaintStoredPreviewFullSize;

        // Up to the stored preview size the small preview is read.
        expectEntry(fixtures, @"all.kra", 64, @"preview.png");
        expectEntry(fixtures, @"all.kra", 256, @"preview.png");
        expectEntry(fixtures, @"openraster.ora", 256, @"Thumbnails/thumbnail.png");

        // Larger requests and the Quick Look preview read the merged image.
        expectEntry(fixtures, @"all.kra", 257, @"mergedimage.png");
        expectEntry(fixtures, @"all.kra", full, @"mergedimage.png");
        expectEntry(fixtures, @"openraster.ora", 512, @"mergedimage.png");

        // The remaining stored image is the fallback in both directions.
        expectEntry(fixtures, @"merged-only.kra", 64, @"mergedimage.png");
        expectEntry(fixtures, @"thumbnail-only.ora", full, @"Thumbnails/thumbnail.png");

        // .krz stores the small preview only, and .procreate the image that
        // Procreate wrote; every size reads them.
        expectEntry(fixtures, @"compressed.krz", 64, @"preview.png");
        expectEntry(fixtures, @"compressed.krz", full, @"preview.png");
        expectEntry(fixtures, @"artwork.procreate", 64, @"QuickLook/Thumbnail.png");
        expectEntry(fixtures, @"artwork.procreate", full, @"QuickLook/Thumbnail.png");
        expectEntry(fixtures, @"no-preview.procreate", 256, nil);

        // .clip stores its preview as a PNG file in a database.
        for (NSNumber *size in @[@64, @(full)]) {
            NSString *entry = nil;
            NSData *data = LibrePaintStoredPreview([fixtures stringByAppendingPathComponent:@"artwork.clip"],
                                                   size.integerValue, &entry);
            const unsigned char signature[] = {0x89, 'P', 'N', 'G'};
            if (![entry isEqualToString:@"CanvasPreview"] || data.length < sizeof(signature)
                || memcmp(data.bytes, signature, sizeof(signature)) != 0) {
                ++failures;
                fprintf(stderr, "FAIL artwork.clip size %ld: no PNG\n", (long)size.integerValue);
            }
        }
        expectEntry(fixtures, @"no-preview.clip", 256, nil);

        // Documents without a stored image, unreadable files and empty
        // requests produce no data.
        expectEntry(fixtures, @"no-preview.kra", 256, nil);
        expectEntry(fixtures, @"no-preview.kra", full, nil);
        expectEntry(fixtures, @"missing.kra", 256, nil);
        expectEntry(fixtures, @"all.kra", 0, nil);

        // A miss must release the archive: repeat it more often than the
        // process may hold open files.
        for (int i = 0; i < 12000; ++i) {
            (void)LibrePaintStoredPreview([fixtures stringByAppendingPathComponent:@"no-preview.kra"], 256, NULL);
        }
        expectEntry(fixtures, @"all.kra", 256, @"preview.png");

        if (failures == 0) {
            printf("PASS\n");
        }
        return failures == 0 ? 0 : 1;
    }
}
