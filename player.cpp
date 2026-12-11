#include "player.h"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>
#include <utility>

#include "listeningstats.h"

namespace {
// Как часто накопленное время отправляется в хранилище во время
// воспроизведения. Минутная гранулярность достаточна для статистики и
// заметно экономит записи на флеш-память Android.
constexpr int kListeningFlushIntervalMs = 60000;

// Cache files older than this are removed at startup.
constexpr int kMediaCacheMaxAgeDays = 7;
// Upper bound for the whole HLS cache so that a long listening history
// cannot grow it without limit (tracks are ~4 MB each).
constexpr qint64 kMediaCacheMaxBytes = 400LL * 1024 * 1024;

QString hlsUriAttribute(const QString &line)
{
    const QRegularExpression re(QStringLiteral("URI=\"([^\"]+)\""));
    const QRegularExpressionMatch match = re.match(line);
    return match.hasMatch() ? match.captured(1) : QString();
}
} // namespace

Player::Player(QObject *parent)
    : QObject(parent)
    , m_audioOutput(this)
    , m_player(this)
{
    m_player.setAudioOutput(&m_audioOutput);
    m_audioOutput.setVolume(1.0);

    m_flushTimer.setInterval(kListeningFlushIntervalMs);
    m_flushTimer.setSingleShot(false);
    connect(&m_flushTimer, &QTimer::timeout, this, &Player::flushListeningTime);

    connect(&m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                if (state == QMediaPlayer::PlayingState) {
                    if (!m_clockRunning) {
                        m_playClock.start();
                        m_clockRunning = true;
                    }
                    m_flushTimer.start();
                } else {
                    // Сворачиваем реально проигранное время в текущую сессию.
                    if (m_clockRunning) {
                        m_sessionMilliseconds += m_playClock.elapsed();
                        m_clockRunning = false;
                    }
                    m_flushTimer.stop();

                    if (state == QMediaPlayer::PausedState)
                        flushListeningTime();
                }
                emit playbackStateChanged();
            });
    connect(&m_player, &QMediaPlayer::positionChanged, this,
            [this](qint64) { emit positionChanged(); });
    connect(&m_player, &QMediaPlayer::durationChanged, this,
            [this](qint64) { emit durationChanged(); });
    connect(&m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString &message) {
                // A cached HLS file may be corrupt or use an unsupported
                // codec. Drop it and play the online stream instead.
                bool retrying = false;
                const QUrl current = m_player.source();
                if (current.isLocalFile() && !m_cacheDir.isEmpty()
                    && current.toLocalFile().startsWith(m_cacheDir + QLatin1Char('/'))) {
                    const QString local = current.toLocalFile();
                    QFile::remove(local);
                    if (!m_source.isEmpty()) {
                        retrying = true;
                        const QUrl remote(m_source);
                        QTimer::singleShot(0, this, [this, remote]() {
                            m_player.setSource(remote);
                            m_player.play();
                        });
                    }
                }
                if (!retrying)
                    setErrorText(message);
                endListeningSession();
                emit playbackStateChanged();
            });
    connect(&m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::EndOfMedia)
                    playNext();
            });

    // На Android при уходе в фон процесс может быть убит без вызова
    // деструкторов, поэтому сохраняемся сразу.
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive)
                        return;
                    flushListeningTime();
                    if (m_listeningStats)
                        m_listeningStats->saveNow();
                });
    }

    m_network.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
    cleanupMediaCache();
}

Player::~Player()
{
    cancelDownload();
    endListeningSession();
    if (m_listeningStats)
        m_listeningStats->saveNow();
}

void Player::setListeningStats(ListeningStats *stats)
{
    if (m_listeningStats == stats)
        return;

    endListeningSession();
    m_listeningStats = stats;
}

void Player::setPlaylist(const QVector<Song> &songs)
{
    m_playlist = songs;
    m_currentIndex = m_source.isEmpty() ? -1 : indexOfSource(m_source);
    rebuildQueue(/*anchorCurrent=*/true);
    emit upcomingSongsChanged();
}

void Player::setShuffleEnabled(bool enabled)
{
    if (m_shuffleEnabled == enabled)
        return;
    m_shuffleEnabled = enabled;
    // Якорь удерживает текущую песню на месте «сейчас играет»,
    // поэтому список следующих всегда = N-1 (или 0, если ничего не играет).
    rebuildQueue(/*anchorCurrent=*/true);
    emit shuffleEnabledChanged();
    emit upcomingSongsChanged();
}

