package org.somesic;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.IBinder;

public class PlaybackService extends Service
{
    public static final String ACTION_PLAY = "org.somesic.action.PLAY";
    public static final String ACTION_PAUSE = "org.somesic.action.PAUSE";
    public static final String ACTION_TOGGLE = "org.somesic.action.TOGGLE";
    public static final String ACTION_NEXT = "org.somesic.action.NEXT";
    public static final String ACTION_PREVIOUS = "org.somesic.action.PREVIOUS";
    public static final String ACTION_STOP = "org.somesic.action.STOP";

    private static final String CHANNEL_ID = "somesic_playback";
    private static final int NOTIFICATION_ID = 1;

    private static PlaybackService instance;
    private static String currentTitle = "SomeSic";
    private static String currentArtist = "";
    private static boolean currentPlaying = false;
    private static boolean hasTrack = false;
    private static long currentPositionMs = 0;
    private static long currentDurationMs = -1;

    private NotificationManager notificationManager;
    private MediaSession mediaSession;

    public static void updateState(String title, String artist, boolean playing, boolean hasTrackNow,
                                   long positionMs, long durationMs)
    {
        currentTitle = (title == null || title.isEmpty()) ? "SomeSic" : title;
        currentArtist = artist == null ? "" : artist;
        currentPlaying = playing;
        hasTrack = hasTrackNow;
        currentPositionMs = Math.max(0, positionMs);
        currentDurationMs = durationMs > 0 ? durationMs : -1;

        final PlaybackService service = instance;
        if (service != null)
            service.refreshNotification();
    }

    // Backward-compatible overload for older callers.
    public static void updateState(String title, String artist, boolean playing, boolean hasTrackNow)
    {
        updateState(title, artist, playing, hasTrackNow, currentPositionMs, currentDurationMs);
    }

    @Override
    public void onCreate()
    {
        super.onCreate();
        instance = this;
        notificationManager = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        createChannel();
        createMediaSession();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId)
    {
        if (intent != null)
            handleAction(intent.getAction());

        startForeground(NOTIFICATION_ID, buildNotification());
        refreshMediaSession();

        if (!currentPlaying && !hasTrack) {
            stopForeground(true);
            stopSelf();
            return START_NOT_STICKY;
        }

        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent)
    {
        return null;
    }

    @Override
    public void onDestroy()
    {
        if (mediaSession != null) {
            mediaSession.setActive(false);
            mediaSession.release();
            mediaSession = null;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N)
            stopForeground(STOP_FOREGROUND_REMOVE);
        else
            stopForeground(true);
        if (instance == this)
            instance = null;
        super.onDestroy();
    }

    private void handleAction(String action)
    {
        if (action == null)
            return;
        switch (action) {
            case ACTION_PLAY:
            case ACTION_PAUSE:
            case ACTION_TOGGLE:
                SomeSicActivity.nativeOnMediaAction("toggle");
                break;
            case ACTION_NEXT:
                SomeSicActivity.nativeOnMediaAction("next");
                break;
            case ACTION_PREVIOUS:
                SomeSicActivity.nativeOnMediaAction("previous");
                break;
            case ACTION_STOP:
                SomeSicActivity.nativeOnMediaAction("stop");
                break;
            default:
                break;
        }
    }

