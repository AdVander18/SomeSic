#include "songmodel.h"

SongModel::SongModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int SongModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_rows.size();
}

QVariant SongModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};

    // Строка представления -> индекс песни в полном списке.
    const Song &song = m_songs.at(m_rows.at(index.row()));
    switch (role) {
    case TitleRole:
        return song.title;
    case ArtistRole:
        return song.artist;
    case SourceRole:
        return song.source;
    case RefreshSourceRole:
        return song.refreshSource;
    case DownloadSourceRole:
        return song.downloadSource;
    case DownloadKeyRole:
        return song.downloadKey;
    default:
        return {};
    }
}

QHash<int, QByteArray> SongModel::roleNames() const
{
    return {
        { TitleRole, "title" },
        { ArtistRole, "artist" },
        { SourceRole, "source" },
        { RefreshSourceRole, "refreshSource" },
        { DownloadSourceRole, "downloadSource" },
        { DownloadKeyRole, "downloadKey" }
    };
}

void SongModel::rebuildFilter()
{
    m_rows.clear();
    m_rows.reserve(m_songs.size());

    const QString needle = m_searchText.trimmed();
    for (int i = 0; i < m_songs.size(); ++i) {
        if (needle.isEmpty()) {
            m_rows.append(i);
            continue;
        }

        const Song &song = m_songs.at(i);
        if (song.title.contains(needle, Qt::CaseInsensitive)
            || song.artist.contains(needle, Qt::CaseInsensitive)) {
            m_rows.append(i);
        }
    }
}

void SongModel::setSongs(QVector<Song> songs)
{
    beginResetModel();
    m_songs = std::move(songs);
    rebuildFilter();
    endResetModel();
    emit totalCountChanged();
}

void SongModel::appendSongs(const QVector<Song> &songs)
{
    if (songs.isEmpty())
        return;

    if (hasQuery()) {
        // Фильтр активен — проще пересобрать строки целиком.
        beginResetModel();
        m_songs += songs;
        rebuildFilter();
        endResetModel();
        emit totalCountChanged();
        return;
    }

    const int first = m_songs.size();
    beginInsertRows(QModelIndex(), first, first + songs.size() - 1);
    m_songs += songs;
    rebuildFilter();
    endInsertRows();
    emit totalCountChanged();
}

void SongModel::clear()
{
    beginResetModel();
    m_songs.clear();
    m_rows.clear();
    endResetModel();
    emit totalCountChanged();
}

bool SongModel::replaceSource(const QString &oldSource, const Song &song)
{
    if (oldSource.isEmpty() || song.source.isEmpty())
        return false;

    for (int i = 0; i < m_songs.size(); ++i) {
        if (m_songs.at(i).source != oldSource)
            continue;

        // Позиция в полном списке остаётся прежней, поэтому меняется только
        // содержимое строки. Обновляем все строки представления, которые
        // ссылаются на этот индекс (фильтр может показывать одну и ту же
        // песню не более одного раза, но проверка дешёвая).
        m_songs[i] = song;
        for (int row = 0; row < m_rows.size(); ++row) {
            if (m_rows.at(row) != i)
                continue;
            const QModelIndex modelIndex = index(row, 0);
            emit dataChanged(modelIndex, modelIndex,
                             {SourceRole, DownloadSourceRole});
        }
        return true;
    }
    return false;
}

void SongModel::setSearchText(const QString &text)
{
    if (m_searchText == text)
        return;

    m_searchText = text;

    // Фильтр меняет число строк, поэтому представление пересобирается
    // целиком: в списке остаются только подходящие песни.
    beginResetModel();
    rebuildFilter();
    endResetModel();

    emit searchTextChanged();
}