#include "playlistmanager.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QUuid>

namespace {
constexpr int kSchemaVersion = 1;
}

PlaylistListModel::PlaylistListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int PlaylistListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid() || !m_playlists)
        return 0;
    return m_playlists->size();
}

QVariant PlaylistListModel::data(const QModelIndex &index, int role) const
{
    if (!m_playlists || !index.isValid() || index.row() < 0 || index.row() >= m_playlists->size())
        return {};

    const Playlist &p = m_playlists->at(index.row());
    switch (role) {
    case IdRole:
        return p.id;
    case NameRole:
        return p.name;
    case CountRole:
        return p.items.size();
    case CreatedAtRole:
        return p.createdAt;
    case UpdatedAtRole:
        return p.updatedAt;
    case PreviewRole: {
        QStringList names;
        const int limit = qMin(3, p.items.size());
        for (int i = 0; i < limit; ++i)
            names.append(p.items.at(i).song.title);
        return names.join(QStringLiteral(", "));
    }
    default:
        return {};
    }
}

QHash<int, QByteArray> PlaylistListModel::roleNames() const
{
    return {
        {IdRole, "playlistId"},
        {NameRole, "name"},
        {CountRole, "trackCount"},
        {CreatedAtRole, "createdAt"},
        {UpdatedAtRole, "updatedAt"},
        {PreviewRole, "preview"}
    };
}

void PlaylistListModel::setPlaylists(const QVector<Playlist> *playlists)
{
    beginResetModel();
    m_playlists = playlists;
    endResetModel();
    emit countChanged();
}

void PlaylistListModel::refresh()
{
    beginResetModel();
    endResetModel();
    emit countChanged();
}

void PlaylistListModel::notifyPlaylistChanged(int index)
{
    if (!m_playlists || index < 0 || index >= m_playlists->size())
        return;
    const QModelIndex modelIndex = createIndex(index, 0);
    emit dataChanged(modelIndex, modelIndex, {NameRole, CountRole, UpdatedAtRole, PreviewRole});
}

PlaylistManager::PlaylistManager(QObject *parent)
    : QObject(parent)
{
    m_model.setPlaylists(&m_playlists);
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(800);
    connect(&m_saveTimer, &QTimer::timeout, this, [this]() {
        if (m_dirty)
            saveNow();
    });
    load();
}

QString PlaylistManager::currentPlaylistName() const
{
    const int idx = indexOfPlaylist(m_currentPlaylistId);
    return idx >= 0 ? m_playlists.at(idx).name : QString();
}

int PlaylistManager::currentTrackCount() const
{
    const int idx = indexOfPlaylist(m_currentPlaylistId);
    return idx >= 0 ? m_playlists.at(idx).items.size() : 0;
}

QString PlaylistManager::storageFilePath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/playlists.json");
}

QString PlaylistManager::makeId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString PlaylistManager::makeTrackKey(const QString &downloadKey, const QString &source,
                                      const QString &title, const QString &artist)
{
    const QString dk = downloadKey.trimmed();
    if (!dk.isEmpty())
        return QStringLiteral("dk:") + dk;
    const QString src = source.trimmed();
    if (!src.isEmpty())
        return QStringLiteral("src:") + src;
    // Fallback: stable-ish hash from metadata.
    const QString base = title.trimmed().toLower() + QLatin1Char('|')
                         + artist.trimmed().toLower() + QLatin1Char('|') + src.toLower();
    return QStringLiteral("h:") + QString::number(qHash(base), 16);
}

QString PlaylistManager::detectOrigin(const QString &source, const QString &downloadKey,
                                      const QString &explicitOrigin)
{
    const QString eo = explicitOrigin.trimmed().toLower();
    if (!eo.isEmpty())
        return eo;
    const QString dk = downloadKey.trimmed().toLower();
    if (dk.startsWith(QStringLiteral("soundcloud:")))
        return QStringLiteral("soundcloud");
    if (dk.startsWith(QStringLiteral("vk:")))
        return QStringLiteral("vk");
    if (dk.startsWith(QStringLiteral("spotify:")))
        return QStringLiteral("spotify");
    const QString s = source.trimmed().toLower();
    if (s.startsWith(QStringLiteral("file:")) || s.startsWith(QStringLiteral("qrc:"))
        || s.startsWith(QStringLiteral("content:")) || s.startsWith(QStringLiteral("/"))
        || (s.size() > 2 && s.at(1) == QLatin1Char(':')))
        return QStringLiteral("local");
    if (s.contains(QStringLiteral("soundcloud")))
        return QStringLiteral("soundcloud");
    if (s.contains(QStringLiteral("vk.com")) || s.contains(QStringLiteral("vkuseraudio"))
        || s.contains(QStringLiteral("vk-cdn")))
        return QStringLiteral("vk");
    if (s.contains(QStringLiteral("spotify")))
        return QStringLiteral("spotify");
    return QStringLiteral("unknown");
}

