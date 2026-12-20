#include "soundcloudclient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>

// Публичный client_id как запасной вариант.
// Если SoundCloud его отклонит, загрузка вернёт понятную ошибку.
static const QString kSoundCloudClientId = QStringLiteral("UVaQ1shLsXatQAVOd94oAtUavs4sH2H6");
// Previous built-in id that SoundCloud now rejects with HTTP 403.
static const QString kLegacySoundCloudClientId = QStringLiteral("a25e51780f7f86af0afa91f241d091f8");
static const QString kClientIdSettingKey = QStringLiteral("soundcloud/clientId");

static bool isPlaylistKind(const QString &kind)
{
    return kind == QStringLiteral("playlist") || kind == QStringLiteral("system-playlist");
}

static bool looksLikeDirectMediaUrl(const QString &url)
{
    return url.contains(QStringLiteral(".m3u8"))
           || url.contains(QStringLiteral(".mp3"))
           || url.contains(QStringLiteral(".aac"))
           || url.contains(QStringLiteral(".m4a"))
           || url.contains(QStringLiteral("cf-media.sndcdn.com"))
           || url.contains(QStringLiteral("sndcdn.com/"));
}

static bool isApiLocatorUrl(const QString &url)
{
    return url.contains(QStringLiteral("api-v2.soundcloud.com/"))
           || url.contains(QStringLiteral("api.soundcloud.com/"));
}

// Локатор transcoding (/media/...) возвращает JSON с {url:...}, его нельзя отдавать плееру.
static bool isTranscodingLocatorUrl(const QString &url)
{
    return isApiLocatorUrl(url) && url.contains(QStringLiteral("/media/soundcloud:tracks:"));
}

// /tracks/{id}/stream обычно редиректит на медиа; плеер может пройти редирект сам.
static bool isTrackStreamLocatorUrl(const QString &url)
{
    return isApiLocatorUrl(url) && url.contains(QStringLiteral("/tracks/")) && url.contains(QStringLiteral("/stream"));
}

SoundCloudClient::SoundCloudClient(QObject *parent)
    : QObject(parent)
{
    QSettings settings;
    const QString saved = settings.value(kClientIdSettingKey).toString().trimmed();
    if (saved.isEmpty() || saved == kLegacySoundCloudClientId) {
        m_clientId = kSoundCloudClientId;
        if (saved == kLegacySoundCloudClientId)
            settings.remove(kClientIdSettingKey);
    } else {
        m_clientId = saved;
    }
    m_network.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

void SoundCloudClient::setClientId(const QString &clientId)
{
    const QString trimmed = clientId.trimmed();
    const QString normalized = trimmed.isEmpty() ? kSoundCloudClientId : trimmed;
    if (m_clientId == normalized)
        return;

    m_clientId = normalized;
    QSettings settings;
    if (trimmed.isEmpty())
        settings.remove(kClientIdSettingKey);
    else
        settings.setValue(kClientIdSettingKey, trimmed);
    emit clientIdChanged();
}

// Размер одной страницы выдачи SoundCloud. API принимает до 200, но 100
// даёт разумный баланс между скоростью ответа и объёмом трафика на Android.
static const int kSearchPageSize = 100;

// SoundCloud (api-v2, анонимный client_id) отдаёт не больше 300 результатов
// на один поисковый запрос: страницы со смещением >= 300 приходят с пустой
// коллекцией, хотя total_results и next_href продолжают указывать дальше.
// Это ограничение сервиса, поэтому догрузку нужно вовремя завершать, иначе
// приложение бесконечно запрашивает пустые страницы.
static const int kSearchMaxResults = 300;

int SoundCloudClient::searchResultLimit()
{
    return kSearchMaxResults;
}

void SoundCloudClient::search(const QString &query)
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        clearSearch();
        return;
    }

    // Новый запрос отменяет предыдущий: ответы старой генерации игнорируются.
    ++m_searchGeneration;
    const quint64 generation = m_searchGeneration;

    setSearchError({});
    m_searchSources.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
    m_searchNextUrl.clear();
    setHasMoreResults(false);
    setLoadingMore(false);
    setTotalResults(0);
    setSearchLimitReached(false);
    setSearching(true);

    QUrl url(QStringLiteral("https://api-v2.soundcloud.com/search/tracks"));
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("q"), trimmed);
    params.addQueryItem(QStringLiteral("client_id"), m_clientId.trimmed());
    params.addQueryItem(QStringLiteral("limit"), QString::number(kSearchPageSize));
    params.addQueryItem(QStringLiteral("linked_partitioning"), QStringLiteral("1"));
    url.setQuery(params);

    fetchSearchPage(url, generation, /*firstPage=*/true);
}

void SoundCloudClient::loadMoreSearchResults()
{
    if (m_searchNextUrl.isEmpty() || m_searching || m_searchLoadingMore)
        return;

    setLoadingMore(true);
    fetchSearchPage(QUrl(m_searchNextUrl), m_searchGeneration, /*firstPage=*/false);
}

