/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

package io.github.serika12345.librepaint;

import android.content.res.AssetFileDescriptor;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.graphics.Point;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;
import android.webkit.MimeTypeMap;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Shows the application's document folder in the system file picker and
 * file manager, with thumbnails for .kra, .krz, .ora, .procreate and .clip
 * documents.
 *
 * Android asks the provider that owns a file for its thumbnail, so an
 * application can supply thumbnails only for the folder it exposes itself.
 * The thumbnail is the preview image stored inside the document.
 */
public class LibrePaintDocumentsProvider extends DocumentsProvider {
    private static final String ROOT_ID = "documents";
    // The stored preview is at most this large on its longer side.
    private static final int STORED_PREVIEW_SIZE = 256;

    private static final String[] ROOT_COLUMNS = {
        Root.COLUMN_ROOT_ID, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_TITLE,
        Root.COLUMN_FLAGS, Root.COLUMN_ICON, Root.COLUMN_AVAILABLE_BYTES,
    };
    private static final String[] DOCUMENT_COLUMNS = {
        Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE,
        Document.COLUMN_FLAGS, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED,
    };

    private File baseDirectory() throws FileNotFoundException {
        File directory = getContext().getExternalFilesDir(null);
        if (directory == null) {
            throw new FileNotFoundException("the document folder is not available");
        }
        return directory;
    }

    // A document id is ROOT_DOCUMENT_ID for the document folder and
    // ROOT_DOCUMENT_ID + "/" + the path below it for everything else. The id
    // is a path segment of the document URI, so it is never empty.
    private static final String ROOT_DOCUMENT_ID = "root";

