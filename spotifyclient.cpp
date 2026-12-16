#include "spotifyclient.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QUrlQuery>

static const int kSearchPageSize = 50;
static const QString kAccessTokenSettingKey = QStringLiteral("spotify/accessToken");
static const QString kSearchUrl = QStringLiteral("https://api.spotify.com/v1/search");
static const QString kAnonymousTokenUrl =
    QStringLiteral("https://open.spotify.com/get_access_token?reason=transport&productType=web_player");

SpotifyClient::SpotifyClient(QObject *parent)
    : QObject(parent)
{
    QSettings settings;
    const QString saved = normalizeToken(settings.value(kAccessTokenSettingKey).toString());
    const QString env = normalizeToken(qEnvironmentVariable("SPOTIFY_ACCESS_TOKEN"));
    m_accessToken = env.isEmpty() ? saved : env;

    m_network.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

QString SpotifyClient::normalizeToken(const QString &raw)
{
    QString token = raw.trimmed();
    if (token.startsWith(QLatin1Char('"')) && token.endsWith(QLatin1Char('"')) && token.size() >= 2)
        token = token.mid(1, token.size() - 2).trimmed();

    const QRegularExpression bearer(QStringLiteral("^Bearer\\s+"), QRegularExpression::CaseInsensitiveOption);
    token.remove(bearer);

    const QRegularExpression re(QStringLiteral("access_token=([^&\\s\"']+)"));
    const QRegularExpressionMatch match = re.match(token);
    if (match.hasMatch())
        return match.captured(1).trimmed();
    return token;
}

void SpotifyClient::setAccessToken(const QString &accessToken)
{
    const QString normalized = normalizeToken(accessToken);
    if (m_accessToken == normalized)
        return;

    m_accessToken = normalized;
    QSettings settings;
    if (normalized.isEmpty())
        settings.remove(kAccessTokenSettingKey);
    else
        settings.setValue(kAccessTokenSettingKey, normalized);
    emit accessTokenChanged();
}

void SpotifyClient::search(const QString &query)
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        clearSearch();
        return;
    }

    ++m_searchGeneration;
    const quint64 generation = m_searchGeneration;
    m_searchAuthRetried = false;

    setSearchError({});
    m_searchKeys.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
    m_searchQuery = trimmed;
    m_searchOffset = 0;
    setHasMoreResults(false);
    setLoadingMore(false);
    setTotalResults(0);
    setSearching(true);

    fetchSearchPage(generation, /*firstPage=*/true);
}

void SpotifyClient::loadMoreSearchResults()
{
    if (m_searchQuery.isEmpty() || !m_searchHasMore || m_searching || m_searchLoadingMore)
        return;

    setLoadingMore(true);
    fetchSearchPage(m_searchGeneration, /*firstPage=*/false);
}

void SpotifyClient::fetchSearchPage(quint64 generation, bool firstPage)
{
    const QString token = !m_accessToken.isEmpty() ? m_accessToken : m_anonymousToken;
    if (token.isEmpty()) {
        requestAnonymousToken(generation, firstPage);
        return;
    }

    sendSearchRequest(generation, firstPage);
}

void SpotifyClient::requestAnonymousToken(quint64 generation, bool firstPage)
{
    QNetworkRequest request{QUrl(kAnonymousTokenUrl)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, firstPage]() {
                handleAnonymousTokenReply(reply, generation, firstPage);
            });
}

void SpotifyClient::handleAnonymousTokenReply(QNetworkReply *reply, quint64 generation, bool firstPage)
{
    reply->deleteLater();
    if (generation != m_searchGeneration)
        return;

    if (reply->error() != QNetworkReply::NoError) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (firstPage)
            setSearching(false);
        else
            setLoadingMore(false);
        setSearchError(tr("Не удалось получить токен Spotify (HTTP %1). "
                          "Укажите access token в настройках Spotify.")
                           .arg(status));
        return;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    const QString token = normalizeToken(
        doc.object().value(QStringLiteral("accessToken")).toString());
    if (token.isEmpty()) {
        if (firstPage)
            setSearching(false);
        else
            setLoadingMore(false);
        setSearchError(tr("Spotify не вернул access token. Укажите токен вручную в настройках."));
        return;
    }

    m_anonymousToken = token;
    sendSearchRequest(generation, firstPage);
}

void SpotifyClient::sendSearchRequest(quint64 generation, bool firstPage)
{
    const QString token = !m_accessToken.isEmpty() ? m_accessToken : m_anonymousToken;
    QUrl url(kSearchUrl);
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("q"), m_searchQuery);
    params.addQueryItem(QStringLiteral("type"), QStringLiteral("track"));
    params.addQueryItem(QStringLiteral("limit"), QString::number(kSearchPageSize));
    params.addQueryItem(QStringLiteral("offset"), QString::number(m_searchOffset));
    params.addQueryItem(QStringLiteral("market"), QStringLiteral("from_token"));
    url.setQuery(params);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Authorization", QByteArray("Bearer ") + token.toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, firstPage]() {
                handleSearchReply(reply, generation, firstPage);
            });
}

