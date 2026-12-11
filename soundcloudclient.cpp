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

// РџСѓР±Р»РёС‡РЅС‹Р№ client_id РєР°Рє Р·Р°РїР°СЃРЅРѕР№ РІР°СЂРёР°РЅС‚.
// Р•СЃР»Рё SoundCloud РµРіРѕ РѕС‚РєР»РѕРЅРёС‚, Р·Р°РіСЂСѓР·РєР° РІРµСЂРЅС‘С‚ РїРѕРЅСЏС‚РЅСѓСЋ РѕС€РёР±РєСѓ.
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

// Р›РѕРєР°С‚РѕСЂ transcoding (/media/...) РІРѕР·РІСЂР°С‰Р°РµС‚ JSON СЃ {url:...}, РµРіРѕ РЅРµР»СЊР·СЏ РѕС‚РґР°РІР°С‚СЊ РїР»РµРµСЂСѓ.
static bool isTranscodingLocatorUrl(const QString &url)
{
    return isApiLocatorUrl(url) && url.contains(QStringLiteral("/media/soundcloud:tracks:"));
}

// /tracks/{id}/stream РѕР±С‹С‡РЅРѕ СЂРµРґРёСЂРµРєС‚РёС‚ РЅР° РјРµРґРёР°; РїР»РµРµСЂ РјРѕР¶РµС‚ РїСЂРѕР№С‚Рё СЂРµРґРёСЂРµРєС‚ СЃР°Рј.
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

    // Р•СЃР»Рё РїРѕР»СЊР·РѕРІР°С‚РµР»СЊ РІСЃС‚Р°РІРёР» JSON/С‚РµРєСЃС‚ СЃ client_id, РїРѕРїСЂРѕР±СѓРµРј РёР·РІР»РµС‡СЊ РµРіРѕ.
    if (!trimmed.startsWith(QStringLiteral("http://"))
        && !trimmed.startsWith(QStringLiteral("https://"))) {
        const QRegularExpression re(QStringLiteral("client_id[\"'=:\\s]+([A-Za-z0-9_-]+)"));
        const QRegularExpressionMatch m = re.match(trimmed);
        if (m.hasMatch()) {
            setClientId(m.captured(1));
            emit errorOccurred(tr("client_id СЃРѕС…СЂР°РЅС‘РЅ. РўРµРїРµСЂСЊ РІСЃС‚Р°РІСЊС‚Рµ СЃСЃС‹Р»РєСѓ РЅР° РїР»РµР№Р»РёСЃС‚ SoundCloud."));
            return;
        }
    } else {
        // Р•СЃР»Рё РІ URL СѓР¶Рµ РµСЃС‚СЊ client_id, СЃРѕС…СЂР°РЅРёРј РµРіРѕ РєР°Рє Р°РєС‚СѓР°Р»СЊРЅС‹Р№.
        const QUrl parsed(trimmed);
        const QUrlQuery q(parsed);
        const QString cid = q.queryItemValue(QStringLiteral("client_id")).trimmed();
        if (!cid.isEmpty())
            setClientId(cid);
    }

    // РќРѕРІР°СЏ Р·Р°РіСЂСѓР·РєР° РѕС‚РјРµРЅСЏРµС‚ РїСЂРµРґС‹РґСѓС‰СѓСЋ (РёРіРЅРѕСЂРёСЂСѓРµРј СЃС‚Р°СЂС‹Рµ РѕС‚РІРµС‚С‹ РїРѕ generation).
    ++m_generation;
    resetState();
    setLoading(true);

    const quint64 generation = m_generation;

    // РЎРѕРєСЂР°С‰С‘РЅРЅС‹Рµ СЃСЃС‹Р»РєРё on.soundcloud.com СЃРЅР°С‡Р°Р»Р° СЂР°Р·РІРѕСЂР°С‡РёРІР°РµРј РґРѕ РїРѕР»РЅРѕРіРѕ URL.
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
                emit errorOccurred(tr("РќРµ СѓРґР°Р»РѕСЃСЊ РѕС‚РєСЂС‹С‚СЊ СЃСЃС‹Р»РєСѓ SoundCloud: %1")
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
        // Fallback РЅР° СЃС‚Р°СЂС‹Р№ resolve endpoint РїСЂРё auth-РѕС€РёР±РєРµ.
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
            emit errorOccurred(tr("SoundCloud РѕС‚РєР»РѕРЅРёР» Р·Р°РїСЂРѕСЃ (HTTP %1). "
                                  "Client ID РЅРµРґРµР№СЃС‚РІРёС‚РµР»РµРЅ/СѓСЃС‚Р°СЂРµР». "
                                  "РЈРєР°Р¶РёС‚Рµ Р°РєС‚СѓР°Р»СЊРЅС‹Р№ client_id РІ РЅР°СЃС‚СЂРѕР№РєР°С… Рё РїРѕРїСЂРѕР±СѓР№С‚Рµ СЃРЅРѕРІР°.")
                                   .arg(status));
        } else if (status == 404) {
            emit errorOccurred(tr("SoundCloud РЅРµ РЅР°С€С‘Р» СЂРµСЃСѓСЂСЃ (HTTP 404). "
                                  "РџСЂРѕРІРµСЂСЊС‚Рµ СЃСЃС‹Р»РєСѓ РЅР° РїР»РµР№Р»РёСЃС‚/С‚СЂРµРє. "
                                  "Р•СЃР»Рё СЃСЃС‹Р»РєР° РІРµСЂРЅР°СЏ, РїСЂРёС‡РёРЅРѕР№ РјРѕР¶РµС‚ Р±С‹С‚СЊ СѓСЃС‚Р°СЂРµРІС€РёР№ client_id."));
        } else {
            emit errorOccurred(tr("SoundCloud: %1").arg(reply->errorString()));
        }
        setLoading(false);
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        emit errorOccurred(tr("РќРµРІРµСЂРЅС‹Р№ РѕС‚РІРµС‚ РѕС‚ SoundCloud"));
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

    emit errorOccurred(tr("РЎСЃС‹Р»РєР° РЅРµ СЏРІР»СЏРµС‚СЃСЏ РїР»РµР№Р»РёСЃС‚РѕРј РёР»Рё С‚СЂРµРєРѕРј SoundCloud"));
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

    // Р’СЃРµРіРґР° РёСЃРїРѕР»СЊР·СѓРµРј Р°РєС‚СѓР°Р»СЊРЅС‹Р№ client_id РёР· РЅР°СЃС‚СЂРѕРµРє РїСЂРёР»РѕР¶РµРЅРёСЏ.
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
    // Р‘Р»РѕРєРёСЂСѓРµРј С‚РѕР»СЊРєРѕ СЏРІРЅРѕ РЅРµРґРѕСЃС‚СѓРїРЅС‹Рµ С‚СЂРµРєРё. РћС‚СЃСѓС‚СЃС‚РІСѓСЋС‰РёРµ РїРѕР»СЏ РЅРµ СЃС‡РёС‚Р°РµРј Р±Р»РѕРєРёСЂРѕРІРєРѕР№.
    const bool blocked = (streamableVal.isBool() && !streamable)
                         || policy == QStringLiteral("BLOCK")
                         || access == QStringLiteral("blocked");
    if (blocked)
        return t; // title СЃРѕС…СЂР°РЅС‘РЅ, РЅРѕ locator РїСѓСЃС‚РѕР№ -> С‚СЂРµРє Р±СѓРґРµС‚ РїСЂРѕРїСѓС‰РµРЅ

    QStringList candidates = pickTranscodingUrls(track);

    const QString streamUrl = track.value(QStringLiteral("stream_url")).toString();
    if (!streamUrl.isEmpty())
        candidates.append(streamUrl);

    if (t.id > 0) {
        candidates.append(QStringLiteral("https://api-v2.soundcloud.com/tracks/%1/stream").arg(t.id));
        candidates.append(QStringLiteral("https://api.soundcloud.com/tracks/%1/stream").arg(t.id));
    }

    // РќРѕСЂРјР°Р»РёР·СѓРµРј (client_id + СѓРЅРёРєР°Р»СЊРЅРѕСЃС‚СЊ), СЃРѕС…СЂР°РЅСЏСЏ РїРѕСЂСЏРґРѕРє.
    QStringList normalized;
    QSet<QString> seen;
    for (const QString &c : candidates) {
        QString u = withClientId(c);
        if (u.isEmpty() || seen.contains(u))
            continue;
        // РќРµРєРѕС‚РѕСЂС‹Рµ С‚СЂРµРєРё С‚СЂРµР±СѓСЋС‚ track_authorization РІ query.
        if (!t.trackAuthorization.isEmpty() && !u.contains(QStringLiteral("track_authorization="))) {
            QUrl qu(u);
            QUrlQuery qq(qu);
            qq.addQueryItem(QStringLiteral("track_authorization"), t.trackAuthorization);
            qu.setQuery(qq);
            u = qu.toString();
        }
        seen.insert(u);
        normalized.append(u);
    }

    t.candidates = normalized;
    if (!t.candidates.isEmpty())
        t.locatorUrl = t.candidates.takeFirst();
    return t;
}