int PlaylistManager::indexOfPlaylist(const QString &id) const
{
    for (int i = 0; i < m_playlists.size(); ++i) {
        if (m_playlists.at(i).id == id)
            return i;
    }
    return -1;
}

void PlaylistManager::load()
{
    const QString path = storageFilePath();
    QFile file(path);
    if (!file.exists())
        return;
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return;
    const QJsonObject root = doc.object();
    const QJsonArray arr = root.value(QStringLiteral("playlists")).toArray();

    QVector<Playlist> loaded;
    loaded.reserve(arr.size());
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        Playlist p;
        p.id = o.value(QStringLiteral("id")).toString();
        p.name = o.value(QStringLiteral("name")).toString();
        p.createdAt = static_cast<qint64>(o.value(QStringLiteral("createdAt")).toDouble());
        p.updatedAt = static_cast<qint64>(o.value(QStringLiteral("updatedAt")).toDouble());
        if (p.id.isEmpty())
            p.id = makeId();
        if (p.name.isEmpty())
            p.name = QStringLiteral("Playlist");
        const QJsonArray items = o.value(QStringLiteral("items")).toArray();
        p.items.reserve(items.size());
        for (const QJsonValue &iv : items) {
            const QJsonObject io = iv.toObject();
            PlaylistItem item;
            item.key = io.value(QStringLiteral("key")).toString();
            item.origin = io.value(QStringLiteral("origin")).toString();
            const QJsonObject s = io.value(QStringLiteral("snapshot")).toObject();
            item.song.title = s.value(QStringLiteral("title")).toString();
            item.song.artist = s.value(QStringLiteral("artist")).toString();
            item.song.source = s.value(QStringLiteral("source")).toString();
            item.song.refreshSource = s.value(QStringLiteral("refreshSource")).toString();
            item.song.downloadSource = s.value(QStringLiteral("downloadSource")).toString();
            item.song.downloadKey = s.value(QStringLiteral("downloadKey")).toString();
            if (item.key.isEmpty())
                item.key = makeTrackKey(item.song.downloadKey, item.song.source, item.song.title, item.song.artist);
            if (item.origin.isEmpty())
                item.origin = detectOrigin(item.song.source, item.song.downloadKey, QString());
            // Skip completely empty entries.
            if (item.song.source.isEmpty() && item.song.title.isEmpty())
                continue;
            p.items.append(item);
        }
        loaded.append(p);
    }

    m_playlists = loaded;
    m_model.refresh();
}

void PlaylistManager::scheduleSave()
{
    m_dirty = true;
    if (!m_saveTimer.isActive())
        m_saveTimer.start();
}

void PlaylistManager::saveNow()
{
    const QString path = storageFilePath();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;

    QJsonArray arr;
    for (const Playlist &p : m_playlists) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), p.id);
        o.insert(QStringLiteral("name"), p.name);
        o.insert(QStringLiteral("createdAt"), static_cast<double>(p.createdAt));
        o.insert(QStringLiteral("updatedAt"), static_cast<double>(p.updatedAt));
        QJsonArray items;
        for (const PlaylistItem &it : p.items) {
            QJsonObject io;
            io.insert(QStringLiteral("key"), it.key);
            io.insert(QStringLiteral("origin"), it.origin);
            QJsonObject s;
            s.insert(QStringLiteral("title"), it.song.title);
            s.insert(QStringLiteral("artist"), it.song.artist);
            s.insert(QStringLiteral("source"), it.song.source);
            s.insert(QStringLiteral("refreshSource"), it.song.refreshSource);
            s.insert(QStringLiteral("downloadSource"), it.song.downloadSource);
            s.insert(QStringLiteral("downloadKey"), it.song.downloadKey);
            io.insert(QStringLiteral("snapshot"), s);
            items.append(io);
        }
        o.insert(QStringLiteral("items"), items);
        arr.append(o);
    }

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), kSchemaVersion);
    root.insert(QStringLiteral("playlists"), arr);

    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (file.commit())
        m_dirty = false;
}

