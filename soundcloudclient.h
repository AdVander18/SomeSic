#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QNetworkAccessManager>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVector>
#include "songmodel.h"

class QNetworkReply;

class SoundCloudClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QString clientId READ clientId WRITE setClientId NOTIFY clientIdChanged)
    // Результаты поиска по каталогу SoundCloud (модель для списка в QML).
    Q_PROPERTY(SongModel *searchResults READ searchResults CONSTANT)
    // Загруженный плейлист SoundCloud (для отображения во втором разделе).
    Q_PROPERTY(SongModel *playlistModel READ playlistModel CONSTANT)
    Q_PROPERTY(bool searching READ searching NOTIFY searchingChanged)
    Q_PROPERTY(QString searchError READ searchError NOTIFY searchErrorChanged)
    // Догрузка следующей страницы выдачи SoundCloud.
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY loadingMoreChanged)
    Q_PROPERTY(bool hasMoreResults READ hasMoreResults NOTIFY hasMoreResultsChanged)
    // Сколько всего треков нашёл SoundCloud (0, если неизвестно).
    Q_PROPERTY(int totalResults READ totalResults NOTIFY totalResultsChanged)
    // Достигнут предел выдачи SoundCloud (300 результатов на запрос):
    // догружать больше нечего, хотя totalResults может быть больше.
    Q_PROPERTY(bool searchLimitReached READ searchLimitReached NOTIFY searchLimitReachedChanged)
    // Максимум результатов, которые SoundCloud отдаёт по одному запросу.
    Q_PROPERTY(int searchResultLimit READ searchResultLimit CONSTANT)

public:
    explicit SoundCloudClient(QObject *parent = nullptr);

    bool loading() const { return m_loading; }
    bool active() const { return m_active; }
    QString clientId() const { return m_clientId; }
    SongModel *searchResults() { return &m_searchResults; }
    SongModel *playlistModel() { return &m_playlistModel; }
    bool searching() const { return m_searching; }
    QString searchError() const { return m_searchError; }
    bool loadingMore() const { return m_searchLoadingMore; }
    bool hasMoreResults() const { return m_searchHasMore; }
    int totalResults() const { return m_searchTotal; }
    bool searchLimitReached() const { return m_searchLimitReached; }
    static int searchResultLimit();

    Q_INVOKABLE void loadPlaylist(const QString &url);
    // Возврат к локальной библиотеке (выключает режим SoundCloud-плейлиста).
    Q_INVOKABLE void deactivate();
    Q_INVOKABLE void setClientId(const QString &clientId);
    // Поиск треков в каталоге SoundCloud по строке запроса.
    Q_INVOKABLE void search(const QString &query);
    // Сбрасывает результаты поиска и отменяет незавершённый запрос.
    Q_INVOKABLE void clearSearch();
    // Догружает следующую страницу результатов (если она есть).
    Q_INVOKABLE void loadMoreSearchResults();
    // Воспроизводит результат поиска по индексу в текущей модели.
    Q_INVOKABLE void playSearchResult(int index);
    // Воспроизвести трек из загруженного плейлиста (второй раздел).
    Q_INVOKABLE void playPlaylistTrack(int index);

signals:
    void playlistReady(const QVector<Song> &songs);
    void errorOccurred(const QString &message);
    void loadingChanged(bool loading);
    void activeChanged(bool active);
    void clientIdChanged();
    void searchingChanged();
    void searchErrorChanged();
    void loadingMoreChanged();
    void hasMoreResultsChanged();
    void totalResultsChanged();
    void searchLimitReachedChanged();
    // Запрос на воспроизведение результатов поиска: songs — весь список
    // результатов, index — выбранный трек (чтобы next/prev работали).
    void searchPlaybackRequested(const QVector<Song> &songs, int index);

private:
    struct PendingTrack {
        qint64 id = 0;
        QString title;
        QString artist;
        QString trackAuthorization;
        QString locatorUrl;      // Текущий URL (транскодинг/stream/media)
        // Стабильный locator, по которому можно заново получить подписанный
        // media URL (срок жизни подписи CDN — несколько минут).
        QString refreshUrl;
        // Стабильный locator progressive-версии (MP3), удобной для сохранения
        // трека в файл. Пусто, если SoundCloud отдаёт только HLS.
        QString downloadUrl;
        QStringList candidates;  // Запасные варианты, если текущий не удалось разрешить
    };

    void resetState();
    void resolveUrl(const QString &url);
    void handleResolveReply(QNetworkReply *reply);
    void fetchTracks(const QJsonArray &tracksArray);
    void fetchTrackBatch(const QStringList &ids);
    void enqueueTrack(const QJsonObject &track, int originalIndex);
    void startStreamResolution();
    void resolveNextStream();
    void finishIfReady();
    void setLoading(bool loading);
    void setActive(bool active);
    void setSearching(bool searching);
    void setSearchError(const QString &message);
    void setLoadingMore(bool loading);
    void setHasMoreResults(bool hasMore);
    void setTotalResults(int total);
    void setSearchLimitReached(bool reached);
    // Запрашивает одну страницу выдачи поиска. firstPage == true заменяет
    // текущие результаты, иначе добавляет их в конец.
    void fetchSearchPage(const QUrl &url, quint64 generation, bool firstPage);
    // Превращает объект трека из ответа поиска в песню с пригодной для
    // плеера ссылкой (без предварительного сетевого разрешения).
    Song songFromSearchTrack(const QJsonObject &track) const;

    PendingTrack trackFromObject(const QJsonObject &track) const;
    static QString pickTranscodingUrl(const QJsonObject &track);
    static QStringList pickTranscodingUrls(const QJsonObject &track);
    // Первый progressive URL с MP3 — предпочтительный источник для загрузки.
    static QString pickProgressiveDownloadUrl(const QJsonObject &track);
    QString withClientId(const QString &url) const;

    QNetworkAccessManager m_network;
    QString m_clientId;
    bool m_loading = false;
    bool m_active = false;
    quint64 m_generation = 0;

    // Состояние поиска по каталогу SoundCloud. Отдельная генерация,
    // чтобы очистка поиска не обрывала загрузку плейлиста и наоборот.
    SongModel m_searchResults;
    SongModel m_playlistModel;
    QVector<Song> m_searchSongs;
    QVector<Song> m_playlistSongs;
    QSet<QString> m_searchSources; // защита от дублей между страницами
    QString m_searchNextUrl;
    quint64 m_searchGeneration = 0;
    bool m_searching = false;
    bool m_searchLoadingMore = false;
    bool m_searchHasMore = false;
    int m_searchTotal = 0;
    bool m_searchLimitReached = false;
    QString m_searchError;

    // Состояние текущей загрузки плейлиста (порядок важен).
    QString m_playlistTitle;
    QVector<PendingTrack> m_orderedTracks;
    QHash<qint64, QJsonObject> m_tracksById; // дозагруженные полные объекты
    QList<qint64> m_pendingTrackIds;
    int m_batchesPending = 0;

    // Разрешение locator URL -> финальный media URL.
    int m_nextResolveIndex = 0;
    int m_activeResolutions = 0;
    int m_resolveFailures = 0;
    bool m_finishing = false;
    QString m_lastResolveError;
};
