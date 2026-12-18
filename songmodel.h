#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QVector>

struct Song
{
    QString title;
    QString artist;
    QString source;
    // Для SoundCloud: стабильный locator транскодинга (/media/... или
    // /tracks/{id}/stream). Подписанные ссылки CDN живут всего несколько
    // минут, поэтому свежий адрес запрашивается по этому locator прямо
    // перед воспроизведением. Для локальных файлов пусто.
    QString refreshSource;
    // Для SoundCloud: стабильный locator progressive-версии (MP3), если
    // сервис её предлагает. Используется кнопкой загрузки, чтобы сохранить
    // трек обычным MP3-файлом, а не HLS-потоком. Для локальных файлов пусто.
    QString downloadSource;
    // Стабильный ключ трека для отметки «уже скачано» (у SoundCloud —
    // «soundcloud:<id>», не зависит от подписанных ссылок CDN). Пусто
    // у локальных файлов: там ключом остаётся путь в source.
    QString downloadKey;
};

class SongModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY searchTextChanged)
    Q_PROPERTY(int matchCount READ matchCount NOTIFY searchTextChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY totalCountChanged)
    Q_PROPERTY(bool hasQuery READ hasQuery NOTIFY searchTextChanged)

public:
    enum Role {
        TitleRole = Qt::UserRole + 1,
        ArtistRole,
        SourceRole,
        RefreshSourceRole,
        DownloadSourceRole,
        DownloadKeyRole
    };

    explicit SongModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setSongs(QVector<Song> songs);
    // Добавляет песни в конец (без сброса позиции списка). Используется
    // для догрузки следующей страницы результатов поиска.
    void appendSongs(const QVector<Song> &songs);
    void clear();
    // Заменяет песню с указанным сохранённым адресом (например, когда
    // удалённый каталог выдал свежую подписанную ссылку для того же трека).
    // Возвращает false, если такой песни нет.
    bool replaceSource(const QString &oldSource, const Song &song);

    const QVector<Song> &songs() const { return m_songs; }

    QString searchText() const { return m_searchText; }
    void setSearchText(const QString &text);
    // Число песен, прошедших текущий фильтр (0, если запрос пуст).
    int matchCount() const { return hasQuery() ? int(m_rows.size()) : 0; }
    // Полное число песен в библиотеке, без учёта фильтра.
    int totalCount() const { return int(m_songs.size()); }
    bool hasQuery() const { return !m_searchText.trimmed().isEmpty(); }

signals:
    void searchTextChanged();
    void totalCountChanged();

private:
    // Пересобирает m_rows: индексы песен, в названии или исполнителе
    // которых есть введённый текст (без учёта регистра).
    void rebuildFilter();

    QVector<Song> m_songs;
    // Индексы m_songs, попадающих в текущее представление. Позволяет
    // фильтровать список, не теряя исходный порядок и данные песен.
    QVector<int> m_rows;
    QString m_searchText;
};