void SoundCloudClient::enqueueTrack(const QJsonObject &track, int originalIndex)
{
    Q_UNUSED(originalIndex);
    const PendingTrack t = trackFromObject(track);
    // РџСЂРѕРїСѓСЃРєР°РµРј СЏРІРЅРѕ РЅРµРґРѕСЃС‚СѓРїРЅС‹Рµ/РЅРµСЃС‚СЂРёРјР°Р±РµР»СЊРЅС‹Рµ С‚СЂРµРєРё Р±РµР· РјРµС‚Р°РґР°РЅРЅС‹С….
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

    // РџР»РµР№Р»РёСЃС‚ РјРѕР¶РµС‚ РІРѕР·РІСЂР°С‰Р°С‚СЊ СѓСЂРµР·Р°РЅРЅС‹Рµ РѕР±СЉРµРєС‚С‹ С‚СЂРµРєРѕРІ (С‡Р°СЃС‚Рѕ С‚РѕР»СЊРєРѕ id).
    // РЎРѕС…СЂР°РЅСЏРµРј РїРѕСЂСЏРґРѕРє Рё РґРѕР·Р°РіСЂСѓР¶Р°РµРј РЅРµРґРѕСЃС‚Р°СЋС‰РёРµ РјРµС‚Р°РґР°РЅРЅС‹Рµ Р±Р°С‚С‡Р°РјРё.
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

    // Р•СЃР»Рё СЌС‚Рѕ Р±С‹Р» РѕРґРёРЅРѕС‡РЅС‹Р№ С‚СЂРµРє СЃ РїРѕР»РЅС‹РјРё РґР°РЅРЅС‹РјРё (РёР»Рё РЅРµС‚ ids) вЂ” РѕР±СЂР°Р±РѕС‚Р°РµРј РЅР°РїСЂСЏРјСѓСЋ.
    if (orderedIds.isEmpty()) {
        // fallback: РїРѕРїСЂРѕР±СѓРµРј РєР°Рє РѕРґРёРЅРѕС‡РЅС‹Р№ РѕР±СЉРµРєС‚
        for (const QJsonValue &value : tracksArray) {
            const QJsonObject track = value.toObject();
            if (!track.value(QStringLiteral("title")).toString().isEmpty())
                enqueueTrack(track, 0);
        }
        startStreamResolution();
        return;
    }

    // Р—Р°РїРѕРјРЅРёРј РїРѕСЂСЏРґРѕРє id, С‡С‚РѕР±С‹ РїРѕСЃР»Рµ РґРѕР·Р°РіСЂСѓР·РєРё РІРѕСЃСЃС‚Р°РЅРѕРІРёС‚СЊ РїРѕСЃР»РµРґРѕРІР°С‚РµР»СЊРЅРѕСЃС‚СЊ.
    // Р’СЂРµРјРµРЅРЅРѕ РїРѕР»РѕР¶РёРј ids РІ m_pendingTrackIds РґР»СЏ РґРѕР·Р°РіСЂСѓР·РєРё, Р° РїРѕСЂСЏРґРѕРє СЃРѕС…СЂР°РЅРёРј РѕС‚РґРµР»СЊРЅРѕ
    // С‡РµСЂРµР· m_tracksById + orderedIds. РСЃРїРѕР»СЊР·СѓРµРј m_orderedTracks РєР°Рє РєРѕРЅС‚РµР№РЅРµСЂ РїРѕСЂСЏРґРєР° РїРѕР·Р¶Рµ.
    // РҐР°Рє: СЃРѕС…СЂР°РЅРёРј РїРѕСЂСЏРґРѕРє РІ m_playlistTitle РЅРµ Р±СѓРґРµРј; РёСЃРїРѕР»СЊР·СѓРµРј Р»РѕРєР°Р»СЊРЅС‹Р№ Р·Р°С…РІР°С‚ С‡РµСЂРµР· Р»СЏРјР±РґС‹ РЅРµРІРѕР·РјРѕР¶РЅРѕ.
    // РџРѕСЌС‚РѕРјСѓ СЃРѕС…СЂР°РЅСЏРµРј РїРѕСЂСЏРґРѕРє ids РІ m_orderedTracks РєР°Рє placeholder РїРѕ id.
    m_orderedTracks.clear();
    m_orderedTracks.reserve(orderedIds.size());
    for (int id : orderedIds) {
        PendingTrack placeholder;
        placeholder.id = id;
        m_orderedTracks.append(placeholder);
    }

    if (m_pendingTrackIds.isEmpty()) {
        // Р’СЃРµ РґР°РЅРЅС‹Рµ СѓР¶Рµ РµСЃС‚СЊ.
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

    // Р‘Р°С‚С‡-РґРѕР·Р°РіСЂСѓР·РєР° РЅРµРґРѕСЃС‚Р°СЋС‰РёС… С‚СЂРµРєРѕРІ.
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
            // РќРµ С„Р°С‚Р°Р»СЊРЅРѕ: С‡Р°СЃС‚СЊ С‚СЂРµРєРѕРІ РјРѕР¶РµС‚ РЅРµ РґРѕРіСЂСѓР·РёС‚СЊСЃСЏ, РѕС‚РґР°С‘Рј РѕСЃС‚Р°Р»СЊРЅРѕРµ.
            ++m_resolveFailures;
        }

        if (m_batchesPending > 0)
            return;

        // РЎРѕР±РёСЂР°РµРј С„РёРЅР°Р»СЊРЅС‹Р№ СЃРїРёСЃРѕРє РІ РёСЃС…РѕРґРЅРѕРј РїРѕСЂСЏРґРєРµ.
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
        emit errorOccurred(tr("РќРµ СѓРґР°Р»РѕСЃСЊ РїРѕР»СѓС‡РёС‚СЊ С‚СЂРµРєРё РёР· РїР»РµР№Р»РёСЃС‚Р°. "
                              "РџСЂРѕРІРµСЂСЊС‚Рµ СЃСЃС‹Р»РєСѓ РёР»Рё РґРѕСЃС‚СѓРїРЅРѕСЃС‚СЊ РїР»РµР№Р»РёСЃС‚Р°."));
        setLoading(false);
        return;
    }

    m_nextResolveIndex = 0;
    m_activeResolutions = 0;
    m_finishing = false;

    // РџРѕСЃР»РµРґРѕРІР°С‚РµР»СЊРЅРѕ (1 Р·Р°РїСЂРѕСЃ), С‡С‚РѕР±С‹ Р±РµР·РѕРїР°СЃРЅРѕ РїРµСЂРµРёРіСЂС‹РІР°С‚СЊ fallback-РєР°РЅРґРёРґР°С‚С‹
    // РґР»СЏ РѕРґРЅРѕРіРѕ С‚СЂРµРєР° Р±РµР· РіРѕРЅРѕРє. Р—Р°РїСЂРѕСЃС‹ РјР°Р»РµРЅСЊРєРёРµ (JSON/redirect), СЌС‚РѕРіРѕ РґРѕСЃС‚Р°С‚РѕС‡РЅРѕ.
    resolveNextStream();
}