void SpotifyClient::handleSearchReply(QNetworkReply *reply, quint64 generation, bool firstPage)
{
    reply->deleteLater();
    if (generation != m_searchGeneration)
        return;

    if (firstPage)
        setSearching(false);
    else
        setLoadingMore(false);

    if (reply->error() != QNetworkReply::NoError) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();

        // Retry once by refreshing anonymous token when it expired.
        if ((status == 401 || status == 403) && m_accessToken.isEmpty() && !m_searchAuthRetried) {
            m_searchAuthRetried = true;
            m_anonymousToken.clear();
            if (firstPage)
                setSearching(true);
            else
                setLoadingMore(true);
            requestAnonymousToken(generation, firstPage);
            return;
        }

        if (status == 401 || status == 403) {
            setSearchError(tr("Spotify отклонил запрос (HTTP %1). Укажите действующий access token.")
                               .arg(status));
        } else if (status == 429) {
            setSearchError(tr("Spotify временно ограничил запросы (HTTP 429). Попробуйте позже."));
        } else {
            QJsonParseError parseError;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
            const QString msg = doc.object()
                                    .value(QStringLiteral("error"))
                                    .toObject()
                                    .value(QStringLiteral("message"))
                                    .toString();
            setSearchError(msg.isEmpty()
                               ? tr("Не удалось выполнить поиск в Spotify: %1").arg(reply->errorString())
                               : tr("Ошибка Spotify: %1").arg(msg));
        }
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        setSearchError(tr("Некорректный ответ поиска Spotify"));
        return;
    }

    const QJsonObject tracks = doc.object().value(QStringLiteral("tracks")).toObject();
    const QJsonArray items = tracks.value(QStringLiteral("items")).toArray();
    const int total = tracks.value(QStringLiteral("total")).toInt();
    const QString next = tracks.value(QStringLiteral("next")).toString();

    QVector<Song> newSongs;
    newSongs.reserve(items.size());
    int missingPreview = 0;

    for (const QJsonValue &value : items) {
        const QJsonObject track = value.toObject();
        const QString id = track.value(QStringLiteral("id")).toString().trimmed();
        const QString title = track.value(QStringLiteral("name")).toString().trimmed();
        const QString previewUrl = track.value(QStringLiteral("preview_url")).toString().trimmed();

        if (title.isEmpty() || id.isEmpty())
            continue;

        const QString key = QStringLiteral("spotify:%1").arg(id);
        if (m_searchKeys.contains(key))
            continue;

        if (previewUrl.isEmpty()) {
            ++missingPreview;
            continue;
        }

        QStringList artists;
        const QJsonArray artistArray = track.value(QStringLiteral("artists")).toArray();
        for (const QJsonValue &artistValue : artistArray) {
            const QString name = artistValue.toObject().value(QStringLiteral("name")).toString().trimmed();
            if (!name.isEmpty())
                artists.append(name);
        }

        m_searchKeys.insert(key);

        Song song;
        song.title = title;
        song.artist = artists.isEmpty() ? QStringLiteral("Spotify") : artists.join(QStringLiteral(", "));
        song.source = previewUrl;
        song.downloadSource = previewUrl;
        song.downloadKey = key;
        newSongs.append(song);
    }

    const int requestOffset = m_searchOffset;
    m_searchOffset = requestOffset + items.size();

    if (firstPage) {
        m_searchSongs = newSongs;
        m_searchResults.setSongs(newSongs);
    } else if (!newSongs.isEmpty()) {
        m_searchSongs += newSongs;
        m_searchResults.appendSongs(newSongs);
    }

    setTotalResults(total);
    const bool hasMoreByTotal = total > 0 && m_searchOffset < total;
    const bool hasMoreByNext = !next.isEmpty();
    setHasMoreResults(!items.isEmpty() && (hasMoreByNext || hasMoreByTotal));

    if (m_searchSongs.isEmpty() && missingPreview > 0) {
        setSearchError(tr("Треки найдены, но у них нет preview URL для воспроизведения/скачивания."));
    }
}

void SpotifyClient::clearSearch()
{
    ++m_searchGeneration;
    setSearching(false);
    setLoadingMore(false);
    setHasMoreResults(false);
    setTotalResults(0);
    setSearchError({});
    m_searchQuery.clear();
    m_searchOffset = 0;
    m_searchKeys.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
}

void SpotifyClient::playSearchResult(int index)
{
    if (index < 0 || index >= m_searchSongs.size())
        return;

    setActive(true);
    emit searchPlaybackRequested(m_searchSongs, index);
}

void SpotifyClient::deactivate()
{
    if (!m_active)
        return;
    setActive(false);
}

void SpotifyClient::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    emit activeChanged(active);
}

void SpotifyClient::setSearching(bool searching)
{
    if (m_searching == searching)
        return;
    m_searching = searching;
    emit searchingChanged();
}

void SpotifyClient::setSearchError(const QString &message)
{
    if (m_searchError == message)
        return;
    m_searchError = message;
    emit searchErrorChanged();
}

void SpotifyClient::setLoadingMore(bool loading)
{
    if (m_searchLoadingMore == loading)
        return;
    m_searchLoadingMore = loading;
    emit loadingMoreChanged();
}

void SpotifyClient::setHasMoreResults(bool hasMore)
{
    if (m_searchHasMore == hasMore)
        return;
    m_searchHasMore = hasMore;
    emit hasMoreResultsChanged();
}

void SpotifyClient::setTotalResults(int total)
{
    if (m_searchTotal == total)
        return;
    m_searchTotal = total;
    emit totalResultsChanged();
}