    private void createChannel()
    {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel channel = new NotificationChannel(
                    CHANNEL_ID,
                    "Playback",
                    NotificationManager.IMPORTANCE_LOW);
            channel.setDescription("Media playback controls");
            channel.setShowBadge(false);
            channel.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
            if (notificationManager != null)
                notificationManager.createNotificationChannel(channel);
        }
    }

    private void createMediaSession()
    {
        mediaSession = new MediaSession(this, "SomeSic");
        mediaSession.setCallback(new MediaSession.Callback() {
            @Override
            public void onPlay() { SomeSicActivity.nativeOnMediaAction("play"); }
            @Override
            public void onPause() { SomeSicActivity.nativeOnMediaAction("pause"); }
            @Override
            public void onSkipToNext() { SomeSicActivity.nativeOnMediaAction("next"); }
            @Override
            public void onSkipToPrevious() { SomeSicActivity.nativeOnMediaAction("previous"); }
            @Override
            public void onStop() { SomeSicActivity.nativeOnMediaAction("stop"); }
            @Override
            public void onSeekTo(long pos) { SomeSicActivity.nativeOnMediaSeek(pos); }
        });
        mediaSession.setActive(true);
    }

    private void refreshMediaSession()
    {
        if (mediaSession == null)
            return;

        MediaMetadata.Builder metaBuilder = new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_TITLE, currentTitle)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, currentArtist);
        if (currentDurationMs > 0)
            metaBuilder.putLong(MediaMetadata.METADATA_KEY_DURATION, currentDurationMs);
        mediaSession.setMetadata(metaBuilder.build());

        long actions = PlaybackState.ACTION_PLAY_PAUSE
                | PlaybackState.ACTION_PLAY
                | PlaybackState.ACTION_PAUSE
                | PlaybackState.ACTION_SKIP_TO_NEXT
                | PlaybackState.ACTION_SKIP_TO_PREVIOUS
                | PlaybackState.ACTION_STOP
                | PlaybackState.ACTION_SEEK_TO;
        long position = currentDurationMs > 0
                ? Math.min(currentPositionMs, currentDurationMs)
                : Math.max(0, currentPositionMs);
        PlaybackState state = new PlaybackState.Builder()
                .setActions(actions)
                .setState(currentPlaying ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED,
                        position, currentPlaying ? 1.0f : 0.0f)
                .build();
        mediaSession.setPlaybackState(state);
        mediaSession.setActive(true);
    }

    private void refreshNotification()
    {
        refreshMediaSession();
        if (notificationManager != null)
            notificationManager.notify(NOTIFICATION_ID, buildNotification());
    }

    private PendingIntent serviceAction(String action, int requestCode)
    {
        Intent intent = new Intent(this, PlaybackService.class);
        intent.setAction(action);
        int flags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M)
            flags |= PendingIntent.FLAG_IMMUTABLE;
        return PendingIntent.getService(this, requestCode, intent, flags);
    }

    private Notification buildNotification()
    {
        Intent launchIntent = new Intent(this, SomeSicActivity.class);
        launchIntent.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        int pendingFlags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M)
            pendingFlags |= PendingIntent.FLAG_IMMUTABLE;
        PendingIntent contentIntent = PendingIntent.getActivity(this, 0, launchIntent, pendingFlags);

        Notification.Builder builder;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            builder = new Notification.Builder(this, CHANNEL_ID);
        else
            builder = new Notification.Builder(this);

        String text = (currentArtist == null || currentArtist.isEmpty())
                ? (currentPlaying ? "Playing" : "Paused")
                : currentArtist;

        Notification.Action prevAction = new Notification.Action.Builder(
                android.R.drawable.ic_media_previous, "Previous", serviceAction(ACTION_PREVIOUS, 1)).build();
        Notification.Action playPauseAction = new Notification.Action.Builder(
                currentPlaying ? android.R.drawable.ic_media_pause : android.R.drawable.ic_media_play,
                currentPlaying ? "Pause" : "Play",
                serviceAction(ACTION_TOGGLE, 2)).build();
        Notification.Action nextAction = new Notification.Action.Builder(
                android.R.drawable.ic_media_next, "Next", serviceAction(ACTION_NEXT, 3)).build();

        builder.setContentTitle(currentTitle)
                .setContentText(text)
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setContentIntent(contentIntent)
                .setOngoing(currentPlaying)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .setOnlyAlertOnce(true)
                .addAction(prevAction)
                .addAction(playPauseAction)
                .addAction(nextAction)
                .setStyle(new Notification.MediaStyle()
                        .setMediaSession(mediaSession != null ? mediaSession.getSessionToken() : null)
                        .setShowActionsInCompactView(0, 1, 2));

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            builder.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);

        return builder.build();
    }
}
