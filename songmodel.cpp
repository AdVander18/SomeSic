#include "songmodel.h"

SongModel::SongModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int SongModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_songs.size();
}

QVariant SongModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_songs.size())
        return {};

    const Song &song = m_songs.at(index.row());
    switch (role) {
    case TitleRole:
        return song.title;
    case ArtistRole:
        return song.artist;
    case SourceRole:
        return song.source;
    case MatchedRole:
        return index.row() < m_matched.size() ? m_matched.at(index.row()) : false;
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
        { MatchedRole, "matched" }
    };
}

void SongModel::recomputeMatches()
{
    m_matched.resize(m_songs.size());
    m_matchCount = 0;

    const QString needle = m_searchText.trimmed();
    if (needle.isEmpty()) {
        m_matched.fill(false);
        return;
    }

    for (int i = 0; i < m_songs.size(); ++i) {
        const Song &s = m_songs.at(i);
        const bool match = s.title.contains(needle, Qt::CaseInsensitive)
                           || s.artist.contains(needle, Qt::CaseInsensitive);
        m_matched[i] = match;
        if (match)
            ++m_matchCount;
    }
}

void SongModel::setSongs(QVector<Song> songs)
{
    beginResetModel();
    m_songs = std::move(songs);
    recomputeMatches();
    endResetModel();
}

void SongModel::clear()
{
    beginResetModel();
    m_songs.clear();
    m_matched.clear();
    m_matchCount = 0;
    endResetModel();
}

void SongModel::setSearchText(const QString &text)
{
    if (m_searchText == text)
        return;

    m_searchText = text;
    recomputeMatches();
    emit searchTextChanged();

    // Обновляем только роль MatchedRole, не трогая остальные данные.
    if (!m_songs.isEmpty())
        emit dataChanged(index(0), index(m_songs.size() - 1), { MatchedRole });
}