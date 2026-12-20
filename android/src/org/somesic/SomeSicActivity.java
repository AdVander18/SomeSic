package org.somesic;

import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;

import org.qtproject.qt.android.bindings.QtActivity;

public class SomeSicActivity extends QtActivity
{
    private static final int REQUEST_OPEN_DOCUMENT_TREE = 1001;
    private static final int REQUEST_OPEN_DOCUMENT_TREE_DOWNLOAD = 1002;
    private static final int REQUEST_VK_LOGIN = 1003;

    private static SomeSicActivity instance;
    private static boolean playbackServiceActive;
    private static String lastTitle = "SomeSic";
    private static String lastArtist = "";
    private static boolean lastPlaying = false;
    private static boolean lastHasTrack = false;

    static native void nativeOnFolderPicked(String uri);

    static native void nativeOnDownloadFolderPicked(String uri);

    static native void nativeOnVkTokenReceived(String token);

    static native void nativeOnMediaAction(String action);

    static native void nativeOnMediaSeek(long positionMs);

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

    @Override
    public boolean dispatchKeyEvent(KeyEvent event)
    {
        // System/hardware Back must never finish the activity: Qt would otherwise
        // forward the key to QML or let the default Activity handling close the app.
        // Consuming it here and moving the task to the background keeps the Qt event
        // loop and PlaybackService running, so the current track keeps playing.
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled())
                moveToBackground();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed()
    {
        // Fallback for devices/ROMs that deliver Back straight to onBackPressed()
        // without going through dispatchKeyEvent().
        moveToBackground();
    }

    private void moveToBackground()
    {
        // With nonRoot=true this also works when the activity is not the task root.
        // The activity is not finished: it stays in the task and the playback
        // service remains in the foreground.
        if (moveTaskToBack(true))
            return;

        // Last resort on unusual launchers: emulate Home instead of closing the app.
        final Intent home = new Intent(Intent.ACTION_MAIN);
        home.addCategory(Intent.CATEGORY_HOME);
        home.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        startActivity(home);
    }

    public static void setPlaybackActive(boolean active)
    {
        setPlaybackState(active, lastTitle, lastArtist, lastPlaying, 0, -1);
    }

    public static void setPlaybackState(boolean active, String title, String artist, boolean playing)
    {
        setPlaybackState(active, title, artist, playing, 0, -1);
    }

    public static void setPlaybackState(boolean active, String title, String artist, boolean playing,
                                        long positionMs, long durationMs)
    {
        final SomeSicActivity activity = instance;
        lastHasTrack = active;
        lastTitle = (title == null || title.isEmpty()) ? "SomeSic" : title;
        lastArtist = artist == null ? "" : artist;
        lastPlaying = playing;

        if (activity == null)
            return;

        final Intent intent = new Intent(activity, PlaybackService.class);
        PlaybackService.updateState(lastTitle, lastArtist, lastPlaying, lastHasTrack, positionMs, durationMs);

        if (active) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
                activity.startForegroundService(intent);
            else
                activity.startService(intent);
            playbackServiceActive = true;
        } else {
            activity.stopService(intent);
            playbackServiceActive = false;
        }
    }

    public static void pickFolder()
    {
        startTreePicker(REQUEST_OPEN_DOCUMENT_TREE);
    }

    public static void pickDownloadFolder()
    {
        startTreePicker(REQUEST_OPEN_DOCUMENT_TREE_DOWNLOAD);
    }

    public static boolean startVkLogin()
    {
        final SomeSicActivity activity = instance;
        if (activity == null)
            return false;

        activity.runOnUiThread(() -> {
            final Intent intent = new Intent(activity, VkLoginActivity.class);
            activity.startActivityForResult(intent, REQUEST_VK_LOGIN);
        });
        return true;
    }

    private static void startTreePicker(int requestCode)
    {
        final SomeSicActivity activity = instance;
        if (activity == null)
            return;

        activity.runOnUiThread(() -> {
            final Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
            activity.startActivityForResult(intent, requestCode);
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data)
    {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode == REQUEST_VK_LOGIN) {
            if (resultCode == RESULT_OK && data != null) {
                final String token = data.getStringExtra(VkLoginActivity.EXTRA_TOKEN);
                nativeOnVkTokenReceived(token == null ? "" : token);
            } else {
                nativeOnVkTokenReceived("");
            }
            return;
        }

        if (requestCode != REQUEST_OPEN_DOCUMENT_TREE
                && requestCode != REQUEST_OPEN_DOCUMENT_TREE_DOWNLOAD) {
            return;
        }

        final boolean downloadFolder = requestCode == REQUEST_OPEN_DOCUMENT_TREE_DOWNLOAD;
        final int permissionFlags = Intent.FLAG_GRANT_READ_URI_PERMISSION
                | (downloadFolder ? Intent.FLAG_GRANT_WRITE_URI_PERMISSION : 0);

        if (resultCode == RESULT_OK && data != null) {
            final Uri uri = data.getData();
            if (uri != null) {
                try {
                    getContentResolver().takePersistableUriPermission(uri, permissionFlags);
                } catch (SecurityException ignored) {
                    // Some providers do not grant persistable access; the URI
                    // is still usable for this session.
                }
                if (downloadFolder)
                    nativeOnDownloadFolderPicked(uri.toString());
                else
                    nativeOnFolderPicked(uri.toString());
                return;
            }
        }

        if (downloadFolder)
            nativeOnDownloadFolderPicked("");
        else
            nativeOnFolderPicked("");
    }
}