void SoundCloudClient::fetchSearchPage(const QUrl &url, quint64 generation, bool firstPage)
{
    setSearchError({});

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, firstPage]() {
        reply->deleteLater();
        if (generation != m_searchGeneration)
            return;

        if (firstPage)
            setSearching(false);
        else
            setLoadingMore(false);

        if (reply->error() != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QString body = QString::fromUtf8(reply->readAll()).toLower();
            const bool clientIdProblem = status == 401 || status == 403
                                         || body.contains(QStringLiteral("client_id"))
                                         || body.contains(QStringLiteral("oauth"));
            if (clientIdProblem) {
                setSearchError(tr("SoundCloud отклонил поиск (HTTP %1). "
                                  "Проверьте client_id в настройках.")
                                   .arg(status));
            } else {
                setSearchError(tr("Не удалось выполнить поиск в SoundCloud: %1")
                                   .arg(reply->errorString()));
            }
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            setSearchError(tr("Неверный ответ поиска от SoundCloud"));
            return;
        }

        const QJsonObject root = doc.object();
        const QJsonArray collection = root.value(QStringLiteral("collection")).toArray();

        QVector<Song> newSongs;
        newSongs.reserve(collection.size());
        for (const QJsonValue &value : collection) {
            const Song song = songFromSearchTrack(value.toObject());
            // Пропускаем недоступные треки и дубли между страницами выдачи.
            if (song.source.isEmpty() || m_searchSources.contains(song.source))
                continue;
            m_searchSources.insert(song.source);
            newSongs.append(song);
        }

        if (firstPage) {
            m_searchSongs = newSongs;
            m_searchResults.setSongs(newSongs);
        } else if (!newSongs.isEmpty()) {
            m_searchSongs += newSongs;
            m_searchResults.appendSongs(newSongs);
        }

        const QString next = root.value(QStringLiteral("next_href")).toString().trimmed();
        const QString nextUrl = next.isEmpty() ? QString() : withClientId(next);

        // Пустая страница после предела в 300 результатов: SoundCloud
        // присылает next_href, но коллекция уже пуста. Повторяющийся
        // next_href тоже означает, что дальше двигаться некуда.
        // Если же коллекция непустая, но все треки уже были (дубли или
        // недоступные), просто продолжаем со следующей страницы.
        const bool collectionEmpty = collection.isEmpty();
        if (nextUrl.isEmpty() || nextUrl == m_searchNextUrl || collectionEmpty) {
            m_searchNextUrl.clear();
            setHasMoreResults(false);
            if (!firstPage && !next.isEmpty() && collectionEmpty)
                setSearchLimitReached(true);
        } else {
            m_searchNextUrl = nextUrl;
            setHasMoreResults(true);
        }

        const QJsonValue total = root.value(QStringLiteral("total_results"));
        if (total.isDouble())
            setTotalResults(static_cast<int>(total.toDouble()));
    });
}

void SoundCloudClient::clearSearch()
{
    ++m_searchGeneration;
    setSearching(false);
    setLoadingMore(false);
    setHasMoreResults(false);
    setTotalResults(0);
    setSearchLimitReached(false);
    setSearchError({});
    m_searchNextUrl.clear();
    m_searchSources.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
}

void SoundCloudClient::playSearchResult(int index)
{
    if (index < 0 || index >= m_searchSongs.size())
        return;

    // Результаты поиска становятся очередью воспроизведения, пока
    // пользователь не вернётся к локальной библиотеке.
    setActive(true);
    emit searchPlaybackRequested(m_searchSongs, index);
}


void SoundCloudClient::playPlaylistTrack(int index)
{
    if (index < 0 || index >= m_playlistSongs.size())
        return;

    // Воспроизведение плейлиста со второго раздела: активируем источник
    // и отдаём весь плейлист в плеер (для next/prev/shuffle).
    setActive(true);
    emit searchPlaybackRequested(m_playlistSongs, index);
}
void SoundCloudClient::resetState()
{
    m_playlistTitle.clear();
    m_orderedTracks.clear();
    m_tracksById.clear();
    m_pendingTrackIds.clear();
    m_batchesPending = 0;
    m_nextResolveIndex = 0;
    m_activeResolutions = 0;
    m_resolveFailures = 0;
    m_finishing = false;
    m_lastResolveError.clear();
}