void Player::toggleShuffle()
{
    setShuffleEnabled(!m_shuffleEnabled);
}

void Player::rebuildQueue(bool anchorCurrent)
{
    m_playQueue.clear();
    m_queuePosition = -1;

    if (m_playlist.isEmpty())
        return;

    const bool hasCurrent = anchorCurrent
                            && m_currentIndex >= 0
                            && m_currentIndex < m_playlist.size();

    m_playQueue.reserve(m_playlist.size());

    if (m_shuffleEnabled) {
        // 1) Текущая песня — в начало (если её нужно удержать).
        if (hasCurrent) {
            m_playQueue.append(m_currentIndex);
            m_queuePosition = 0;
        }

        // 2) Остальные — в отдельный буфер и Fisher–Yates.
        QVector<int> rest;
        rest.reserve(m_playlist.size() - (hasCurrent ? 1 : 0));
        for (int i = 0; i < m_playlist.size(); ++i) {
            if (hasCurrent && i == m_currentIndex)
                continue;
            rest.append(i);
        }

        for (int i = rest.size() - 1; i > 0; --i) {
            const int j = int(QRandomGenerator::global()->bounded(i + 1));
            if (i != j)
                std::swap(rest[i], rest[j]);
        }

        m_playQueue.append(rest);
    } else {
        // Линейный порядок. В этом режиме позиция текущей всегда
        // равна её индексу в плейлисте — количество «следующих»
        // детерминировано и совпадает с ожиданиями пользователя.
        m_playQueue.resize(m_playlist.size());
        for (int i = 0; i < m_playlist.size(); ++i)
            m_playQueue[i] = i;

        if (m_currentIndex >= 0 && m_currentIndex < m_playlist.size())
            m_queuePosition = m_currentIndex;
    }
}

QVariantList Player::upcomingSongs() const
{
    QVariantList result;

    // Панель очереди отображается только при player.hasTrack (см. QML),
    // значит текущая песня гарантированно есть. Если её вдруг нет
    // (плейлист заменили ресканом, а source не найден) — пустой список,
    // QML покажет «Нет следующих песен»; это корректное состояние.
    if (m_playQueue.isEmpty() || m_queuePosition < 0)
        return result;

    result.reserve(m_playQueue.size() - m_queuePosition - 1);
    for (int i = m_queuePosition + 1; i < m_playQueue.size(); ++i) {
        const int index = m_playQueue.at(i);
        if (index < 0 || index >= m_playlist.size())
            continue;

        const Song &song = m_playlist.at(index);
        QVariantMap map;
        map.insert(QStringLiteral("title"), song.title);
        map.insert(QStringLiteral("artist"), song.artist);
        map.insert(QStringLiteral("source"), song.source);
        result.append(map);
    }
    return result;
}

void Player::play(const QString &source, const QString &title, const QString &artist)
{
    if (source.isEmpty())
        return;

    setErrorText({});

    const int index = indexOfSource(source);
    if (index < 0) {
        // Песня не из плейлиста (например, прямой вызов) — играем без очереди.
        const bool sourceChanged = source != m_source;
        const bool startFresh = sourceChanged || !m_sessionActive
                                || m_player.playbackState() != QMediaPlayer::PausedState;

        if (sourceChanged) {
            m_source = source;
            m_title = title;
            m_artist = artist;
            startListeningSession(m_source, m_title, m_artist);
            emit trackChanged();
        } else if (startFresh) {
            startListeningSession(m_source, m_title, m_artist);
        }

        startPlayback(source, startFresh);
        return;
    }

    const int position = m_playQueue.indexOf(index);
    if (position < 0)
        return;

    playQueuePosition(position, false);
}

void Player::playQueuePosition(int position, bool restart)
{
    if (position < 0 || position >= m_playQueue.size())
        return;

    const int index = m_playQueue.at(position);
    if (index < 0 || index >= m_playlist.size())
        return;

    const Song &song = m_playlist.at(index);
    setErrorText({});
    m_queuePosition = position;
    m_currentIndex = index;

    const bool sourceChanged = song.source != m_source;
    const bool startFresh = restart || sourceChanged || !m_sessionActive
                            || m_player.playbackState() != QMediaPlayer::PausedState;

    if (sourceChanged) {
        m_source = song.source;
        m_title = song.title;
        m_artist = song.artist;
    }

    // Принудительный restart (next/prev), смена трека или запуск
    // с начала — новая сессия прослушивания с позиции 0.
    // Пауза того же трека продолжает уже начатую сессию.
    if (startFresh)
        startListeningSession(m_source, m_title, m_artist);

    if (sourceChanged)
        emit trackChanged();

    startPlayback(song.source, startFresh);
    emit upcomingSongsChanged();
}

