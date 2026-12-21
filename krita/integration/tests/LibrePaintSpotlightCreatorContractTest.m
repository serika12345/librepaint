/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Contract: the creator that the Spotlight importer reports for documents
// with a version, without a version and without an editor.

#import <CoreServices/CoreServices.h>
#import <Foundation/Foundation.h>

Boolean GetMetadataForFile(void *thisInterface,
                           CFMutableDictionaryRef attributes,
                           CFStringRef contentTypeUTI,
                           CFStringRef pathToFile);

static int failures = 0;

static void expectCreator(NSString *directory, NSString *file, NSString *expected)
{
    NSMutableDictionary *attributes = [NSMutableDictionary dictionary];
    GetMetadataForFile(NULL, (__bridge CFMutableDictionaryRef)attributes, CFSTR("org.krita.kra"),
                       (__bridge CFStringRef)[directory stringByAppendingPathComponent:file]);
    NSString *creator = attributes[(__bridge NSString *)kMDItemCreator];
    const BOOL read = [attributes[(__bridge NSString *)kMDItemPixelWidth] isEqual:@2];
    if (!read || (creator != expected && ![creator isEqualToString:expected])) {
        ++failures;
        fprintf(stderr, "FAIL %s: expected creator %s, got %s (document read: %d)\n", file.UTF8String,
                expected ? expected.UTF8String : "(none)", creator ? creator.UTF8String : "(none)", read);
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
        expectCreator(fixtures, @"versioned.kra", @"Krita 5.2.0");
        expectCreator(fixtures, @"unversioned.kra", @"Krita");
        expectCreator(fixtures, @"anonymous.kra", nil);
        if (failures == 0) {
            printf("PASS\n");
        }
        return failures == 0 ? 0 : 1;
    }
}
