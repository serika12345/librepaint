/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

package io.github.serika12345.librepaint;

import android.database.Cursor;
import android.database.SQLException;
import android.database.sqlite.SQLiteDatabase;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;

/**
 * Reads the preview that CLIP STUDIO PAINT stored in a .clip file. The file
 * is a sequence of chunks, and one of them is an SQLite database whose table
 * CanvasPreview holds the preview as a PNG file.
 */
final class ClipStoredPreview {
    // A row that Android returns fits into a window of 2 MiB, so the image is
    // read in pieces.
    private static final int PIECE_SIZE = 1 << 20;

    private ClipStoredPreview() {
    }

    /**
     * Writes the stored PNG to output. The database is copied to the
     * temporary file database, which is removed again.
     */
    static void extract(File document, File database, File output) throws IOException {
        try {
            copyDatabase(document, database);
            copyPreview(database, output);
        } finally {
            database.delete();
        }
    }

    static void copyDatabase(File document, File database) throws IOException {
        try (RandomAccessFile input = new RandomAccessFile(document, "r")) {
            long length = input.length();
            if (length < 24 || !name(input).equals("CSFCHUNK")) {
                throw new IOException("not a .clip file");
            }
            input.readLong();
            long position = input.readLong();
            while (position >= 0 && position <= length - 16) {
                input.seek(position);
                String name = name(input);
                long size = input.readLong();
                position += 16;
                if (!name.startsWith("CHNK") || size < 0 || size > length - position) {
                    break;
                }
                if (name.equals("CHNKSQLi")) {
                    copy(input, size, database);
                    return;
                }
                position += size;
            }
        }
        throw new IOException("no database in the .clip file");
    }

    private static String name(RandomAccessFile input) throws IOException {
        byte[] name = new byte[8];
        input.readFully(name);
        return new String(name, StandardCharsets.ISO_8859_1);
    }

    private static void copy(RandomAccessFile input, long size, File target) throws IOException {
        try (OutputStream output = new FileOutputStream(target)) {
            byte[] buffer = new byte[65536];
            while (size > 0) {
                int count = input.read(buffer, 0, (int) Math.min(buffer.length, size));
                if (count <= 0) {
                    throw new IOException("truncated .clip file");
                }
                output.write(buffer, 0, count);
                size -= count;
            }
        }
    }

    private static void copyPreview(File database, File output) throws IOException {
        int flags = SQLiteDatabase.OPEN_READONLY | SQLiteDatabase.NO_LOCALIZED_COLLATORS;
        try (SQLiteDatabase db = SQLiteDatabase.openDatabase(database.getPath(), null, flags);
             OutputStream stream = new FileOutputStream(output)) {
            long size = 0;
            try (Cursor cursor = db.rawQuery("SELECT length(ImageData) FROM CanvasPreview LIMIT 1", null)) {
                if (cursor.moveToFirst()) {
                    size = cursor.getLong(0);
                }
            }
            if (size <= 0) {
                throw new IOException("no stored preview in the .clip file");
            }
            for (long offset = 0; offset < size; offset += PIECE_SIZE) {
                String piece = "SELECT substr(ImageData, " + (offset + 1) + ", " + PIECE_SIZE
                    + ") FROM CanvasPreview LIMIT 1";
                try (Cursor cursor = db.rawQuery(piece, null)) {
                    if (!cursor.moveToFirst()) {
                        throw new IOException("truncated preview in the .clip file");
                    }
                    stream.write(cursor.getBlob(0));
                }
            }
        } catch (SQLException e) {
            throw new IOException(e);
        }
    }
}