void Player::playIndex(int index, bool restart)
{
    if (index < 0 || index >= m_playlist.size())
        return;

    const int position = m_playQueue.indexOf(index);
    if (position < 0)
        return;

    playQueuePosition(position, restart);
}

void Player::playNext()
{
    if (m_playQueue.isEmpty() || m_queuePosition < 0) {
        if (m_player.mediaStatus() == QMediaPlayer::EndOfMedia) {
            endListeningSession();
            m_player.setPosition(0);
        }
        return;
    }

    if (m_queuePosition + 1 >= m_playQueue.size()) {
        if (m_shuffleEnabled && m_playQueue.size() > 1) {
            // Конец shuffle-цикла. Делаем полную перетасовку БЕЗ anchor,
            // чтобы не зацикливаться на только что сыгравшей песне.
            const int endedIndex = m_currentIndex;
            m_currentIndex = -1;
            rebuildQueue(/*anchorCurrent=*/false);

            // Если тасовка случайно поставила закончившуюся песню в начало —
            // перекидываем её в конец, чтобы она не повторилась сразу.
            if (!m_playQueue.isEmpty()
                && m_playQueue.first() == endedIndex
                && m_playQueue.size() > 1) {
                m_playQueue.move(0, m_playQueue.size() - 1);
            }

            playQueuePosition(0, true);
            return;
        }
        endListeningSession();
        m_player.stop();
        m_player.setPosition(0);
        return;
    }

    playQueuePosition(m_queuePosition + 1, true);
}

void Player::stop()
{
    if (m_player.playbackState() == QMediaPlayer::StoppedState
        && m_player.mediaStatus() == QMediaPlayer::NoMedia)
        return;

    m_player.stop();
    cancelDownload();
    endListeningSession();
    emit playbackStateChanged();
}

void Player::playPrevious()
{
    if (m_playQueue.isEmpty() || m_queuePosition < 0) {
        if (!m_source.isEmpty())
            m_player.setPosition(0);
        return;
    }

    if (m_queuePosition == 0) {
        m_player.setPosition(0);
        return;
    }

    playQueuePosition(m_queuePosition - 1, true);
}

void Player::togglePlayPause()
{
    if (m_source.isEmpty() || m_loadingTrack)
        return;

    switch (m_player.playbackState()) {
    case QMediaPlayer::PlayingState:
        m_player.pause();
        break;
    case QMediaPlayer::PausedState:
        if (!m_sessionActive)
            startListeningSession(m_source, m_title, m_artist);
        m_player.play();
        break;
    case QMediaPlayer::StoppedState:
        if (m_player.mediaStatus() == QMediaPlayer::EndOfMedia)
            m_player.setPosition(0);
        if (!m_sessionActive)
            startListeningSession(m_source, m_title, m_artist);
        m_player.play();
        break;
    }
}

void Player::seek(qint64 position)
{
    if (m_source.isEmpty())
        return;
    m_player.setPosition(qMax<qint64>(0, position));
}

bool Player::isHlsSource(const QString &source)
{
    if (!source.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
        && !source.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        return false;
    }
    const QString path = QUrl(source).path().toLower();
    return path.endsWith(QStringLiteral(".m3u8"))
           || source.contains(QStringLiteral(".m3u8"), Qt::CaseInsensitive);
}

QString Player::mediaCacheDir()
{
    if (!m_cacheDir.isEmpty())
        return m_cacheDir;

    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty())
        base = QDir::tempPath();

    QDir dir(base + QStringLiteral("/soundcloud-hls"));
    if (!dir.exists())
        dir.mkpath(QStringLiteral("."));
    m_cacheDir = dir.absolutePath();
    return m_cacheDir;
}