void SoundCloudClient::resolveNextStream()
{
    if (m_finishing)
        return;

    // Р РµР·РѕР»РІРёРј С‚РѕР»СЊРєРѕ transcoding-Р»РѕРєР°С‚РѕСЂС‹ (/media/soundcloud:tracks:...),
    // РїРѕС‚РѕРјСѓ С‡С‚Рѕ РѕРЅРё РІРѕР·РІСЂР°С‰Р°СЋС‚ JSON {"url":"..."} Рё РїР»РµРµСЂ РёС… РЅРµ РїРѕРЅРёРјР°РµС‚.
    // /tracks/{id}/stream РѕСЃС‚Р°РІР»СЏРµРј РєР°Рє РµСЃС‚СЊ: QMediaPlayer/Р±РµРєРµРЅРґ СЃР°Рј СЃР»РµРґСѓРµС‚ СЂРµРґРёСЂРµРєС‚Р°Рј.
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

        // РќРµРёР·РІРµСЃС‚РЅС‹Р№ РЅРµ-API URL: СЃС‡РёС‚Р°РµРј РµРіРѕ РїРѕС‚РµРЅС†РёР°Р»СЊРЅРѕ РїСЂРѕРёРіСЂС‹РІР°РµРјС‹Рј.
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
    // Manual redirect: РЅРµ СЃРєР°С‡РёРІР°РµРј РїРѕС‚РµРЅС†РёР°Р»СЊРЅС‹Р№ РјРµРґРёР°-РѕС‚РІРµС‚ С†РµР»РёРєРѕРј.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, index, generation]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool isRedirect = status >= 300 && status < 400;
        const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        const QUrl replyUrl = reply->url();

        // Р•СЃР»Рё СЌС‚Рѕ СѓР¶Рµ РјРµРґРёР°-РѕС‚РІРµС‚ (РЅРµ redirect), РЅРµ С‡РёС‚Р°РµРј С‚РµР»Рѕ РІ РїР°РјСЏС‚СЊ.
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
                failureDetail = QStringLiteral("redirect Р±РµР· Location");
        } else if (reply->error() == QNetworkReply::NoError) {
            if (looksLikeMediaResponse) {
                // РљРѕРЅРµС‡РЅС‹Р№ URL СѓР¶Рµ РїСЂРёРіРѕРґРµРЅ РґР»СЏ РїР»РµРµСЂР°.
                setLocator(replyUrl.toString());
                // Р’Р°Р¶РЅРѕ: РЅРµ С‡РёС‚Р°РµРј С‚РµР»Рѕ.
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
                        failureDetail = QStringLiteral("JSON Р±РµР· url");
                } else {
                    const QString bodyText = QString::fromUtf8(body).trimmed();
                    if (bodyText.startsWith(QStringLiteral("http")))
                        setLocator(bodyText);
                    else if (status == 200 && replyUrl.isValid())
                        setLocator(replyUrl.toString()); // РїРѕСЃР»РµРґРЅРёР№ С€Р°РЅСЃ
                    else
                        failureDetail = QStringLiteral("РЅРµРѕР¶РёРґР°РЅРЅС‹Р№ РѕС‚РІРµС‚");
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
        } else if (index >= 0 && index < m_orderedTracks.size()) {
            if (!m_orderedTracks[index].candidates.isEmpty()) {
                m_orderedTracks[index].locatorUrl = m_orderedTracks[index].candidates.takeFirst();
                // РџРµСЂРµРѕР±СЂР°Р±РѕС‚Р°РµРј СЌС‚РѕС‚ РёРЅРґРµРєСЃ СЃРѕ СЃР»РµРґСѓСЋС‰РёРј РєР°РЅРґРёРґР°С‚РѕРј.
                if (m_nextResolveIndex > index)
                    m_nextResolveIndex = index;
            } else {
                // РџРѕСЃР»РµРґРЅРёР№ fallback: РµСЃР»Рё РµСЃС‚СЊ id, РїРѕРїСЂРѕР±СѓРµРј РїСЂСЏРјРѕР№ stream endpoint.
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
                    // РћСЃС‚Р°РІРёРј locator РєР°Рє РµСЃС‚СЊ; finishIfReady() РѕС‚С„РёР»СЊС‚СЂСѓРµС‚ РЅРµРїСЂРёРіРѕРґРЅС‹Р№.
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

        // РќРµРёР·РІРµСЃС‚РЅС‹Рµ API-URL Р±РµР· РїСЂРёР·РЅР°РєРѕРІ РјРµРґРёР° Р»СѓС‡С€Рµ РЅРµ РѕС‚РґР°РІР°С‚СЊ РїР»РµРµСЂСѓ.
        if (isApiLocatorUrl(t.locatorUrl) && !looksLikeDirectMediaUrl(t.locatorUrl)
            && !isTrackStreamLocatorUrl(t.locatorUrl)) {
            ++unresolvedApiLocators;
            continue;
        }

        Song s;
        s.title = t.title;
        s.artist = t.artist.isEmpty() ? tr("SoundCloud") : t.artist;
        s.source = t.locatorUrl;
        songs.append(s);
    }

    if (songs.isEmpty()) {
        QString details;
        if (unresolvedApiLocators > 0)
            details = tr(" (РЅРµ СѓРґР°Р»РѕСЃСЊ СЂР°Р·СЂРµС€РёС‚СЊ РїРѕС‚РѕРєРѕРІС‹Рµ URL РґР»СЏ %1 С‚СЂРµРє(РѕРІ))")
                          .arg(unresolvedApiLocators);
        else if (missingMetadata > 0)
            details = tr(" (С‚СЂРµРєРё Р±РµР· РґРѕСЃС‚СѓРїРЅС‹С… РјРµС‚Р°РґР°РЅРЅС‹С…/СЃС‚СЂРёРјР°: %1)")
                          .arg(missingMetadata);
        if (!m_lastResolveError.isEmpty())
            details += tr(" РџРѕСЃР»РµРґРЅСЏСЏ РѕС€РёР±РєР°: %1.").arg(m_lastResolveError);

        emit errorOccurred(tr("РќРµ СѓРґР°Р»РѕСЃСЊ РїРѕР»СѓС‡РёС‚СЊ РїРѕС‚РѕРєРѕРІС‹Рµ СЃСЃС‹Р»РєРё РЅР° С‚СЂРµРєРё.%1 "
                              "РџСЂРѕРІРµСЂСЊС‚Рµ client_id, РґРѕСЃС‚СѓРїРЅРѕСЃС‚СЊ РїР»РµР№Р»РёСЃС‚Р° Рё СЂРµРіРёРѕРЅР°Р»СЊРЅС‹Рµ РѕРіСЂР°РЅРёС‡РµРЅРёСЏ.")
                               .arg(details));
        setLoading(false);
        return;
    }

    // РћСЃРІРѕР±РѕР¶РґР°РµРј РїСЂРѕРјРµР¶СѓС‚РѕС‡РЅС‹Рµ РґР°РЅРЅС‹Рµ РґРѕ СЌРјРёС‚Р° СЃРёРіРЅР°Р»Р° (РІР°Р¶РЅРѕ РЅР° Android).
    m_tracksById.clear();
    m_pendingTrackIds.clear();

    setActive(true);
    emit playlistReady(songs);
    setLoading(false);
}

void SoundCloudClient::deactivate()
{
    if (!m_active && !m_loading)
        return;
    // РРЅРІР°Р»РёРґРёСЂСѓРµРј РЅРµР·Р°РІРµСЂС€С‘РЅРЅС‹Рµ СЃРµС‚РµРІС‹Рµ РѕС‚РІРµС‚С‹.
    ++m_generation;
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


