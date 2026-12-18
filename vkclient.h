#pragma once

#include <QNetworkAccessManager>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QUrl>
#include <QVector>
#include "songmodel.h"

class QNetworkReply;

    // Кэш поиска VK: результаты получаются через доступные методы, включая audio.search.
    // Для загрузки большего числа результатов используются дополнительные методы VK.
    // При недоступности web-поиска используется встроенный поиск без авторизации.
class VkClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    // Разрешение использовать access token VK (в том числе для audio.search).
    // Токен можно получить из браузера или ввести вручную в настройках.
    Q_PROPERTY(QString accessToken READ accessToken WRITE setAccessToken NOTIFY accessTokenChanged)
    // Cookies vk.com (p и remixsid). Дополнительно может требоваться web-token.
    // Если web-token задан вручную, cookies и access_token не обязательны.
    // OAuth-авторизация через браузер: возможен капча-барьер (ошибка 3, "Unknown method").
    Q_PROPERTY(QString webCookieP READ webCookieP WRITE setWebCookieP NOTIFY webCookiesChanged)
    Q_PROPERTY(QString webCookieRemixsid READ webCookieRemixsid WRITE setWebCookieRemixsid NOTIFY webCookiesChanged)
    // Ручной ввод web-token: login.vk.ru/?act=web_token. Обычно достаточно cookies p/remixsid.
    // Cookies p/remixsid импортируются из браузера. Если не помогли — авторизуйтесь заново.
    Q_PROPERTY(QString webToken READ webToken WRITE setWebToken NOTIFY webTokenChanged)
    // Результаты поиска VK, доступные из QML как searchResults.
    Q_PROPERTY(SongModel *searchResults READ searchResults CONSTANT)
    Q_PROPERTY(bool searching READ searching NOTIFY searchingChanged)
    Q_PROPERTY(QString searchError READ searchError NOTIFY searchErrorChanged)
    // Достигнут ли предел числа результатов, выдаваемых VK.
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY loadingMoreChanged)
    Q_PROPERTY(bool hasMoreResults READ hasMoreResults NOTIFY hasMoreResultsChanged)
    // Общее число найденных треков VK (0 — неизвестно).
    Q_PROPERTY(int totalResults READ totalResults NOTIFY totalResultsChanged)
    // VK не всегда возвращает прямой URL аудио, поэтому часть треков недоступна.
    // В отличие от VK, SoundCloud не требует авторизации для поиска.
    Q_PROPERTY(bool searchLimitReached READ searchLimitReached CONSTANT)
    Q_PROPERTY(int searchResultLimit READ searchResultLimit CONSTANT)
    // Вход через браузер поддерживается не везде (на Android — через WebView).
    Q_PROPERTY(bool loginSupported READ loginSupported CONSTANT)
    Q_PROPERTY(bool loginInProgress READ loginInProgress NOTIFY loginInProgressChanged)

public:
    explicit VkClient(QObject *parent = nullptr);
    ~VkClient() override;

    bool active() const { return m_active; }
    QString accessToken() const { return m_accessToken; }
    QString webCookieP() const { return m_webCookieP; }
    QString webCookieRemixsid() const { return m_webCookieRemixsid; }
    QString webToken() const { return m_webToken; }
    SongModel *searchResults() { return &m_searchResults; }
    bool searching() const { return m_searching; }
    QString searchError() const { return m_searchError; }
    bool loadingMore() const { return m_searchLoadingMore; }
    bool hasMoreResults() const { return m_searchHasMore; }
    int totalResults() const { return m_searchTotal; }
    bool searchLimitReached() const { return false; }
    static int searchResultLimit();
    bool loginSupported() const;
    bool loginInProgress() const { return m_loginInProgress; }

    Q_INVOKABLE void setAccessToken(const QString &accessToken);
    Q_INVOKABLE void setWebCookieP(const QString &value);
    Q_INVOKABLE void setWebCookieRemixsid(const QString &value);
    Q_INVOKABLE void setWebToken(const QString &value);
    // Импорт токена из браузера (Firefox/Zen и другие Gecko-браузеры).
    // VK больше не открывает popup: токен берётся из localStorage страницы vk.ru.
    // Откройте vk.ru, войдите в аккаунт и разрешите доступ к cookies.
    Q_INVOKABLE bool importBrowserToken();
    // Вход через браузер: страница vk.ru в WebView (Android) или во внешнем браузере.
    // После входа токен считывается из localStorage.
    // Если токен получить не удалось, используются cookies.
    Q_INVOKABLE void loginInBrowser();
    // При отключении поиска сбрасывается кэш и состояние (включая VK-токены).
    Q_INVOKABLE void deactivate();
    // Поиск треков VK по строке запроса.
    Q_INVOKABLE void search(const QString &query);
    // Очистка результатов поиска и состояния загрузки.
    Q_INVOKABLE void clearSearch();
    // Загрузка следующей страницы результатов VK.
    Q_INVOKABLE void loadMoreSearchResults();
    // Воспроизведение результата поиска по индексу в списке.
    Q_INVOKABLE void playSearchResult(int index);
    // Обновление URL трека для источника (vk или soundcloud) по owner_id/audio_id. VK
    // возвращает временную ссылку; при истечении она обновляется автоматически.
    // После обновления трек продолжает играть с текущей позиции.
    // При ошибке обновления создаётся запрос searchPlaybackRequested.
    Q_INVOKABLE void refreshTrackUrl(const QString &source);