void SoundCloudClient::loadPlaylist(const QString &url)
{
    QString trimmed = url.trimmed();
    if (trimmed.isEmpty())
        return;

    // Если пользователь вставил JSON/текст с client_id, попробуем извлечь его.
    if (!trimmed.startsWith(QStringLiteral("http://"))
        && !trimmed.startsWith(QStringLiteral("https://"))) {
        const QRegularExpression re(QStringLiteral("client_id[\"'=:\\s]+([A-Za-z0-9_-]+)"));
        const QRegularExpressionMatch m = re.match(trimmed);
        if (m.hasMatch()) {
            setClientId(m.captured(1));
            emit errorOccurred(tr("client_id сохранён. Теперь вставьте ссылку на плейлист SoundCloud."));
            return;
        }
    } else {
        // Если в URL уже есть client_id, сохраним его как актуальный.
        const QUrl parsed(trimmed);
        const QUrlQuery q(parsed);
        const QString cid = q.queryItemValue(QStringLiteral("client_id")).trimmed();
        if (!cid.isEmpty())
            setClientId(cid);
    }

    // Новая загрузка отменяет предыдущую (игнорируем старые ответы по generation).
    ++m_generation;
    m_playlistSongs.clear();
    m_playlistModel.clear();
    resetState();
    setLoading(true);

    const quint64 generation = m_generation;

    // Сокращённые ссылки on.soundcloud.com сначала разворачиваем до полного URL.
    if (trimmed.contains(QStringLiteral("on.soundcloud.com"), Qt::CaseInsensitive)) {
        QNetworkRequest request{QUrl(trimmed)};
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
        QNetworkReply *reply = m_network.get(request);
        connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() {
            reply->deleteLater();
            if (generation != m_generation)
                return;
            if (reply->error() != QNetworkReply::NoError) {
                emit errorOccurred(tr("Не удалось открыть ссылку SoundCloud: %1")
                                       .arg(reply->errorString()));
                setLoading(false);
                return;
            }
            resolveUrl(reply->url().toString());
        });
        return;
    }

    resolveUrl(trimmed);
}

void SoundCloudClient::resolveUrl(const QString &url)
{
    const quint64 generation = m_generation;
    QUrl resolve(QStringLiteral("https://api-v2.soundcloud.com/resolve"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("url"), url);
    query.addQueryItem(QStringLiteral("client_id"), m_clientId);
    resolve.setQuery(query);

    QNetworkRequest request(resolve);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, generation]() {
        if (generation != m_generation) {
            reply->deleteLater();
            return;
        }
        // Fallback на старый resolve endpoint при auth-ошибке.
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool isV2 = reply->url().host().contains(QStringLiteral("api-v2.soundcloud.com"))
                          || reply->request().url().host().contains(QStringLiteral("api-v2.soundcloud.com"));
        if ((status == 401 || status == 403) && isV2) {
            reply->deleteLater();
            QUrl v1(QStringLiteral("https://api.soundcloud.com/resolve"));
            QUrlQuery q;
            q.addQueryItem(QStringLiteral("url"), url);
            q.addQueryItem(QStringLiteral("client_id"), m_clientId);
            v1.setQuery(q);
            QNetworkRequest req(v1);
            req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
            req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
            QNetworkReply *r2 = m_network.get(req);
            connect(r2, &QNetworkReply::finished, this, [this, r2, generation]() {
                if (generation != m_generation) {
                    r2->deleteLater();
                    return;
                }
                handleResolveReply(r2);
            });
            return;
        }
        handleResolveReply(reply);
    });
}

void SoundCloudClient::handleResolveReply(QNetworkReply *reply)
{
    reply->deleteLater();

    if (reply->error() != QNetworkReply::NoError) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString body = QString::fromUtf8(reply->readAll()).toLower();
        const bool clientIdProblem = status == 401 || status == 403
                                     || body.contains(QStringLiteral("client_id"))
                                     || body.contains(QStringLiteral("oauth"));
        if (clientIdProblem) {
            emit errorOccurred(tr("SoundCloud отклонил запрос (HTTP %1). "
                                  "Client ID недействителен/устарел. "
                                  "Укажите актуальный client_id в настройках и попробуйте снова.")
                                   .arg(status));
        } else if (status == 404) {
            emit errorOccurred(tr("SoundCloud не нашёл ресурс (HTTP 404). "
                                  "Проверьте ссылку на плейлист/трек. "
                                  "Если ссылка верная, причиной может быть устаревший client_id."));
        } else {
            emit errorOccurred(tr("SoundCloud: %1").arg(reply->errorString()));
        }
        setLoading(false);
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        emit errorOccurred(tr("Неверный ответ от SoundCloud"));
        setLoading(false);
        return;
    }

    const QJsonObject root = doc.object();
    const QString kind = root.value(QStringLiteral("kind")).toString();

    if (isPlaylistKind(kind)) {
        m_playlistTitle = root.value(QStringLiteral("title")).toString();
        fetchTracks(root.value(QStringLiteral("tracks")).toArray());
        return;
    }

    if (kind == QStringLiteral("track")) {
        QJsonArray single;
        single.append(root);
        fetchTracks(single);
        return;
    }

    emit errorOccurred(tr("Ссылка не является плейлистом или треком SoundCloud"));
    setLoading(false);
}