QString Player::cachedMediaPath(const QString &source)
{
    const QUrl url(source);
    const QByteArray key = url.host().toUtf8() + '|' + url.path().toUtf8();
    const QByteArray hash =
        QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex();
    return mediaCacheDir() + QLatin1Char('/') + QString::fromLatin1(hash)
           + QStringLiteral(".mp4");
}

void Player::cleanupMediaCache()
{
    QDir dir(mediaCacheDir());
    if (!dir.exists())
        return;

    const QDateTime cutoff =
        QDateTime::currentDateTime().addDays(-kMediaCacheMaxAgeDays);
    QFileInfoList files = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo &file : files) {
        // Incomplete downloads left behind by a killed process are useless.
        if (file.suffix() == QStringLiteral("part")
            || file.lastModified() < cutoff) {
            QFile::remove(file.absoluteFilePath());
        }
    }

    // Keep the newest files if the cache exceeds its size budget.
    files = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    qint64 total = 0;
    for (const QFileInfo &file : files)
        total += file.size();
    if (total <= kMediaCacheMaxBytes)
        return;

    std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) {
        return a.lastModified() < b.lastModified();
    });
    for (const QFileInfo &file : files) {
        if (total <= kMediaCacheMaxBytes)
            break;
        total -= file.size();
        QFile::remove(file.absoluteFilePath());
    }
}

void Player::setLoadingTrack(bool loading)
{
    if (m_loadingTrack == loading)
        return;
    m_loadingTrack = loading;
    emit loadingTrackChanged();
}

void Player::cancelDownload()
{
    ++m_downloadGeneration;

    if (m_downloadReply) {
        m_downloadReply->disconnect(this);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }

    if (m_downloadFile.isOpen())
        m_downloadFile.close();
    if (!m_downloadPartPath.isEmpty()) {
        QFile::remove(m_downloadPartPath);
        m_downloadPartPath.clear();
    }

    m_downloading = false;
    m_downloadSource.clear();
    m_downloadPath.clear();
    m_downloadSegments.clear();
    m_downloadMap = QUrl();
    m_downloadIndex = 0;
    setLoadingTrack(false);
}

void Player::startPlayback(const QString &source, bool restart)
{
    if (isHlsSource(source)) {
        const QString cached = cachedMediaPath(source);
        const QFileInfo info(cached);
        if (info.exists() && info.size() > 4096) {
            // The whole track already lives in the local cache. Seeking in
            // a regular file is instant and reliable.
            cancelDownload();
            const QUrl local = QUrl::fromLocalFile(cached);
            if (m_player.source() != local) {
                m_player.stop();
                m_player.setSource(local);
            }
            if (restart)
                m_player.setPosition(0);
            m_player.play();
            return;
        }

        // SoundCloud only offers HLS, and Qt's FFmpeg HLS demuxer freezes
        // when seeking (especially to the middle of a track). Download the
        // track into one local fMP4 file first, then play it from disk.
        if (m_player.playbackState() != QMediaPlayer::StoppedState)
            m_player.stop();
        m_player.setSource(QUrl());
        ensureLocalMedia(source);
        return;
    }

    cancelDownload();

    const QUrl url = urlFromSource(source);
    if (m_player.source() != url) {
        m_player.stop();
        m_player.setSource(url);
    }
    if (restart)
        m_player.setPosition(0);
    m_player.play();
}

void Player::ensureLocalMedia(const QString &source)
{
    if (source.isEmpty())
        return;

    if (m_downloading && m_downloadSource == source)
        return;

    cancelDownload();

    const QString path = cachedMediaPath(source);
    const QFileInfo info(path);
    if (info.exists() && info.size() > 4096) {
        applyLocalMedia(source, path);
        return;
    }

    m_downloadSource = source;
    m_downloadPath = path;
    m_downloading = true;
    setLoadingTrack(true);
    fetchHlsPlaylist(source, source, 0);
}