#ifdef Q_OS_ANDROID
    // Результат входа из Java (VkLoginActivity после авторизации).
    void handleAndroidLoginResult(const QString &token);
#endif

signals:
    void activeChanged(bool active);
    void accessTokenChanged();
    void webCookiesChanged();
    void webTokenChanged();
    void searchingChanged();
    void searchErrorChanged();
    void loadingMoreChanged();
    void hasMoreResultsChanged();
    void totalResultsChanged();
    void loginInProgressChanged();
    // Сигнал воспроизведения результата поиска: songs и index в списке.
    // При переходе next/prev индекс пересчитывается.
    void searchPlaybackRequested(const QVector<Song> &songs, int index);

private:
    bool hasWebCookies() const;
    bool webTokenValid() const;
    int indexOfSearchSource(const QString &source) const;
    QString audiosKeyForSource(const QString &source) const;
    void requestTrackUrl(const QString &source, bool retriedAfterAuth);
    void handleTrackUrlReply(QNetworkReply *reply, const QString &source,
                             bool retriedAfterAuth);
    void fetchSearchPage(quint64 generation, bool firstPage);
    void requestWebToken(quint64 generation, bool firstPage, bool comFallback);
    void handleWebTokenReply(QNetworkReply *reply, quint64 generation,
                             bool firstPage, bool comFallback);
    void sendSearchRequest(quint64 generation, bool firstPage);
    void handleSearchReply(QNetworkReply *reply, quint64 generation, bool firstPage);
    void setActive(bool active);
    void setSearching(bool searching);
    void setSearchError(const QString &message);
    void setLoadingMore(bool loading);
    void setHasMoreResults(bool hasMore);
    void setTotalResults(int total);
    void setLoginInProgress(bool value);

    QNetworkAccessManager m_network;
    QString m_accessToken;
    QString m_webCookieP;
    QString m_webCookieRemixsid;
    QString m_webToken;
    qint64 m_webTokenExpiresAt = 0; // unix-время истечения web-token
    qint64 m_lastBrowserTokenAttempt = 0; // время последней попытки импорта токена из браузера

    SongModel m_searchResults;
    QVector<Song> m_searchSongs;
    QSet<QString> m_searchKeys; // набор уникальных ключей для результатов поиска
    QString m_searchQuery;
    int m_searchOffset = 0;
    quint64 m_searchGeneration = 0;
    bool m_searching = false;
    bool m_searchLoadingMore = false;
    bool m_searchHasMore = false;
    int m_searchTotal = 0;
    QString m_searchError;
    bool m_active = false;
    bool m_loginInProgress = false;
    // при ошибке авторизации состояние сохраняется, чтобы не повторять запросы
    // повтор запроса после появления токена; при неудаче запрос больше не повторяется
    // не запрашивать повтор, если токен уже был использован
    QString m_pendingFailureSource;
    // флаг повторной попытки авторизации для searchPlaybackRequested
    // не повторять попытку, если нет доступного токена
    bool m_searchAuthRetried = false;
    // URL трека кэшируется по источнику и идентификатору owner_id/audio_id
    // ключ — "<owner>_<audio>", значение — время обновления ссылки
    QHash<QString, qint64> m_trackUrlRefreshedAt;
};
