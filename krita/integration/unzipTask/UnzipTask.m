/*
 * This file is part of Krita
 *
 * Copyright (c) 2020 L. E. Segovia <amy@amyspark.me>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "UnzipTask.h"
#include "unzip.h"

NSData *UnzipTask(NSString *_Nonnull path, NSString *_Nonnull target) {
  // Spotlight plugins are sandboxed, trying to spawn unzip results in sandboxd
  // killing us

  NSData *output = nil;

  const unzFile zip =
      unzOpen64([path cStringUsingEncoding:NSUTF8StringEncoding]);

  if (zip != NULL) {
#ifdef DEBUG
    NSLog(@"Test... opened file successfully (%@)", path);
#endif
    int f = unzLocateFile(
        zip, [target cStringUsingEncoding:NSUTF8StringEncoding], 0);

    if (f == UNZ_OK) {
#ifdef DEBUG
      NSLog(@"Test... located %@ successfully (%@)", target, path);
#endif
      f = unzOpenCurrentFile(zip);

      if (f == UNZ_OK) {
#ifdef DEBUG
        NSLog(@"Test... opened %@ successfully (%@)", target, path);
#endif
        struct unz_file_info64_s fileInfo;

        f = unzGetCurrentFileInfo64(zip, &fileInfo, NULL, 0, NULL, 0, NULL, 0);

        if (f == UNZ_OK) {
#ifdef DEBUG
          NSLog(@"Test... %@ size: %llu", target, fileInfo.uncompressed_size);
#endif
          void *buf = malloc(fileInfo.uncompressed_size);

          f = unzReadCurrentFile(zip, buf,
                                 (unsigned)fileInfo.uncompressed_size);

          if (f == fileInfo.uncompressed_size) {
#ifdef DEBUG
            NSLog(@"Test... read %@ successfully, copying contents to buffer "
                  @"(%@)",
                  target, path);
#endif
            // The data takes the buffer over, so that a large image is held
            // in memory once.
            output = [[NSData alloc] initWithBytesNoCopy:buf
                                                  length:fileInfo.uncompressed_size
                                            freeWhenDone:YES];
            buf = NULL;
          }
#ifdef DEBUG
          else {
            NSLog(@"Test... failed to read (errno=%d) (%@)", f, target);
          }
#endif

          unzCloseCurrentFile(zip);

          free(buf);
        }
      }
    }

    // Close the archive also when the entry is absent: the callers try
    // several entry names in one long-lived extension process.
    unzClose(zip);
  }

  return output;
}