void Player::fetchHlsPlaylist(const QString &source, const QString &playlistUrl, int depth)
{
    const quint64 generation = m_downloadGeneration;

    QNetworkRequest request{QUrl(playlistUrl)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);

    QNetworkReply *reply = m_network.get(request);
    m_downloadReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, source, depth, generation]() {
        m_downloadReply = nullptr;
        reply->deleteLater();
        if (generation != m_downloadGeneration || !m_downloading)
            return;

        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "SomeSic: HLS playlist request failed:" << reply->errorString()
                       << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        const QString text = QString::fromUtf8(reply->readAll());
        if (!text.contains(QStringLiteral("#EXTM3U"))) {
            qWarning() << "SomeSic: HLS playlist is not an m3u8:" << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        // Encrypted or byte-range playlists need a real HLS demuxer. Fall
        // back to online playback instead of writing a broken file.
        if (text.contains(QStringLiteral("#EXT-X-KEY"))
            || text.contains(QStringLiteral("#EXT-X-BYTERANGE"))) {
            qWarning() << "SomeSic: encrypted/byte-range HLS is not cached";
            failLocalMedia(source);
            return;
        }

        const QUrl baseUrl = reply->url();
        const QStringList lines = text.split(QLatin1Char('\n'));

        if (text.contains(QStringLiteral("#EXT-X-STREAM-INF"))) {
            // Master playlist: pick the highest-bandwidth variant.
            QUrl best;
            qint64 bestBandwidth = -1;
            for (int i = 0; i < lines.size(); ++i) {
                const QString line = lines.at(i).trimmed();
                if (!line.startsWith(QStringLiteral("#EXT-X-STREAM-INF:")))
                    continue;

                qint64 bandwidth = 0;
                const QRegularExpression re(QStringLiteral("BANDWIDTH=(\\d+)"));
                const QRegularExpressionMatch match = re.match(line);
                if (match.hasMatch())
                    bandwidth = match.captured(1).toLongLong();

                for (int j = i + 1; j < lines.size(); ++j) {
                    const QString candidate = lines.at(j).trimmed();
                    if (candidate.isEmpty() || candidate.startsWith(QLatin1Char('#')))
                        continue;
                    if (bandwidth > bestBandwidth) {
                        bestBandwidth = bandwidth;
                        best = baseUrl.resolved(QUrl(candidate));
                    }
                    break;
                }
            }

            if (best.isEmpty() || depth >= 2) {
                qWarning() << "SomeSic: HLS master playlist has no usable variant:"
                           << reply->url().toString();
                failLocalMedia(source);
                return;
            }
            fetchHlsPlaylist(source, best.toString(), depth + 1);
            return;
        }

        QUrl mapUrl;
        QVector<QUrl> segments;
        segments.reserve(lines.size());
        for (const QString &rawLine : lines) {
            const QString line = rawLine.trimmed();
            if (line.isEmpty())
                continue;
            if (line.startsWith(QStringLiteral("#EXT-X-MAP:"))) {
                const QString uri = hlsUriAttribute(line);
                if (!uri.isEmpty())
                    mapUrl = baseUrl.resolved(QUrl(uri));
            } else if (!line.startsWith(QLatin1Char('#'))) {
                segments.append(baseUrl.resolved(QUrl(line)));
            }
        }

        if (segments.isEmpty()) {
            qWarning() << "SomeSic: HLS playlist has no segments:" << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        startHlsSegments(source, baseUrl, mapUrl, segments);
    });
}

void Player::startHlsSegments(const QString &source, const QUrl &baseUrl,
                              const QUrl &mapUrl, const QVector<QUrl> &segments)
{
    Q_UNUSED(baseUrl);

    m_downloadPartPath = m_downloadPath + QStringLiteral(".part");
    m_downloadFile.setFileName(m_downloadPartPath);
    if (!m_downloadFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning() << "SomeSic: cannot open HLS cache file:" << m_downloadPath
                   << m_downloadFile.errorString();
        failLocalMedia(source);
        return;
    }

    m_downloadSegments = segments;
    m_downloadMap = mapUrl;
    m_downloadIndex = 0;

    // The init segment carries codec metadata; it must be the first bytes
    // of the resulting fMP4 file.
    if (!mapUrl.isEmpty())
        m_downloadSegments.prepend(mapUrl);

    downloadNextSegment();
}