    private File fileFor(String documentId) throws FileNotFoundException {
        File base = baseDirectory();
        File file;
        if (documentId.equals(ROOT_DOCUMENT_ID)) {
            file = base;
        } else if (documentId.startsWith(ROOT_DOCUMENT_ID + "/")) {
            file = new File(base, documentId.substring(ROOT_DOCUMENT_ID.length() + 1));
        } else {
            throw new FileNotFoundException("no such document: " + documentId);
        }
        try {
            String basePath = base.getCanonicalPath();
            String path = file.getCanonicalPath();
            if (!path.equals(basePath) && !path.startsWith(basePath + File.separator)) {
                throw new FileNotFoundException("outside the document folder: " + documentId);
            }
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
        if (!file.exists()) {
            throw new FileNotFoundException("no such document: " + documentId);
        }
        return file;
    }

    private String idFor(File file) throws FileNotFoundException {
        String basePath = baseDirectory().getAbsolutePath();
        String path = file.getAbsolutePath();
        return path.equals(basePath)
            ? ROOT_DOCUMENT_ID
            : ROOT_DOCUMENT_ID + "/" + path.substring(basePath.length() + 1);
    }

    private static String extension(String name) {
        int dot = name.lastIndexOf('.');
        return dot < 0 ? "" : name.substring(dot + 1).toLowerCase(Locale.ROOT);
    }

    private static boolean hasStoredPreview(File file) {
        String extension = extension(file.getName());
        return extension.equals("kra") || extension.equals("krz") || extension.equals("ora")
            || extension.equals("procreate") || extension.equals("clip");
    }

    private static String mimeType(File file) {
        if (file.isDirectory()) {
            return Document.MIME_TYPE_DIR;
        }
        String extension = extension(file.getName());
        // .krz belongs to application/x-krita in the shared MIME database.
        if (extension.equals("kra") || extension.equals("krz")) {
            return "application/x-krita";
        }
        if (extension.equals("procreate")) {
            return "application/x-procreate";
        }
        if (extension.equals("ora")) {
            return "image/openraster";
        }
        if (extension.equals("clip")) {
            return "image/vnd.clip";
        }
        String known = MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
        return known != null ? known : "application/octet-stream";
    }

    private void addRow(MatrixCursor cursor, File file) throws FileNotFoundException {
        int flags = 0;
        if (file.isDirectory()) {
            flags |= Document.FLAG_DIR_SUPPORTS_CREATE;
        } else {
            flags |= Document.FLAG_SUPPORTS_WRITE;
            if (hasStoredPreview(file)) {
                flags |= Document.FLAG_SUPPORTS_THUMBNAIL;
            }
        }
        if (!idFor(file).equals(ROOT_DOCUMENT_ID)) {
            flags |= Document.FLAG_SUPPORTS_DELETE;
        }
        cursor.newRow()
            .add(Document.COLUMN_DOCUMENT_ID, idFor(file))
            .add(Document.COLUMN_DISPLAY_NAME,
                 idFor(file).equals(ROOT_DOCUMENT_ID) ? applicationLabel() : file.getName())
            .add(Document.COLUMN_MIME_TYPE, mimeType(file))
            .add(Document.COLUMN_FLAGS, flags)
            .add(Document.COLUMN_SIZE, file.isDirectory() ? null : file.length())
            .add(Document.COLUMN_LAST_MODIFIED, file.lastModified());
    }

    private String applicationLabel() {
        return getContext().getApplicationInfo().loadLabel(getContext().getPackageManager()).toString();
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public Cursor queryRoots(String[] projection) throws FileNotFoundException {
        MatrixCursor cursor = new MatrixCursor(projection != null ? projection : ROOT_COLUMNS);
        cursor.newRow()
            .add(Root.COLUMN_ROOT_ID, ROOT_ID)
            .add(Root.COLUMN_DOCUMENT_ID, ROOT_DOCUMENT_ID)
            .add(Root.COLUMN_TITLE, applicationLabel())
            .add(Root.COLUMN_FLAGS, Root.FLAG_SUPPORTS_CREATE | Root.FLAG_SUPPORTS_IS_CHILD)
            .add(Root.COLUMN_ICON, getContext().getApplicationInfo().icon)
            .add(Root.COLUMN_AVAILABLE_BYTES, baseDirectory().getFreeSpace());
        return cursor;
    }

    @Override
    public Cursor queryDocument(String documentId, String[] projection) throws FileNotFoundException {
        MatrixCursor cursor = new MatrixCursor(projection != null ? projection : DOCUMENT_COLUMNS);
        addRow(cursor, fileFor(documentId));
        return cursor;
    }

    @Override
    public Cursor queryChildDocuments(String parentDocumentId, String[] projection, String sortOrder)
            throws FileNotFoundException {
        MatrixCursor cursor = new MatrixCursor(projection != null ? projection : DOCUMENT_COLUMNS);
        File[] children = fileFor(parentDocumentId).listFiles();
        if (children != null) {
            for (File child : children) {
                addRow(cursor, child);
            }
        }
        return cursor;
    }

    @Override
    public boolean isChildDocument(String parentDocumentId, String documentId) {
        return documentId.startsWith(parentDocumentId + "/");
    }

    @Override
    public String getDocumentType(String documentId) throws FileNotFoundException {
        return mimeType(fileFor(documentId));
    }

    @Override
    public ParcelFileDescriptor openDocument(String documentId, String mode, CancellationSignal signal)
            throws FileNotFoundException {
        return ParcelFileDescriptor.open(fileFor(documentId), ParcelFileDescriptor.parseMode(mode));
    }

    @Override
    public String createDocument(String parentDocumentId, String mimeType, String displayName)
            throws FileNotFoundException {
        File parent = fileFor(parentDocumentId);
        String name = new File(displayName).getName();
        File file = new File(parent, name);
        for (int copy = 1; file.exists(); copy++) {
            int dot = name.lastIndexOf('.');
            String stem = dot < 0 ? name : name.substring(0, dot);
            String suffix = dot < 0 ? "" : name.substring(dot);
            file = new File(parent, stem + " (" + copy + ")" + suffix);
        }
        try {
            boolean created = Document.MIME_TYPE_DIR.equals(mimeType) ? file.mkdir() : file.createNewFile();
            if (!created) {
                throw new FileNotFoundException("cannot create " + displayName);
            }
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
        return idFor(file);
    }

    @Override
    public void deleteDocument(String documentId) throws FileNotFoundException {
        if (documentId.equals(ROOT_DOCUMENT_ID)) {
            throw new FileNotFoundException("the document folder cannot be deleted");
        }
        File file = fileFor(documentId);
        File[] children = file.listFiles();
        if ((children != null && children.length > 0) || !file.delete()) {
            throw new FileNotFoundException("cannot delete " + documentId);
        }
    }

    @Override
    public AssetFileDescriptor openDocumentThumbnail(String documentId, Point sizeHint, CancellationSignal signal)
            throws FileNotFoundException {
        File document = fileFor(documentId);
        if (!hasStoredPreview(document)) {
            throw new FileNotFoundException("no stored preview: " + documentId);
        }

        boolean large = sizeHint != null && Math.max(sizeHint.x, sizeHint.y) > STORED_PREVIEW_SIZE;
        File directory = new File(getContext().getCacheDir(), "thumbnails");
        directory.mkdirs();
        // The cached file is named after the document state it was read from.
        File cached = new File(directory, Integer.toHexString(document.getAbsolutePath().hashCode())
            + "-" + document.lastModified() + "-" + document.length() + (large ? "-l" : "-s") + ".png");
        if (!cached.exists()) {
            File partial = new File(directory, cached.getName() + ".part");
            try {
                if (extension(document.getName()).equals("clip")) {
                    ClipStoredPreview.extract(document, new File(directory, cached.getName() + ".db"), partial);
                } else {
                    extractArchivedPreview(document, large, partial);
                }
            } catch (IOException e) {
                throw new FileNotFoundException(e.getMessage());
            }
            if (!partial.renameTo(cached)) {
                throw new FileNotFoundException("cannot store the thumbnail of " + documentId);
            }
        }
        ParcelFileDescriptor descriptor = ParcelFileDescriptor.open(cached, ParcelFileDescriptor.MODE_READ_ONLY);
        return new AssetFileDescriptor(descriptor, 0, AssetFileDescriptor.UNKNOWN_LENGTH);
    }

    private static void extractArchivedPreview(File document, boolean large, File target) throws IOException {
        // .kra and .krz store preview.png and .ora stores
        // Thumbnails/thumbnail.png; .kra and .ora also store mergedimage.png,
        // which larger thumbnails need. .procreate stores only the thumbnail
        // Procreate wrote at QuickLook/Thumbnail.png.
        String[] candidates = large
            ? new String[] {"mergedimage.png", "preview.png", "Thumbnails/thumbnail.png",
                            "QuickLook/Thumbnail.png"}
            : new String[] {"preview.png", "Thumbnails/thumbnail.png", "QuickLook/Thumbnail.png",
                            "mergedimage.png"};
        try (ZipFile archive = new ZipFile(document)) {
            ZipEntry entry = null;
            for (String name : candidates) {
                entry = archive.getEntry(name);
                if (entry != null) {
                    break;
                }
            }
            if (entry == null) {
                throw new IOException("no stored preview: " + document.getName());
            }
            try (InputStream input = archive.getInputStream(entry);
                 FileOutputStream output = new FileOutputStream(target)) {
                byte[] buffer = new byte[65536];
                for (int count; (count = input.read(buffer)) > 0; ) {
                    output.write(buffer, 0, count);
                }
            }
        }
    }
}