QString SoundCloudClient::withClientId(const QString &url) const
{
    if (url.isEmpty())
        return url;

    QUrl u(url);
    QUrlQuery q(u);
    if (m_clientId.trimmed().isEmpty())
        return url;

    // Всегда используем актуальный client_id из настроек приложения.
    if (q.hasQueryItem(QStringLiteral("client_id")))
        q.removeAllQueryItems(QStringLiteral("client_id"));
    q.addQueryItem(QStringLiteral("client_id"), m_clientId.trimmed());
    u.setQuery(q);
    return u.toString();
}

QString SoundCloudClient::pickTranscodingUrl(const QJsonObject &track)
{
    const QStringList candidates = pickTranscodingUrls(track);
    return candidates.isEmpty() ? QString() : candidates.first();
}

QStringList SoundCloudClient::pickTranscodingUrls(const QJsonObject &track)
{
    const QJsonArray transcodings =
        track.value(QStringLiteral("media")).toObject().value(QStringLiteral("transcodings")).toArray();

    QStringList hlsAac;
    QStringList hlsMp3;
    QStringList hlsOther;
    QStringList progressiveMp3;
    QStringList progressiveOther;

    for (const QJsonValue &v : transcodings) {
        const QJsonObject t = v.toObject();
        const QString protocol =
            t.value(QStringLiteral("format")).toObject().value(QStringLiteral("protocol")).toString().toLower();
        const QString url = t.value(QStringLiteral("url")).toString();
        const QString preset = t.value(QStringLiteral("preset")).toString().toLower();
        const QString mime =
            t.value(QStringLiteral("format")).toObject().value(QStringLiteral("mime_type")).toString().toLower();
        if (url.isEmpty())
            continue;

        // abr_sq is advertised as audio/mpegurl but returns HTTP 404 on
        // current SoundCloud tracks. Keep it only as a last-resort entry.
        const bool brokenMpegUrl = preset.contains(QStringLiteral("abr_sq"))
                                   || mime == QStringLiteral("audio/mpegurl");
        const bool isMp3 = !brokenMpegUrl
                           && (preset.contains(QStringLiteral("mp3"))
                               || mime == QStringLiteral("audio/mpeg"));
        const bool isAac = preset.contains(QStringLiteral("aac"));

        if (protocol == QStringLiteral("progressive")) {
            if (isMp3)
                progressiveMp3.append(url);
            else
                progressiveOther.append(url);
        } else if (protocol == QStringLiteral("hls")) {
            if (isAac)
                hlsAac.append(url);
            else if (isMp3)
                hlsMp3.append(url);
            else
                hlsOther.append(url);
        } else {
            hlsOther.append(url);
        }
    }

    QStringList result;
    // AAC in HLS is the most reliable option for current SoundCloud tracks.
    result << hlsAac << hlsMp3 << hlsOther
           << progressiveMp3 << progressiveOther;
    return result;
}

QString SoundCloudClient::pickProgressiveDownloadUrl(const QJsonObject &track)
{
    const QJsonArray transcodings =
        track.value(QStringLiteral("media")).toObject().value(QStringLiteral("transcodings")).toArray();

    QString fallback;
    for (const QJsonValue &v : transcodings) {
        const QJsonObject t = v.toObject();
        const QString protocol =
            t.value(QStringLiteral("format")).toObject().value(QStringLiteral("protocol")).toString().toLower();
        const QString url = t.value(QStringLiteral("url")).toString();
        if (url.isEmpty() || protocol != QStringLiteral("progressive"))
            continue;

        const QString preset = t.value(QStringLiteral("preset")).toString().toLower();
        const QString mime =
            t.value(QStringLiteral("format")).toObject().value(QStringLiteral("mime_type")).toString().toLower();
        // abr_sq advertised as audio/mpegurl returns 404 on current tracks.
        const bool brokenMpegUrl = preset.contains(QStringLiteral("abr_sq"))
                                   || mime == QStringLiteral("audio/mpegurl");
        const bool isMp3 = !brokenMpegUrl
                           && (preset.contains(QStringLiteral("mp3"))
                               || mime == QStringLiteral("audio/mpeg"));
        if (isMp3) {
            // Prefer the highest bitrate MP3 if there are several presets.
            if (preset.contains(QStringLiteral("128")))
                return url;
            if (fallback.isEmpty())
                fallback = url;
        }
    }
    return fallback;
}