void Player::downloadNextSegment()
{
    if (!m_downloading)
        return;

    if (m_downloadIndex >= m_downloadSegments.size()) {
        const QString source = m_downloadSource;
        const QString path = m_downloadPath;
        const QString partPath = m_downloadPartPath;
        m_downloadFile.close();

        if (QFile::exists(path) && !QFile::remove(path)) {
            qWarning() << "SomeSic: cannot replace HLS cache file:" << path;
            QFile::remove(partPath);
            failLocalMedia(source);
            return;
        }
        if (partPath.isEmpty() || !QFile::rename(partPath, path)) {
            qWarning() << "SomeSic: HLS cache rename failed:" << partPath << "->" << path;
            QFile::remove(partPath);
            failLocalMedia(source);
            return;
        }

        m_downloadPartPath.clear();
        m_downloading = false;
        m_downloadSource.clear();
        m_downloadPath.clear();
        m_downloadSegments.clear();
        m_downloadMap = QUrl();
        m_downloadIndex = 0;
        setLoadingTrack(false);
        applyLocalMedia(source, path);
        return;
    }

    const quint64 generation = m_downloadGeneration;
    const QString source = m_downloadSource;
    QNetworkRequest request{m_downloadSegments.at(m_downloadIndex)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);

    QNetworkReply *reply = m_network.get(request);
    m_downloadReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, source, generation]() {
        m_downloadReply = nullptr;
        reply->deleteLater();
        if (generation != m_downloadGeneration || !m_downloading)
            return;

        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "SomeSic: HLS segment failed:" << reply->errorString()
                       << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        const QByteArray data = reply->readAll();
        if (data.isEmpty() || m_downloadFile.write(data) != data.size()) {
            qWarning() << "SomeSic: HLS segment write failed:" << reply->url().toString()
                       << m_downloadFile.errorString();
            failLocalMedia(source);
            return;
        }

        ++m_downloadIndex;
        downloadNextSegment();
    });
}

void Player::applyLocalMedia(const QString &source, const QString &path)
{
    if (source != m_source || path.isEmpty())
        return;

    const QUrl local = QUrl::fromLocalFile(path);
    if (m_player.source() != local)
        m_player.setSource(local);
    m_player.play();
}

void Player::failLocalMedia(const QString &source)
{
    qWarning() << "SomeSic: HLS cache failed, falling back to online stream:" << source;
    if (m_downloading) {
        if (m_downloadFile.isOpen())
            m_downloadFile.close();
        if (!m_downloadPartPath.isEmpty()) {
            QFile::remove(m_downloadPartPath);
            m_downloadPartPath.clear();
        }

        m_downloading = false;
        m_downloadSource.clear();
        m_downloadPath.clear();
        m_downloadSegments.clear();
        m_downloadMap = QUrl();
        m_downloadIndex = 0;
    }
    setLoadingTrack(false);

    // Fallback: let QMediaPlayer play the online HLS stream. Sequential
    // playback works; only seeking is limited on this path.
    if (!source.isEmpty() && source == m_source) {
        m_player.setSource(QUrl(source));
        m_player.play();
    }
}

int Player::indexOfSource(const QString &source) const
{
    for (int i = 0; i < m_playlist.size(); ++i) {
        if (m_playlist.at(i).source == source)
            return i;
    }
    return -1;
}

void Player::setErrorText(const QString &text)
{
    if (m_errorText == text)
        return;

    m_errorText = text;
    if (!text.isEmpty())
        qWarning() << "SomeSic: playback error:" << text;
    emit errorTextChanged();
}

QUrl Player::urlFromSource(const QString &source)
{
    if (source.contains(QStringLiteral("://")))
        return QUrl(source);
    return QUrl::fromLocalFile(source);
}

void Player::stopListeningClock()
{
    if (m_clockRunning) {
        m_sessionMilliseconds += m_playClock.elapsed();
        m_clockRunning = false;
    }
    m_flushTimer.stop();
}

void Player::flushListeningTime()
{
    if (m_clockRunning)
        m_sessionMilliseconds += m_playClock.restart();

    if (m_listeningStats && m_sessionActive && !m_sessionSource.isEmpty()
        && m_sessionMilliseconds > 0) {
        m_listeningStats->addListeningTime(m_sessionSource, m_sessionMilliseconds);
        m_sessionMilliseconds = 0;
    }
}

void Player::startListeningSession(const QString &source, const QString &title,
                                   const QString &artist)
{
    stopListeningClock();
    flushListeningTime();

    m_sessionActive = !source.isEmpty();
    m_sessionSource = source;
    m_sessionMilliseconds = 0;

    if (m_listeningStats && m_sessionActive)
        m_listeningStats->recordPlay(source, title, artist);
}

void Player::endListeningSession()
{
    stopListeningClock();
    flushListeningTime();

    m_sessionActive = false;
    m_sessionSource.clear();
    m_sessionMilliseconds = 0;
}
