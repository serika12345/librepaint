/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "clipstoredpreview.h"

#include <stdlib.h>
#include <string.h>

#include <sqlite3.h>

/* The database holds the layer properties and previews, never the pixels. */
static const uint64_t maximumDatabaseSize = 512u * 1024u * 1024u;

static uint64_t bigEndian64(const unsigned char *p)
{
    uint64_t value = 0;
    int i;
    for (i = 0; i < 8; ++i) {
        value = (value << 8) | p[i];
    }
    return value;
}

/* A damaged schema can turn the query into one that never ends. */
static int stopQuery(void *context)
{
    (void)context;
    return 1;
}

static unsigned char *previewFromDatabase(unsigned char *bytes, size_t size, size_t *pngSize)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *statement = NULL;
    unsigned char *png = NULL;

    if (sqlite3_open_v2(":memory:", &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK
        && sqlite3_deserialize(db, "main", bytes, (sqlite3_int64)size, (sqlite3_int64)size,
                               SQLITE_DESERIALIZE_READONLY) == SQLITE_OK) {
        sqlite3_progress_handler(db, 10000000, stopQuery, NULL);
        if (sqlite3_prepare_v2(db, "SELECT ImageData FROM CanvasPreview LIMIT 1", -1, &statement, NULL) == SQLITE_OK
            && sqlite3_step(statement) == SQLITE_ROW) {
            const void *data = sqlite3_column_blob(statement, 0);
            const int dataSize = sqlite3_column_bytes(statement, 0);
            if (data && dataSize > 0 && (png = malloc((size_t)dataSize))) {
                memcpy(png, data, (size_t)dataSize);
                *pngSize = (size_t)dataSize;
            }
        }
    }
    sqlite3_finalize(statement);
    sqlite3_close(db);
    return png;
}

unsigned char *clipStoredPreview(ClipReadAt readAt, void *context, uint64_t fileSize, size_t *pngSize)
{
    /* "CSFCHUNK", u64 file size, u64 position of the first chunk. Each chunk
     * has an eight byte name and a u64 payload size. Numbers are big endian. */
    unsigned char header[24];
    uint64_t position;

    *pngSize = 0;
    if (fileSize < sizeof(header) || !readAt(context, 0, header, sizeof(header))
        || memcmp(header, "CSFCHUNK", 8) != 0) {
        return NULL;
    }
    position = bigEndian64(header + 16);
    while (position <= fileSize && fileSize - position >= 16) {
        unsigned char chunk[16];
        uint64_t size;
        if (!readAt(context, position, chunk, sizeof(chunk)) || memcmp(chunk, "CHNK", 4) != 0) {
            return NULL;
        }
        position += sizeof(chunk);
        size = bigEndian64(chunk + 8);
        if (size > fileSize - position) {
            return NULL;
        }
        if (memcmp(chunk, "CHNKSQLi", 8) == 0) {
            unsigned char *database;
            unsigned char *png = NULL;
            if (size == 0 || size > maximumDatabaseSize || !(database = malloc((size_t)size))) {
                return NULL;
            }
            if (readAt(context, position, database, (size_t)size)) {
                png = previewFromDatabase(database, (size_t)size, pngSize);
            }
            free(database);
            return png;
        }
        position += size;
    }
    return NULL;
}