QString PlaylistManager::createPlaylist(const QString &name)
{
    Playlist p;
    p.id = makeId();
    p.name = name.trimmed().isEmpty() ? tr("Новый плейлист") : name.trimmed();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    p.createdAt = now;
    p.updatedAt = now;

    const int row = m_playlists.size();
    m_model.beginInsertRows(QModelIndex(), row, row);
    m_playlists.append(p);
    m_model.endInsertRows();
    emit m_model.countChanged();
    emit playlistsChanged();
    scheduleSave();
    return p.id;
}

void PlaylistManager::renamePlaylist(const QString &id, const QString &name)
{
    const int idx = indexOfPlaylist(id);
    if (idx < 0)
        return;
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || m_playlists[idx].name == trimmed)
        return;
    m_playlists[idx].name = trimmed;
    m_playlists[idx].updatedAt = QDateTime::currentMSecsSinceEpoch();
    m_model.notifyPlaylistChanged(idx);
    if (m_currentPlaylistId == id)
        emit currentPlaylistChanged();
    emit playlistsChanged();
    scheduleSave();
}

void PlaylistManager::removePlaylist(const QString &id)
{
    const int idx = indexOfPlaylist(id);
    if (idx < 0)
        return;
    m_model.beginRemoveRows(QModelIndex(), idx, idx);
    m_playlists.removeAt(idx);
    m_model.endRemoveRows();
    emit m_model.countChanged();
    emit playlistsChanged();

    if (m_currentPlaylistId == id) {
        m_currentPlaylistId.clear();
        m_tracks.clear();
        emit currentPlaylistChanged();
    }
    scheduleSave();
}

bool PlaylistManager::containsTrack(const QString &playlistId,
                                    const QString &source,
                                    const QString &downloadKey) const
{
    const int idx = indexOfPlaylist(playlistId);
    if (idx < 0)
        return false;
    const QString key = makeTrackKey(downloadKey, source, QString(), QString());
    const Playlist &p = m_playlists.at(idx);
    for (const PlaylistItem &it : p.items) {
        if (it.key == key)
            return true;
    }
    return false;
}

Song PlaylistManager::songFromMap(const QVariantMap &track)
{
    Song s;
    s.title = track.value(QStringLiteral("title")).toString();
    s.artist = track.value(QStringLiteral("artist")).toString();
    s.source = track.value(QStringLiteral("source")).toString();
    s.refreshSource = track.value(QStringLiteral("refreshSource")).toString();
    s.downloadSource = track.value(QStringLiteral("downloadSource")).toString();
    s.downloadKey = track.value(QStringLiteral("downloadKey")).toString();
    return s;
}

QVariantMap PlaylistManager::songToMap(const Song &song)
{
    return {
        {QStringLiteral("title"), song.title},
        {QStringLiteral("artist"), song.artist},
        {QStringLiteral("source"), song.source},
        {QStringLiteral("refreshSource"), song.refreshSource},
        {QStringLiteral("downloadSource"), song.downloadSource},
        {QStringLiteral("downloadKey"), song.downloadKey}
    };
}

bool PlaylistManager::addTrack(const QString &playlistId,
                               const QString &title,
                               const QString &artist,
                               const QString &source,
                               const QString &refreshSource,
                               const QString &downloadSource,
                               const QString &downloadKey,
                               const QString &origin)
{
    const int idx = indexOfPlaylist(playlistId);
    if (idx < 0)
        return false;
    Song song;
    song.title = title;
    song.artist = artist;
    song.source = source;
    song.refreshSource = refreshSource;
    song.downloadSource = downloadSource;
    song.downloadKey = downloadKey;
    if (song.source.isEmpty() && song.title.isEmpty())
        return false;

    const QString key = makeTrackKey(song.downloadKey, song.source, song.title, song.artist);
    Playlist &p = m_playlists[idx];
    for (const PlaylistItem &it : p.items) {
        if (it.key == key) {
            emit statusMessage(tr("Трек уже есть в плейлисте"));
            return false;
        }
    }

    PlaylistItem item;
    item.key = key;
    item.song = song;
    item.origin = detectOrigin(song.source, song.downloadKey, origin);
    p.items.append(item);
    p.updatedAt = QDateTime::currentMSecsSinceEpoch();

    m_model.notifyPlaylistChanged(idx);
    if (m_currentPlaylistId == playlistId) {
        m_tracks.appendSongs({song});
        emit currentPlaylistChanged();
    }
    emit playlistContentChanged(playlistId);
    emit playlistsChanged();
    scheduleSave();
    return true;
}

