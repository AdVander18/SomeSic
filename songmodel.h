#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QVector>

struct Song
{
    QString title;
    QString artist;
    QString source;
};

class SongModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY searchTextChanged)
    Q_PROPERTY(int matchCount READ matchCount NOTIFY searchTextChanged)
    Q_PROPERTY(bool hasQuery READ hasQuery NOTIFY searchTextChanged)

public:
    enum Role {
        TitleRole = Qt::UserRole + 1,
        ArtistRole,
        SourceRole,
        MatchedRole
    };

    explicit SongModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setSongs(QVector<Song> songs);
    void clear();

    const QVector<Song> &songs() const { return m_songs; }

    QString searchText() const { return m_searchText; }
    void setSearchText(const QString &text);
    int matchCount() const { return m_matchCount; }
    bool hasQuery() const { return !m_searchText.trimmed().isEmpty(); }

signals:
    void searchTextChanged();

private:
    void recomputeMatches();

    QVector<Song> m_songs;
    QVector<bool> m_matched;
    QString m_searchText;
    int m_matchCount = 0;
};