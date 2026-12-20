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
#ifdef Q_OS_WIN
class PlayerAudioDeviceNotifier;
#endif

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

    // Called from platform media controls (Android notification / system transport controls).
    void handleMediaAction(const QString &action);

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
    // Плеер не смог открыть трек с этим источником. Удалённые каталоги
    // (VK) используют подписанные ссылки с ограниченным сроком жизни,
    // поэтому владелец источника может получить свежий адрес и повторить
    // запуск (см. подключение в main.cpp).
    void playbackFailed(const QString &source);

private:
#ifdef Q_OS_WIN
    friend class PlayerAudioDeviceNotifier;
#endif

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
    // Сохраняет целиком полученный прогрессивный поток (MP3 и т.п.) в кэш.
    void saveDirectMedia(const QString &source, const QByteArray &data);
    void cancelDownload();
    // Сбрасывает всё состояние HLS-загрузки (ответ, .part-файл, сегменты).
    void resetDownloadState();
    void setLoadingTrack(bool loading);
    static bool isHlsSource(const QString &source);
    // Восстановление после обрыва сетевого потока посреди трека: открывает
    // источник заново (или скачивает его в кэш, если поток рвётся повторно)
    // и продолжает с указанной позиции.
    void recoverNetworkStream(qint64 position);
    // Новая попытка воспроизведения с чистого листа: счётчик восстановлений
    // и отложенная позиция больше не нужны.
    void resetStreamRecovery();
    // Стабильный locator SoundCloud для текущего трека (пусто для локальных
    // файлов): по нему перед воспроизведением запрашивается свежая
    // подписанная ссылка, потому что ссылки CDN живут несколько минут.
    QString refreshUrlForSource(const QString &source) const;
    QString mediaCacheDir();
    QString cachedMediaPath(const QString &source);

    void rebuildQueue(bool anchorCurrent = false);

#ifdef Q_OS_WIN
    // Windows: при подключении/отключении устройства воспроизведения
    // (наушники, колонка, Bluetooth-гарнитура) звук должен, как в обычных
    // приложениях, переезжать на системное устройство по умолчанию.
    // QAudioOutput фиксирует устройство при создании, поэтому переключаем сами.
    void handleDefaultAudioOutputChanged(const QString &deviceId);
    void applyDefaultAudioOutput();
#endif

    int indexOfSource(const QString &source) const;
    void setErrorText(const QString &text);
    static QUrl urlFromSource(const QString &source);

    void startListeningSession(const QString &source, const QString &title,
                               const QString &artist);
    void endListeningSession();
    void stopListeningClock();
    void maybeQualifySession();
    void syncSystemMediaControls(bool force = false);
    void syncAndroidPlaybackService(bool force = false);

    QAudioOutput m_audioOutput;
    QMediaPlayer m_player;
#ifdef Q_OS_WIN
    // Слушает системные уведомления WASAPI о смене устройства вывода
    // по умолчанию (подключение наушников, Bluetooth и т.п.).
    PlayerAudioDeviceNotifier *m_audioDeviceNotifier = nullptr;
    // Отложенная проверка: Qt обновляет свой кэш устройств с дебаунсом,
    // поэтому применять новое устройство нужно чуть позже уведомления.
    QTimer m_audioOutputCheckTimer;
    // Идентификатор эндпоинта из уведомления WASAPI. По нему устройство
    // ищется в списке Qt: у Bluetooth/USB эндпоинт может появляться в списке
    // с задержкой в несколько секунд после смены устройства по умолчанию.
    QString m_pendingAudioOutputId;
    int m_audioOutputRetriesLeft = 0;
#endif
    QString m_title;
    QString m_artist;
    QString m_source;
    QString m_errorText;

    qint64 m_lastAndroidSyncPosition = -1;
    bool m_lastAndroidSyncPlaying = false;
    qint64 m_lastAndroidSyncDuration = -1;
    QString m_lastAndroidSyncSource;

    // Загрузка HLS-потока в локальный кэш.
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_downloadReply;
    QFile m_downloadFile;
    QString m_downloadSource;
    QString m_downloadPath;
    QString m_downloadPartPath;
    // Свежий подписанный media URL, полученный из JSON-ответа SoundCloud
    // (используется как онлайн-фолбэк, если скачать HLS не удалось).
    QString m_downloadMediaUrl;
    QVector<QUrl> m_downloadSegments;
    QUrl m_downloadMap;
    int m_downloadIndex = 0;
    quint64 m_downloadGeneration = 0;
    bool m_downloading = false;
    bool m_loadingTrack = false;
    QString m_cacheDir;
    // Защита от бесконечного цикла перекачки при повреждённом кэше.
    QString m_cacheRetrySource;
    // Сколько раз текущий трек уже восстанавливали после обрыва сети,
    // и позиция, на которую нужно вернуться после повторного открытия.
    int m_streamRecoveryAttempts = 0;
    qint64 m_pendingResumePosition = 0;
    // Источник, для которого текущий сбой уже обработан: демуксер повторяет
    // одну и ту же ошибку на каждом шаге, пока не доиграет буфер.
    QString m_handledErrorSource;

    QVector<Song> m_playlist;
    QVector<int> m_playQueue;
    int m_currentIndex = -1;
    int m_queuePosition = -1;
    bool m_shuffleEnabled = false;

    ListeningStats *m_listeningStats = nullptr;
    QElapsedTimer m_playClock;
    QTimer m_flushTimer;
    QString m_sessionSource;
    // Стабильный locator SoundCloud текущей сессии: по нему статистика
    // узнаёт id трека, даже если ссылка на медиа подписана и меняется.
    QString m_sessionRefreshSource;
    QString m_sessionTitle;
    QString m_sessionArtist;
    qint64 m_sessionMilliseconds = 0;
    bool m_clockRunning = false;
    bool m_sessionActive = false;
    // Count a play only after Last.fm rule: half the duration or 4 minutes, whichever comes first.
    bool m_sessionCounted = false;
    // Android: only auto-resume after backgrounding when playback was active
    // before the app lost focus (avoids undoing an explicit user pause/stop).
    bool m_resumePlaybackOnBackground = false;
};
