#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QSaveFile>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "songmodel.h"

struct PlaylistItem
{
    QString key;
    Song song;
    QString origin; // local/soundcloud/vk/spotify/unknown
};

struct Playlist
{
    QString id;
    QString name;
    qint64 createdAt = 0;
    qint64 updatedAt = 0;
    QVector<PlaylistItem> items;
};

class PlaylistListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        NameRole,
        CountRole,
        CreatedAtRole,
        UpdatedAtRole,
        PreviewRole
    };

    explicit PlaylistListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setPlaylists(const QVector<Playlist> *playlists);
    void refresh();
    void notifyPlaylistChanged(int index);

    // PlaylistManager mutates the backing vector between begin/end.
    void beginInsert(int row) { beginInsertRows(QModelIndex(), row, row); }
    void endInsert() { endInsertRows(); emit countChanged(); }
    void beginRemove(int row) { beginRemoveRows(QModelIndex(), row, row); }
    void endRemove() { endRemoveRows(); emit countChanged(); }

signals:
    void countChanged();

private:
    const QVector<Playlist> *m_playlists = nullptr; // owned by PlaylistManager
};

class PlaylistManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(PlaylistListModel *model READ model CONSTANT)
    Q_PROPERTY(SongModel *tracks READ tracks CONSTANT)
    Q_PROPERTY(QString currentPlaylistId READ currentPlaylistId NOTIFY currentPlaylistChanged)
    Q_PROPERTY(QString currentPlaylistName READ currentPlaylistName NOTIFY currentPlaylistChanged)
    Q_PROPERTY(int currentTrackCount READ currentTrackCount NOTIFY currentPlaylistChanged)

public:
    explicit PlaylistManager(QObject *parent = nullptr);

    PlaylistListModel *model() { return &m_model; }
    SongModel *tracks() { return &m_tracks; }
    QString currentPlaylistId() const { return m_currentPlaylistId; }
    QString currentPlaylistName() const;
    int currentTrackCount() const;

    Q_INVOKABLE QString createPlaylist(const QString &name);
    Q_INVOKABLE void renamePlaylist(const QString &id, const QString &name);
    Q_INVOKABLE void removePlaylist(const QString &id);
    Q_INVOKABLE bool addTrack(const QString &playlistId,
                              const QString &title,
                              const QString &artist,
                              const QString &source,
                              const QString &refreshSource = QString(),
                              const QString &downloadSource = QString(),
                              const QString &downloadKey = QString(),
                              const QString &origin = QString());
    Q_INVOKABLE bool addTrackMap(const QString &playlistId, const QVariantMap &track);
    Q_INVOKABLE void removeTrack(const QString &playlistId, int index);
    Q_INVOKABLE void moveTrack(const QString &playlistId, int from, int to);
    Q_INVOKABLE void openPlaylist(const QString &id);
    Q_INVOKABLE void closePlaylist();
    Q_INVOKABLE void play(const QString &playlistId, int index = 0);
    Q_INVOKABLE void playCurrent(int index = 0);
    Q_INVOKABLE QVariantList playlistNames() const;
    Q_INVOKABLE bool containsTrack(const QString &playlistId,
                                   const QString &source,
                                   const QString &downloadKey = QString()) const;

signals:
    void currentPlaylistChanged();
    void playlistsChanged();
    void playlistContentChanged(const QString &playlistId);
    void playbackRequested(const QVector<Song> &songs, int index);
    void statusMessage(const QString &message);

private:
    void load();
    void scheduleSave();
    void saveNow();
    static QString storageFilePath();
    static QString makeId();
    static QString makeTrackKey(const QString &downloadKey, const QString &source,
                                const QString &title, const QString &artist);
    static QString detectOrigin(const QString &source, const QString &downloadKey,
                                const QString &explicitOrigin);
    int indexOfPlaylist(const QString &id) const;
    void rebuildCurrentTracks();
    static Song songFromMap(const QVariantMap &track);
    static QVariantMap songToMap(const Song &song);

    QVector<Playlist> m_playlists;
    PlaylistListModel m_model;
    SongModel m_tracks;
    QString m_currentPlaylistId;
    QTimer m_saveTimer;
    bool m_dirty = false;
};