SoundCloudClient::PendingTrack SoundCloudClient::trackFromObject(const QJsonObject &track) const
{
    PendingTrack t;
    t.id = static_cast<qint64>(track.value(QStringLiteral("id")).toDouble());
    t.title = track.value(QStringLiteral("title")).toString().trimmed();
    t.artist = track.value(QStringLiteral("user")).toObject()
                   .value(QStringLiteral("username")).toString().trimmed();
    t.trackAuthorization = track.value(QStringLiteral("track_authorization")).toString();

    const QJsonValue streamableVal = track.value(QStringLiteral("streamable"));
    const bool streamable = streamableVal.isBool() ? streamableVal.toBool() : true;
    const QString policy = track.value(QStringLiteral("policy")).toString().toUpper();
    const QString access = track.value(QStringLiteral("access")).toString().toLower();
    // Блокируем только явно недоступные треки. Отсутствующие поля не считаем блокировкой.
    const bool blocked = (streamableVal.isBool() && !streamable)
                         || policy == QStringLiteral("BLOCK")
                         || access == QStringLiteral("blocked");
    if (blocked)
        return t; // title сохранён, но locator пустой -> трек будет пропущен

    QStringList candidates = pickTranscodingUrls(track);

    const QString streamUrl = track.value(QStringLiteral("stream_url")).toString();
    if (!streamUrl.isEmpty())
        candidates.append(streamUrl);

    if (t.id > 0) {
        candidates.append(QStringLiteral("https://api-v2.soundcloud.com/tracks/%1/stream").arg(t.id));
        candidates.append(QStringLiteral("https://api.soundcloud.com/tracks/%1/stream").arg(t.id));
    }

    // Нормализуем (client_id + уникальность), сохраняя порядок.
    const auto normalizeUrl = [this, &t](const QString &c) {
        QString u = withClientId(c);
        if (u.isEmpty())
            return u;
        // Некоторые треки требуют track_authorization в query.
        if (!t.trackAuthorization.isEmpty()
            && !u.contains(QStringLiteral("track_authorization="))) {
            QUrl qu(u);
            QUrlQuery qq(qu);
            qq.addQueryItem(QStringLiteral("track_authorization"), t.trackAuthorization);
            qu.setQuery(qq);
            u = qu.toString();
        }
        return u;
    };

    QStringList normalized;
    QSet<QString> seen;
    for (const QString &c : candidates) {
        const QString u = normalizeUrl(c);
        if (u.isEmpty() || seen.contains(u))
            continue;
        seen.insert(u);
        normalized.append(u);
    }

    t.candidates = normalized;
    if (!t.candidates.isEmpty()) {
        t.refreshUrl = t.candidates.first();
        t.locatorUrl = t.candidates.takeFirst();
    }

    // Progressive MP3 (если есть) — самый удобный вариант для сохранения
    // в локальный файл: не нужно собирать HLS-фрагменты.
    const QString progressive = pickProgressiveDownloadUrl(track);
    if (!progressive.isEmpty())
        t.downloadUrl = normalizeUrl(progressive);

    return t;
}

Song SoundCloudClient::songFromSearchTrack(const QJsonObject &track) const
{
    Song song;
    const PendingTrack pending = trackFromObject(track);
    if (pending.title.isEmpty() || pending.locatorUrl.isEmpty())
        return song;

    song.title = pending.title;
    song.artist = pending.artist.isEmpty() ? tr("SoundCloud") : pending.artist;
    // Источник совпадает со стабильным locator'ом: плеер сам получит по нему
    // свежую подписанную ссылку (JSON/HLS) прямо перед воспроизведением.
    song.source = pending.locatorUrl;
    song.refreshSource = pending.refreshUrl.isEmpty() ? pending.locatorUrl
                                                      : pending.refreshUrl;
    song.downloadSource = pending.downloadUrl;
    // Ключ, не зависящий от подписанных ссылок: по нему кнопка загрузки
    // понимает, что трек уже сохранён (см. DownloadManager::isDownloaded).
    if (pending.id > 0)
        song.downloadKey = QStringLiteral("soundcloud:%1").arg(pending.id);
    return song;
}

void SoundCloudClient::enqueueTrack(const QJsonObject &track, int originalIndex)
{
    Q_UNUSED(originalIndex);
    const PendingTrack t = trackFromObject(track);
    // Пропускаем явно недоступные/нестримабельные треки без метаданных.
    if (t.title.isEmpty() || t.locatorUrl.isEmpty())
        return;
    m_orderedTracks.append(t);
}

