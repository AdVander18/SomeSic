package org.somesic;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;

import org.qtproject.qt.android.bindings.QtActivity;

public class SomeSicActivity extends QtActivity
{
    private static final int REQUEST_OPEN_DOCUMENT_TREE = 1001;

    private static SomeSicActivity instance;

    static native void nativeOnFolderPicked(String uri);

    @Override
    public void onCreate(Bundle savedInstanceState)
    {
        instance = this;
        super.onCreate(savedInstanceState);
    }

    @Override
    protected void onDestroy()
    {
        super.onDestroy();
        if (instance == this)
            instance = null;
    }

    public static void pickFolder()
    {
        final SomeSicActivity activity = instance;
        if (activity == null)
            return;

        activity.runOnUiThread(() -> {
            final Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
            activity.startActivityForResult(intent, REQUEST_OPEN_DOCUMENT_TREE);
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data)
    {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode != REQUEST_OPEN_DOCUMENT_TREE)
            return;

        if (resultCode == RESULT_OK && data != null) {
            final Uri uri = data.getData();
            if (uri != null) {
                try {
                    getContentResolver().takePersistableUriPermission(
                            uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } catch (SecurityException ignored) {
                    // Some providers do not grant persistable access; the URI
                    // is still usable for this session.
                }
                nativeOnFolderPicked(uri.toString());
                return;
            }
        }

        nativeOnFolderPicked("");
    }
}
