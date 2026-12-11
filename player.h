#pragma once

#include <QAudioOutput>
#include <QElapsedTimer>
#include <QFile>
#include <QMediaPlayer>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVector>

#include "songmodel.h"

class ListeningStats;
class QNetworkReply;

class Player : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString title READ title NOTIFY trackChanged)
    Q_PROPERTY(QString artist READ artist NOTIFY trackChanged)
    Q_PROPERTY(QString source READ source NOTIFY trackChanged)
    Q_PROPERTY(bool hasTrack READ hasTrack NOTIFY trackChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playbackStateChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY playbackStateChanged)
    // true, пока сетевой трек (HLS) скачивается в локальный кэш.
    Q_PROPERTY(bool loadingTrack READ loadingTrack NOTIFY loadingTrackChanged)
    Q_PROPERTY(qint64 position READ position NOTIFY positionChanged)
    Q_PROPERTY(qint64 duration READ duration NOTIFY durationChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(bool shuffleEnabled READ shuffleEnabled WRITE setShuffleEnabled NOTIFY shuffleEnabledChanged)
    // Следующие песни в фактическом порядке воспроизведения.
    // В обычном режиме — песни после текущей по порядку плейлиста.
    // В shuffle — песни после текущей в перемешанной очереди.
    Q_PROPERTY(QVariantList upcomingSongs READ upcomingSongs NOTIFY upcomingSongsChanged)

public:
    explicit Player(QObject *parent = nullptr);
    ~Player() override;

    void setPlaylist(const QVector<Song> &songs);
    void setListeningStats(ListeningStats *stats);

    QString title() const { return m_title; }
    QString artist() const { return m_artist; }
    QString source() const { return m_source; }
    bool hasTrack() const { return !m_source.isEmpty(); }

    bool playing() const { return m_player.playbackState() == QMediaPlayer::PlayingState; }
    bool paused() const { return m_player.playbackState() == QMediaPlayer::PausedState; }
    bool loadingTrack() const { return m_loadingTrack; }
    qint64 position() const { return m_player.position(); }
    qint64 duration() const { return m_player.duration(); }
    QString errorText() const { return m_errorText; }

    bool shuffleEnabled() const { return m_shuffleEnabled; }
    void setShuffleEnabled(bool enabled);

    QVariantList upcomingSongs() const;

    Q_INVOKABLE void play(const QString &source, const QString &title, const QString &artist);
    Q_INVOKABLE void togglePlayPause();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void seek(qint64 position);
    Q_INVOKABLE void playNext();
    Q_INVOKABLE void playPrevious();
    Q_INVOKABLE void toggleShuffle();

    // Досрочно сохраняет накопленное время текущего трека
    // (используется при выходе из приложения / уходе в фон).
    void flushListeningTime();

signals:
    void trackChanged();
    void playbackStateChanged();
    void loadingTrackChanged();
    void positionChanged();
    void durationChanged();
    void errorTextChanged();
    void shuffleEnabledChanged();
    void upcomingSongsChanged();

private:
    void playIndex(int index, bool restart);
    void playQueuePosition(int position, bool restart);

    // HLS-треки SoundCloud отдаются только как плейлист из fMP4-фрагментов.
    // Плеер Qt/FFmpeg зависает при перемотке внутри такого HLS, поэтому
    // трек скачивается целиком в один локальный файл и играется с диска:
    // перемотка работает мгновенно и без сети.
    void startPlayback(const QString &source, bool restart);
    void ensureLocalMedia(const QString &source);
    void fetchHlsPlaylist(const QString &source, const QString &playlistUrl, int depth);
    void startHlsSegments(const QString &source, const QUrl &baseUrl,
                          const QUrl &mapUrl, const QVector<QUrl> &segments);
    void downloadNextSegment();
    void applyLocalMedia(const QString &source, const QString &path);
    void failLocalMedia(const QString &source);
    void cancelDownload();
    void setLoadingTrack(bool loading);
    static bool isHlsSource(const QString &source);
    QString mediaCacheDir();
    QString cachedMediaPath(const QString &source);
    void cleanupMediaCache();

    void rebuildQueue(bool anchorCurrent = false);

    int indexOfSource(const QString &source) const;
    void setErrorText(const QString &text);
    static QUrl urlFromSource(const QString &source);

    void startListeningSession(const QString &source, const QString &title,
                               const QString &artist);
    void endListeningSession();
    void stopListeningClock();

    QAudioOutput m_audioOutput;
    QMediaPlayer m_player;
    QString m_title;
    QString m_artist;
    QString m_source;
    QString m_errorText;

    // Загрузка HLS-потока в локальный кэш.
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_downloadReply;
    QFile m_downloadFile;
    QString m_downloadSource;
    QString m_downloadPath;
    QString m_downloadPartPath;
    QVector<QUrl> m_downloadSegments;
    QUrl m_downloadMap;
    int m_downloadIndex = 0;
    quint64 m_downloadGeneration = 0;
    bool m_downloading = false;
    bool m_loadingTrack = false;
    QString m_cacheDir;

    QVector<Song> m_playlist;
    QVector<int> m_playQueue;
    int m_currentIndex = -1;
    int m_queuePosition = -1;
    bool m_shuffleEnabled = false;

    ListeningStats *m_listeningStats = nullptr;
    QElapsedTimer m_playClock;
    QTimer m_flushTimer;
    QString m_sessionSource;
    qint64 m_sessionMilliseconds = 0;
    bool m_clockRunning = false;
    bool m_sessionActive = false;
};