void SoundCloudClient::fetchTracks(const QJsonArray &tracksArray)
{
    m_orderedTracks.clear();
    m_tracksById.clear();
    m_pendingTrackIds.clear();
    m_orderedTracks.reserve(tracksArray.size());

    // Плейлист может возвращать урезанные объекты треков (часто только id).
    // Сохраняем порядок и дозагружаем недостающие метаданные батчами.
    QList<qint64> orderedIds;
    orderedIds.reserve(tracksArray.size());
    QSet<qint64> seen;

    for (const QJsonValue &value : tracksArray) {
        const QJsonObject track = value.toObject();
        const qint64 id = static_cast<qint64>(track.value(QStringLiteral("id")).toDouble());
        if (id <= 0)
            continue;

        orderedIds.append(id);
        const bool hasTitle = !track.value(QStringLiteral("title")).toString().isEmpty();
        const bool hasLocator = !track.value(QStringLiteral("stream_url")).toString().isEmpty()
                                || track.value(QStringLiteral("media")).isObject();
        if (hasTitle && hasLocator) {
            m_tracksById.insert(id, track);
        } else if (!seen.contains(id)) {
            seen.insert(id);
            m_pendingTrackIds.append(id);
        }
    }

    // Если это был одиночный трек с полными данными (или нет ids) — обработаем напрямую.
    if (orderedIds.isEmpty()) {
        // fallback: попробуем как одиночный объект
        for (const QJsonValue &value : tracksArray) {
            const QJsonObject track = value.toObject();
            if (!track.value(QStringLiteral("title")).toString().isEmpty())
                enqueueTrack(track, 0);
        }
        startStreamResolution();
        return;
    }

    // Запомним порядок id, чтобы после дозагрузки восстановить последовательность.
    // Временно положим ids в m_pendingTrackIds для дозагрузки, а порядок сохраним отдельно
    // через m_tracksById + orderedIds. Используем m_orderedTracks как контейнер порядка позже.
    // Хак: сохраним порядок в m_playlistTitle не будем; используем локальный захват через лямбды невозможно.
    // Поэтому сохраняем порядок ids в m_orderedTracks как placeholder по id.
    m_orderedTracks.clear();
    m_orderedTracks.reserve(orderedIds.size());
    for (int id : orderedIds) {
        PendingTrack placeholder;
        placeholder.id = id;
        m_orderedTracks.append(placeholder);
    }

    if (m_pendingTrackIds.isEmpty()) {
        // Все данные уже есть.
        QVector<PendingTrack> resolved;
        resolved.reserve(m_orderedTracks.size());
        for (const PendingTrack &ph : m_orderedTracks) {
            const auto it = m_tracksById.constFind(ph.id);
            if (it == m_tracksById.constEnd())
                continue;
            const PendingTrack t = trackFromObject(it.value());
            if (!t.title.isEmpty() && !t.locatorUrl.isEmpty())
                resolved.append(t);
        }
        m_orderedTracks = resolved;
        startStreamResolution();
        return;
    }

    // Батч-дозагрузка недостающих треков.
    const int batchSize = 20;
    m_batchesPending = 0;
    for (int i = 0; i < m_pendingTrackIds.size(); i += batchSize) {
        QStringList ids;
        for (int j = i; j < m_pendingTrackIds.size() && j < i + batchSize; ++j)
            ids << QString::number(m_pendingTrackIds.at(j));
        fetchTrackBatch(ids);
    }
}

void SoundCloudClient::fetchTrackBatch(const QStringList &ids)
{
    if (ids.isEmpty())
        return;

    const quint64 generation = m_generation;
    ++m_batchesPending;
    QUrl url(QStringLiteral("https://api-v2.soundcloud.com/tracks"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("ids"), ids.join(QLatin1Char(',')));
    query.addQueryItem(QStringLiteral("client_id"), m_clientId);
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() {
        reply->deleteLater();
        if (generation != m_generation)
            return;
        --m_batchesPending;

        if (reply->error() == QNetworkReply::NoError) {
            QJsonParseError parseError;
            const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
            if (parseError.error == QJsonParseError::NoError && doc.isArray()) {
                for (const QJsonValue &value : doc.array()) {
                    const QJsonObject track = value.toObject();
                    const qint64 id = static_cast<qint64>(track.value(QStringLiteral("id")).toDouble());
                    if (id > 0)
                        m_tracksById.insert(id, track);
                }
            }
        } else {
            // Не фатально: часть треков может не догрузиться, отдаём остальное.
            ++m_resolveFailures;
        }

        if (m_batchesPending > 0)
            return;

        // Собираем финальный список в исходном порядке.
        QVector<PendingTrack> resolved;
        resolved.reserve(m_orderedTracks.size());
        QSet<qint64> emitted;
        for (const PendingTrack &ph : m_orderedTracks) {
            if (ph.id <= 0 || emitted.contains(ph.id))
                continue;
            emitted.insert(ph.id);
            const auto it = m_tracksById.constFind(ph.id);
            if (it == m_tracksById.constEnd())
                continue;
            const PendingTrack t = trackFromObject(it.value());
            if (!t.title.isEmpty() && !t.locatorUrl.isEmpty())
                resolved.append(t);
        }
        m_orderedTracks = resolved;
        startStreamResolution();
    });
}

void SoundCloudClient::startStreamResolution()
{
    if (m_orderedTracks.isEmpty()) {
        emit errorOccurred(tr("Не удалось получить треки из плейлиста. "
                              "Проверьте ссылку или доступность плейлиста."));
        setLoading(false);
        return;
    }

    m_nextResolveIndex = 0;
    m_activeResolutions = 0;
    m_finishing = false;

    // Последовательно (1 запрос), чтобы безопасно переигрывать fallback-кандидаты
    // для одного трека без гонок. Запросы маленькие (JSON/redirect), этого достаточно.
    resolveNextStream();
}

