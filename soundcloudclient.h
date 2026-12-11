#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QNetworkAccessManager>
#include <QStringList>
#include <QVector>
#include "songmodel.h"

class QNetworkReply;

class SoundCloudClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QString clientId READ clientId WRITE setClientId NOTIFY clientIdChanged)

public:
    explicit SoundCloudClient(QObject *parent = nullptr);

    bool loading() const { return m_loading; }
    bool active() const { return m_active; }
    QString clientId() const { return m_clientId; }

    Q_INVOKABLE void loadPlaylist(const QString &url);
    // Возврат к локальной библиотеке (выключает режим SoundCloud-плейлиста).
    Q_INVOKABLE void deactivate();
    Q_INVOKABLE void setClientId(const QString &clientId);

signals:
    void playlistReady(const QVector<Song> &songs);
    void errorOccurred(const QString &message);
    void loadingChanged(bool loading);
    void activeChanged(bool active);
    void clientIdChanged();

private:
    struct PendingTrack {
        qint64 id = 0;
        QString title;
        QString artist;
        QString trackAuthorization;
        QString locatorUrl;      // Текущий URL (транскодинг/stream/media)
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

    PendingTrack trackFromObject(const QJsonObject &track) const;
    static QString pickTranscodingUrl(const QJsonObject &track);
    static QStringList pickTranscodingUrls(const QJsonObject &track);
    QString withClientId(const QString &url) const;

    QNetworkAccessManager m_network;
    QString m_clientId;
    bool m_loading = false;
    bool m_active = false;
    quint64 m_generation = 0;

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