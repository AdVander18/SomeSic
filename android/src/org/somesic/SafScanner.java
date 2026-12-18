package org.somesic;

import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Locale;

/**
 * Enumerates audio files inside a Storage Access Framework tree and reads
 * their bytes through ContentResolver. No direct filesystem access is used.
 */
public final class SafScanner
{
    private static final String TAG = "SomeSic";

    /**
     * Upper bound for the in-memory fallback. A FLAC file can be hundreds of
     * megabytes, and reading it fully into a byte array would risk an
     * OutOfMemoryError on a phone. Larger files are skipped here (their title
     * falls back to the file name) instead of crashing the scanner.
     */
    private static final int MAX_FALLBACK_BYTES = 24 * 1024 * 1024;

    private SafScanner()
    {
    }

    /**
     * Returns a flat array of quadruples: content URI, display name, size,
     * last-modified time (milliseconds since epoch, -1 when unknown).
     */
    public static String[] listAudioFiles(Context context, String treeUriString)
    {
        final ArrayList<String> result = new ArrayList<>();
        try {
            final Uri treeUri = Uri.parse(treeUriString);
            final String rootId = DocumentsContract.getTreeDocumentId(treeUri);
            walk(context, treeUri, rootId, result);
            return result.toArray(new String[0]);
        } catch (Throwable t) {
            Log.e(TAG, "Failed to scan tree " + treeUriString, t);
            return new String[0];
        }
    }

    private static void walk(Context context, Uri treeUri, String parentId,
                             ArrayList<String> result)
    {
        final Uri childrenUri =
                DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentId);
        final String[] projection = {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE,
                DocumentsContract.Document.COLUMN_LAST_MODIFIED
        };

        try (Cursor cursor = context.getContentResolver()
                .query(childrenUri, projection, null, null, null)) {
            if (cursor == null)
                return;

            while (cursor.moveToNext()) {
                final String documentId = cursor.getString(0);
                final String displayName = cursor.getString(1);
                final String mimeType = cursor.getString(2);
                final long size = cursor.isNull(3) ? -1 : cursor.getLong(3);
                final long lastModified = cursor.isNull(4) ? -1 : cursor.getLong(4);

                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mimeType)) {
                    walk(context, treeUri, documentId, result);
                } else if (displayName != null) {
                    final String lowerName = displayName.toLowerCase(Locale.ROOT);
                    if (lowerName.endsWith(".mp3") || lowerName.endsWith(".flac")
                            || lowerName.endsWith(".m4a")) {
                        final Uri documentUri =
                                DocumentsContract.buildDocumentUriUsingTree(treeUri, documentId);
                        result.add(documentUri.toString());
                        result.add(displayName);
                        result.add(Long.toString(size));
                        result.add(Long.toString(lastModified));
                    }
                }
            }
        } catch (Throwable t) {
            Log.e(TAG, "Failed to list children of " + parentId, t);
        }
    }

    /**
     * Returns a raw, seekable file descriptor for the given document, or -1 on
     * failure. The caller owns the returned descriptor and must close it.
     * Reading tags through a descriptor lets TagLib fetch only the small
     * header/trailer blocks instead of loading the whole song into memory.
     */
    public static int openFileDescriptor(Context context, String uriString)
    {
        ParcelFileDescriptor descriptor = null;
        try {
            descriptor = context.getContentResolver()
                    .openFileDescriptor(Uri.parse(uriString), "r");
            if (descriptor == null)
                return -1;

            final int fd = descriptor.detachFd();
            // Ownership of the descriptor has been transferred to the caller.
            descriptor = null;
            return fd;
        } catch (Throwable t) {
            Log.e(TAG, "Failed to open descriptor for " + uriString, t);
            return -1;
        } finally {
            if (descriptor != null) {
                try {
                    descriptor.close();
                } catch (Throwable ignored) {
                    // Nothing useful to do here.
                }
            }
        }
    }

    public static byte[] readFile(Context context, String uriString)
    {
        try (InputStream input = context.getContentResolver()
                     .openInputStream(Uri.parse(uriString));
             ByteArrayOutputStream output = new ByteArrayOutputStream(256 * 1024)) {
            if (input == null)
                return new byte[0];

            final byte[] buffer = new byte[64 * 1024];
            int read;
            while ((read = input.read(buffer)) != -1) {
                if (output.size() + read > MAX_FALLBACK_BYTES) {
                    Log.w(TAG, "File too large for tag fallback, skipped: " + uriString);
                    return new byte[0];
                }
                output.write(buffer, 0, read);
            }

            return output.toByteArray();
        } catch (Throwable t) {
            Log.e(TAG, "Failed to read " + uriString, t);
            return new byte[0];
        }
    }
}