void SoundCloudClient::resolveNextStream()
{
    if (m_finishing)
        return;

    // Резолвим только transcoding-локаторы (/media/soundcloud:tracks:...),
    // потому что они возвращают JSON {"url":"..."} и плеер их не понимает.
    // /tracks/{id}/stream оставляем как есть: QMediaPlayer/бекенд сам следует редиректам.
    while (m_nextResolveIndex < m_orderedTracks.size()) {
        PendingTrack &t = m_orderedTracks[m_nextResolveIndex];
        if (t.locatorUrl.isEmpty()) {
            if (!t.candidates.isEmpty()) {
                t.locatorUrl = t.candidates.takeFirst();
                continue;
            }
            ++m_nextResolveIndex;
            continue;
        }

        if (looksLikeDirectMediaUrl(t.locatorUrl) || isTrackStreamLocatorUrl(t.locatorUrl)) {
            ++m_nextResolveIndex;
            continue;
        }

        if (isTranscodingLocatorUrl(t.locatorUrl) || isApiLocatorUrl(t.locatorUrl))
            break;

        // Неизвестный не-API URL: считаем его потенциально проигрываемым.
        ++m_nextResolveIndex;
    }

    if (m_nextResolveIndex >= m_orderedTracks.size()) {
        if (m_activeResolutions == 0)
            finishIfReady();
        return;
    }

    const int index = m_nextResolveIndex++;
    ++m_activeResolutions;
    const quint64 generation = m_generation;
    const QString currentLocator = m_orderedTracks[index].locatorUrl;

    QNetworkRequest request{QUrl(currentLocator)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setRawHeader("Accept", "application/json,*/*");
    // Manual redirect: не скачиваем потенциальный медиа-ответ целиком.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, index, generation, currentLocator]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool isRedirect = status >= 300 && status < 400;
        const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        const QUrl replyUrl = reply->url();

        // Если это уже медиа-ответ (не redirect), не читаем тело в память.
        const bool looksLikeMediaResponse =
            contentType.startsWith(QStringLiteral("audio/"))
            || contentType.startsWith(QStringLiteral("video/"))
            || contentType == QStringLiteral("application/octet-stream")
            || looksLikeDirectMediaUrl(replyUrl.toString());

        bool resolvedOk = false;
        QString resolvedUrl;
        QString failureDetail;

        auto setLocator = [&](const QString &url) {
            if (url.isEmpty())
                return;
            resolvedUrl = url;
            resolvedOk = true;
        };

        if (isRedirect) {
            const QUrl location = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            const QUrl resolved = location.isRelative() ? replyUrl.resolved(location) : location;
            if (resolved.isValid() && !resolved.isEmpty())
                setLocator(resolved.toString());
            else
                failureDetail = QStringLiteral("redirect без Location");
        } else if (reply->error() == QNetworkReply::NoError) {
            if (looksLikeMediaResponse) {
                // Конечный URL уже пригоден для плеера.
                setLocator(replyUrl.toString());
                // Важно: не читаем тело.
                reply->abort();
            } else {
                const QByteArray body = reply->readAll();
                QJsonParseError parseError;
                const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
                if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
                    const QString mediaUrl = doc.object().value(QStringLiteral("url")).toString();
                    if (!mediaUrl.isEmpty())
                        setLocator(mediaUrl);
                    else
                        failureDetail = QStringLiteral("JSON без url");
                } else {
                    const QString bodyText = QString::fromUtf8(body).trimmed();
                    if (bodyText.startsWith(QStringLiteral("http")))
                        setLocator(bodyText);
                    else if (status == 200 && replyUrl.isValid())
                        setLocator(replyUrl.toString()); // последний шанс
                    else
                        failureDetail = QStringLiteral("неожиданный ответ");
                }
            }
        } else {
            failureDetail = QStringLiteral("HTTP %1").arg(status);
            if (status == 0)
                failureDetail = reply->errorString();
        }

        reply->deleteLater();
        if (generation != m_generation)
            return;
        --m_activeResolutions;

        if (resolvedOk && index >= 0 && index < m_orderedTracks.size()) {
            m_orderedTracks[index].locatorUrl = resolvedUrl;
            // Запоминаем стабильный locator, по которому плеер сможет
            // получить свежую подписанную ссылку перед воспроизведением.
            m_orderedTracks[index].refreshUrl = currentLocator;
        } else if (index >= 0 && index < m_orderedTracks.size()) {
            if (!m_orderedTracks[index].candidates.isEmpty()) {
                m_orderedTracks[index].locatorUrl = m_orderedTracks[index].candidates.takeFirst();
                // Переобработаем этот индекс со следующим кандидатом.
                if (m_nextResolveIndex > index)
                    m_nextResolveIndex = index;
            } else {
                // Последний fallback: если есть id, попробуем прямой stream endpoint.
                if (m_orderedTracks[index].id > 0
                    && !isTrackStreamLocatorUrl(m_orderedTracks[index].locatorUrl)) {
                    const qint64 id = m_orderedTracks[index].id;
                    const QString fallback =
                        withClientId(QStringLiteral("https://api-v2.soundcloud.com/tracks/%1/stream").arg(id));
                    if (fallback != m_orderedTracks[index].locatorUrl) {
                        m_orderedTracks[index].locatorUrl = fallback;
                        if (m_nextResolveIndex > index)
                            m_nextResolveIndex = index;
                    } else {
                        ++m_resolveFailures;
                        m_lastResolveError = failureDetail;
                    }
                } else {
                    ++m_resolveFailures;
                    if (!failureDetail.isEmpty())
                        m_lastResolveError = failureDetail;
                    // Оставим locator как есть; finishIfReady() отфильтрует непригодный.
                }
            }
        }

        if (!m_finishing)
            resolveNextStream();
        if (m_activeResolutions == 0 && m_nextResolveIndex >= m_orderedTracks.size())
            finishIfReady();
    });
}

