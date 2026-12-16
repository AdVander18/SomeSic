#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QString>
#include <QUrl>
#include <QVector>

#include "songmodel.h"

class QNetworkReply;

// Spotify search/playback integration.
// Uses Spotify Web API search with a bearer access token. Playback/download uses
// preview URLs returned by the API (30s previews) when available.
class SpotifyClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QString accessToken READ accessToken WRITE setAccessToken NOTIFY accessTokenChanged)
    Q_PROPERTY(SongModel *searchResults READ searchResults CONSTANT)
    Q_PROPERTY(bool searching READ searching NOTIFY searchingChanged)
    Q_PROPERTY(QString searchError READ searchError NOTIFY searchErrorChanged)
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY loadingMoreChanged)
    Q_PROPERTY(bool hasMoreResults READ hasMoreResults NOTIFY hasMoreResultsChanged)
    Q_PROPERTY(int totalResults READ totalResults NOTIFY totalResultsChanged)
    Q_PROPERTY(bool searchLimitReached READ searchLimitReached CONSTANT)
    Q_PROPERTY(int searchResultLimit READ searchResultLimit CONSTANT)

public:
    explicit SpotifyClient(QObject *parent = nullptr);

    bool active() const { return m_active; }
    QString accessToken() const { return m_accessToken; }
    SongModel *searchResults() { return &m_searchResults; }
    bool searching() const { return m_searching; }
    QString searchError() const { return m_searchError; }
    bool loadingMore() const { return m_searchLoadingMore; }
    bool hasMoreResults() const { return m_searchHasMore; }
    int totalResults() const { return m_searchTotal; }
    bool searchLimitReached() const { return false; }
    static int searchResultLimit() { return 0; }

    Q_INVOKABLE void setAccessToken(const QString &accessToken);
    Q_INVOKABLE void deactivate();
    Q_INVOKABLE void search(const QString &query);
    Q_INVOKABLE void clearSearch();
    Q_INVOKABLE void loadMoreSearchResults();
    Q_INVOKABLE void playSearchResult(int index);

signals:
    void activeChanged(bool active);
    void accessTokenChanged();
    void searchingChanged();
    void searchErrorChanged();
    void loadingMoreChanged();
    void hasMoreResultsChanged();
    void totalResultsChanged();
    void searchPlaybackRequested(const QVector<Song> &songs, int index);

private:
    void setActive(bool active);
    void setSearching(bool searching);
    void setSearchError(const QString &message);
    void setLoadingMore(bool loading);
    void setHasMoreResults(bool hasMore);
    void setTotalResults(int total);
    void fetchSearchPage(quint64 generation, bool firstPage);
    void requestAnonymousToken(quint64 generation, bool firstPage);
    void handleAnonymousTokenReply(QNetworkReply *reply, quint64 generation, bool firstPage);
    void sendSearchRequest(quint64 generation, bool firstPage);
    void handleSearchReply(QNetworkReply *reply, quint64 generation, bool firstPage);
    static QString normalizeToken(const QString &raw);

    QNetworkAccessManager m_network;
    QString m_accessToken;
    QString m_anonymousToken;

    SongModel m_searchResults;
    QVector<Song> m_searchSongs;
    QSet<QString> m_searchKeys;
    QString m_searchQuery;
    int m_searchOffset = 0;
    quint64 m_searchGeneration = 0;
    bool m_searching = false;
    bool m_searchLoadingMore = false;
    bool m_searchHasMore = false;
    int m_searchTotal = 0;
    QString m_searchError;
    bool m_active = false;
    bool m_searchAuthRetried = false;
};