bool PlaylistManager::addTrackMap(const QString &playlistId, const QVariantMap &track)
{
    const Song s = songFromMap(track);
    return addTrack(playlistId, s.title, s.artist, s.source, s.refreshSource, s.downloadSource,
                    s.downloadKey, track.value(QStringLiteral("origin")).toString());
}

void PlaylistManager::removeTrack(const QString &playlistId, int index)
{
    const int pidx = indexOfPlaylist(playlistId);
    if (pidx < 0)
        return;
    Playlist &p = m_playlists[pidx];
    if (index < 0 || index >= p.items.size())
        return;
    p.items.removeAt(index);
    p.updatedAt = QDateTime::currentMSecsSinceEpoch();
    m_model.notifyPlaylistChanged(pidx);

    if (m_currentPlaylistId == playlistId) {
        rebuildCurrentTracks();
        emit currentPlaylistChanged();
    }
    emit playlistContentChanged(playlistId);
    emit playlistsChanged();
    scheduleSave();
}

void PlaylistManager::moveTrack(const QString &playlistId, int from, int to)
{
    const int pidx = indexOfPlaylist(playlistId);
    if (pidx < 0)
        return;
    Playlist &p = m_playlists[pidx];
    if (from < 0 || from >= p.items.size() || to < 0 || to >= p.items.size() || from == to)
        return;
    PlaylistItem item = p.items.takeAt(from);
    p.items.insert(to, item);
    p.updatedAt = QDateTime::currentMSecsSinceEpoch();
    m_model.notifyPlaylistChanged(pidx);

    if (m_currentPlaylistId == playlistId) {
        rebuildCurrentTracks();
        emit currentPlaylistChanged();
    }
    emit playlistContentChanged(playlistId);
    emit playlistsChanged();
    scheduleSave();
}

void PlaylistManager::rebuildCurrentTracks()
{
    const int idx = indexOfPlaylist(m_currentPlaylistId);
    if (idx < 0) {
        m_tracks.clear();
        return;
    }
    QVector<Song> songs;
    const QVector<PlaylistItem> &items = m_playlists.at(idx).items;
    songs.reserve(items.size());
    for (const PlaylistItem &it : items)
        songs.append(it.song);
    m_tracks.setSongs(songs);
}

void PlaylistManager::openPlaylist(const QString &id)
{
    if (indexOfPlaylist(id) < 0) {
        m_currentPlaylistId.clear();
        m_tracks.clear();
        emit currentPlaylistChanged();
        return;
    }
    m_currentPlaylistId = id;
    rebuildCurrentTracks();
    emit currentPlaylistChanged();
}

void PlaylistManager::closePlaylist()
{
    if (m_currentPlaylistId.isEmpty())
        return;
    m_currentPlaylistId.clear();
    m_tracks.clear();
    emit currentPlaylistChanged();
}

void PlaylistManager::play(const QString &playlistId, int index)
{
    const int pidx = indexOfPlaylist(playlistId);
    if (pidx < 0)
        return;
    const QVector<PlaylistItem> &items = m_playlists.at(pidx).items;
    if (items.isEmpty())
        return;
    QVector<Song> songs;
    songs.reserve(items.size());
    for (const PlaylistItem &it : items)
        songs.append(it.song);
    int playIndex = index;
    if (playIndex < 0 || playIndex >= songs.size())
        playIndex = 0;
    emit playbackRequested(songs, playIndex);
}

void PlaylistManager::playCurrent(int index)
{
    play(m_currentPlaylistId, index);
}

QVariantList PlaylistManager::playlistNames() const
{
    QVariantList list;
    list.reserve(m_playlists.size());
    for (const Playlist &p : m_playlists) {
        QVariantMap m;
        m.insert(QStringLiteral("playlistId"), p.id);
        m.insert(QStringLiteral("name"), p.name);
        list.append(m);
    }
    return list;
}