void SoundCloudClient::finishIfReady()
{
    if (m_finishing)
        return;
    if (m_batchesPending > 0 || m_activeResolutions > 0)
        return;
    if (m_nextResolveIndex < m_orderedTracks.size())
        return;
    m_finishing = true;

    QVector<Song> songs;
    songs.reserve(m_orderedTracks.size());
    int unresolvedApiLocators = 0;
    int missingMetadata = 0;

    for (const PendingTrack &t : m_orderedTracks) {
        if (t.title.isEmpty() || t.locatorUrl.isEmpty()) {
            ++missingMetadata;
            continue;
        }

        const bool unresolvedTranscoding = isTranscodingLocatorUrl(t.locatorUrl);
        if (unresolvedTranscoding) {
            ++unresolvedApiLocators;
            continue;
        }

        // Неизвестные API-URL без признаков медиа лучше не отдавать плееру.
        if (isApiLocatorUrl(t.locatorUrl) && !looksLikeDirectMediaUrl(t.locatorUrl)
            && !isTrackStreamLocatorUrl(t.locatorUrl)) {
            ++unresolvedApiLocators;
            continue;
        }

        Song s;
        s.title = t.title;
        s.artist = t.artist.isEmpty() ? tr("SoundCloud") : t.artist;
        s.source = t.locatorUrl;
        s.refreshSource = t.refreshUrl;
        s.downloadSource = t.downloadUrl;
        // Стабильный ключ для отметки «уже скачано» (см. Song.downloadKey).
        if (t.id > 0)
            s.downloadKey = QStringLiteral("soundcloud:%1").arg(t.id);
        songs.append(s);
    }

    if (songs.isEmpty()) {
        QString details;
        if (unresolvedApiLocators > 0)
            details = tr(" (не удалось разрешить потоковые URL для %1 трек(ов))")
                          .arg(unresolvedApiLocators);
        else if (missingMetadata > 0)
            details = tr(" (треки без доступных метаданных/стрима: %1)")
                          .arg(missingMetadata);
        if (!m_lastResolveError.isEmpty())
            details += tr(" Последняя ошибка: %1.").arg(m_lastResolveError);

        emit errorOccurred(tr("Не удалось получить потоковые ссылки на треки.%1 "
                              "Проверьте client_id, доступность плейлиста и региональные ограничения.")
                               .arg(details));
        setLoading(false);
        return;
    }

    // Освобождаем промежуточные данные до эмита сигнала (важно на Android).
    m_tracksById.clear();
    m_pendingTrackIds.clear();

    setActive(true);
    m_playlistSongs = songs;
    m_playlistModel.setSongs(songs);
    emit playlistReady(songs);
    setLoading(false);
}

void SoundCloudClient::deactivate()
{
    if (!m_active && !m_loading)
        return;
    // Инвалидируем незавершённые сетевые ответы.
    ++m_generation;
    m_playlistSongs.clear();
    m_playlistModel.clear();
    resetState();
    setLoading(false);
    setActive(false);
}

void SoundCloudClient::setLoading(bool loading)
{
    if (m_loading == loading)
        return;
    m_loading = loading;
    emit loadingChanged(loading);
}

void SoundCloudClient::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    emit activeChanged(active);
}

void SoundCloudClient::setSearching(bool searching)
{
    if (m_searching == searching)
        return;
    m_searching = searching;
    emit searchingChanged();
}

void SoundCloudClient::setSearchError(const QString &message)
{
    if (m_searchError == message)
        return;
    m_searchError = message;
    emit searchErrorChanged();
}

void SoundCloudClient::setLoadingMore(bool loading)
{
    if (m_searchLoadingMore == loading)
        return;
    m_searchLoadingMore = loading;
    emit loadingMoreChanged();
}

void SoundCloudClient::setHasMoreResults(bool hasMore)
{
    if (m_searchHasMore == hasMore)
        return;
    m_searchHasMore = hasMore;
    emit hasMoreResultsChanged();
}

void SoundCloudClient::setTotalResults(int total)
{
    if (m_searchTotal == total)
        return;
    m_searchTotal = total;
    emit totalResultsChanged();
}

void SoundCloudClient::setSearchLimitReached(bool reached)
{
    if (m_searchLimitReached == reached)
        return;
    m_searchLimitReached = reached;
    emit searchLimitReachedChanged();
}


