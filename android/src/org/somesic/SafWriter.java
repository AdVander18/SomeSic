package org.somesic;

import android.content.Context;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.util.Log;

import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Saves downloaded files into a Storage Access Framework tree. Direct
 * filesystem writes are not possible on modern Android, so a document is
 * created through DocumentsContract and filled with the bytes of the
 * temporary file prepared by the C++ downloader.
 */
public final class SafWriter
{
    private static final String TAG = "SomeSic";

    private SafWriter()
    {
    }

    /**
     * Creates a document in the selected tree and copies sourcePath into it.
     * Returns the new document URI, or an empty string on failure.
     */
    public static String copyFromFile(Context context, String treeUriString,
                                      String displayName, String mimeType,
                                      String sourcePath)
    {
        final Uri treeUri = Uri.parse(treeUriString);

        try {
            final Uri parent = DocumentsContract.buildDocumentUriUsingTree(
                    treeUri, DocumentsContract.getTreeDocumentId(treeUri));
            final Uri document = DocumentsContract.createDocument(
                    context.getContentResolver(), parent, mimeType, displayName);
            if (document == null) {
                Log.e(TAG, "createDocument returned null for " + displayName);
                return "";
            }

            try (InputStream input = new FileInputStream(sourcePath);
                 OutputStream output =
                         context.getContentResolver().openOutputStream(document, "w")) {
                if (output == null) {
                    Log.e(TAG, "openOutputStream returned null for " + document);
                    DocumentsContract.deleteDocument(context.getContentResolver(), document);
                    return "";
                }

                final byte[] buffer = new byte[64 * 1024];
                int read;
                while ((read = input.read(buffer)) != -1)
                    output.write(buffer, 0, read);
            } catch (Throwable t) {
                Log.e(TAG, "Failed to write " + document, t);
                DocumentsContract.deleteDocument(context.getContentResolver(), document);
                return "";
            }

            return document.toString();
        } catch (Throwable t) {
            Log.e(TAG, "Failed to save " + displayName + " into " + treeUriString, t);
            return "";
        }
    }
}
