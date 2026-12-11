#include "listeningstats.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <limits>

namespace {

constexpr int kStorageVersion = 1;
// Небольшая задержка перед записью: несколько изменений подряд
// (например, переключение трека) сохраняются одной операцией.
constexpr int kSaveDelayMs = 10000;

QString normalizedArtist(const QString &artist, const QString &fallback)
{
    const QString trimmed = artist.trimmed();
    return trimmed.isEmpty() ? fallback : trimmed;
}

QString normalizedTitle(const QString &title, const QString &fallback)
{
    const QString trimmed = title.trimmed();
    return trimmed.isEmpty() ? fallback : trimmed;
}

} // namespace

ListeningStats::ListeningStats(QObject *parent)
    : QObject(parent)
{
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(kSaveDelayMs);
    connect(&m_saveTimer, &QTimer::timeout, this, &ListeningStats::saveNow);

    // При уходе приложения в фон (Android) таймеры могут быть остановлены
    // системой, поэтому сохраняемся принудительно.
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state != Qt::ApplicationActive)
                        saveNow();
                });
    }

    load();

    // На первом запуске фиксируем дату установки, даже если ещё ничего
    // не прослушано: от неё зависит список доступных годов.
    if (m_dirty)
        saveNow();
}

ListeningStats::~ListeningStats()
{
    saveNow();
}

QString ListeningStats::storageFilePath()
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return {};
    return dir + QStringLiteral("/listening_stats.json");
}

void ListeningStats::load()
{
    m_years.clear();
    m_installDate = {};

    const QString path = storageFilePath();
    if (!path.isEmpty()) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
            if (document.isObject()) {
                const QJsonObject root = document.object();
                if (root.value(QStringLiteral("version")).toInt() == kStorageVersion) {
                    m_installDate = QDate::fromString(
                        root.value(QStringLiteral("installDate")).toString(),
                        Qt::ISODate);

                    const QJsonObject years =
                        root.value(QStringLiteral("years")).toObject();
                    for (auto yearIt = years.begin(); yearIt != years.end();
                         ++yearIt) {
                        bool ok = false;
                        const int year = yearIt.key().toInt(&ok);
                        if (!ok || year < 1970 || year > 9999)
                            continue;

                        const QJsonObject songsObject = yearIt.value().toObject();
                        QHash<QString, SongStat> songs;
                        songs.reserve(songsObject.size());
                        for (auto songIt = songsObject.begin();
                             songIt != songsObject.end(); ++songIt) {
                            const QString source = songIt.key();
                            if (source.isEmpty())
                                continue;

                            const QJsonObject object = songIt.value().toObject();
                            SongStat stat;
                            stat.title = object.value(QStringLiteral("title")).toString();
                            stat.artist = object.value(QStringLiteral("artist")).toString();
                            stat.plays = qMax<qint64>(
                                0, qint64(object.value(QStringLiteral("plays")).toDouble(0)));
                            stat.milliseconds = qMax<qint64>(
                                0, qint64(object.value(QStringLiteral("milliseconds")).toDouble(0)));

                            if (stat.plays == 0 && stat.milliseconds == 0)
                                continue;
                            songs.insert(source, stat);
                        }

                        if (!songs.isEmpty())
                            m_years.insert(year, songs);
                    }
                }
            }
        }
    }

    if (!m_installDate.isValid()) {
        // Совместимость со старыми данными: если статистика уже есть,
        // разрешаем выбор начиная с самого раннего года с данными.
        int earliestYear = std::numeric_limits<int>::max();
        for (auto it = m_years.constBegin(); it != m_years.constEnd(); ++it)
            earliestYear = std::min(earliestYear, it.key());

        const int currentYear = QDate::currentDate().year();
        if (earliestYear != std::numeric_limits<int>::max() && earliestYear <= currentYear)
            m_installDate = QDate(earliestYear, 1, 1);
        else
            m_installDate = QDate::currentDate();

        m_dirty = true;
        emit installYearChanged();
    }
}

void ListeningStats::recordPlay(const QString &source, const QString &title,
                                const QString &artist)
{
    if (source.isEmpty())
        return;

    const int year = QDate::currentDate().year();
    SongStat &stat = m_years[year][source];
    ++stat.plays;

    if (!title.trimmed().isEmpty())
        stat.title = title.trimmed();
    if (!artist.trimmed().isEmpty())
        stat.artist = artist.trimmed();

    markDirty();
}

void ListeningStats::addListeningTime(const QString &source, qint64 milliseconds)
{
    if (source.isEmpty() || milliseconds <= 0)
        return;

    const int year = QDate::currentDate().year();
    m_years[year][source].milliseconds += milliseconds;
    markDirty();
}

void ListeningStats::markDirty()
{
    m_dirty = true;
    // Не перезапускаем таймер на каждое изменение: иначе при непрерывном
    // воспроизведении запись могла бы откладываться бесконечно.
    if (!m_saveTimer.isActive())
        m_saveTimer.start();
}

void ListeningStats::saveNow()
{
    m_saveTimer.stop();
    if (!m_dirty)
        return;

    const QString path = storageFilePath();
    if (path.isEmpty())
        return;

    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject yearsObject;
    for (auto yearIt = m_years.constBegin(); yearIt != m_years.constEnd();
         ++yearIt) {
        QJsonObject songsObject;
        const auto &songs = yearIt.value();
        for (auto songIt = songs.constBegin(); songIt != songs.constEnd();
             ++songIt) {
            const SongStat &stat = songIt.value();
            QJsonObject object;
            object.insert(QStringLiteral("title"), stat.title);
            object.insert(QStringLiteral("artist"), stat.artist);
            object.insert(QStringLiteral("plays"), double(stat.plays));
            object.insert(QStringLiteral("milliseconds"), double(stat.milliseconds));
            songsObject.insert(songIt.key(), object);
        }
        yearsObject.insert(QString::number(yearIt.key()), songsObject);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kStorageVersion);
    root.insert(QStringLiteral("installDate"), m_installDate.toString(Qt::ISODate));
    root.insert(QStringLiteral("years"), yearsObject);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (file.commit())
        m_dirty = false;
}

QVariantList ListeningStats::availableYears() const
{
    QVariantList result;

    const int currentYear = QDate::currentDate().year();
    int firstYear = m_installDate.isValid() ? m_installDate.year() : currentYear;

    // Если данные есть за более ранний год (например, перенос данных или
    // смена системных часов), такой год тоже должен быть доступен.
    for (auto it = m_years.constBegin(); it != m_years.constEnd(); ++it) {
        if (it.key() <= currentYear)
            firstYear = std::min(firstYear, it.key());
    }

    if (firstYear > currentYear)
        firstYear = currentYear;

    result.reserve(currentYear - firstYear + 1);
    for (int year = currentYear; year >= firstYear; --year)
        result.append(year);
    return result;
}

QVariantMap ListeningStats::yearStatistics(int year) const
{
    QVariantMap result;

    const QString unknownArtist = tr("Неизвестный исполнитель");
    const QString unknownTitle = tr("Неизвестная песня");

    struct ArtistAggregate
    {
        qint64 plays = 0;
        qint64 milliseconds = 0;
    };

    QHash<QString, ArtistAggregate> artists;
    QVector<const SongStat *> orderedSongs;

    qint64 totalPlays = 0;
    qint64 totalMilliseconds = 0;

    QString topSongTitle;
    QString topSongArtist;
    qint64 topSongPlays = 0;
    qint64 topSongMilliseconds = 0;

    const auto yearIt = m_years.constFind(year);
    if (yearIt != m_years.constEnd()) {
        const auto &songs = yearIt.value();
        artists.reserve(songs.size());
        orderedSongs.reserve(songs.size());

        for (auto it = songs.constBegin(); it != songs.constEnd(); ++it) {
            const SongStat &stat = it.value();

            totalPlays += stat.plays;
            totalMilliseconds += stat.milliseconds;

            const QString artist = normalizedArtist(stat.artist, unknownArtist);
            ArtistAggregate &aggregate = artists[artist];
            aggregate.plays += stat.plays;
            aggregate.milliseconds += stat.milliseconds;

            orderedSongs.append(&stat);

            const QString title = normalizedTitle(stat.title, unknownTitle);
            if (topSongTitle.isEmpty() || stat.plays > topSongPlays
                || (stat.plays == topSongPlays
                    && stat.milliseconds > topSongMilliseconds)
                || (stat.plays == topSongPlays
                    && stat.milliseconds == topSongMilliseconds
                    && QString::localeAwareCompare(title, topSongTitle) < 0)) {
                topSongTitle = title;
                topSongArtist = artist;
                topSongPlays = stat.plays;
                topSongMilliseconds = stat.milliseconds;
            }
        }
    }

    QString topArtist;
    qint64 topArtistPlays = 0;
    qint64 topArtistMilliseconds = 0;
    for (auto it = artists.constBegin(); it != artists.constEnd(); ++it) {
        const ArtistAggregate &aggregate = it.value();
        if (topArtist.isEmpty() || aggregate.plays > topArtistPlays
            || (aggregate.plays == topArtistPlays
                && aggregate.milliseconds > topArtistMilliseconds)
            || (aggregate.plays == topArtistPlays
                && aggregate.milliseconds == topArtistMilliseconds
                && QString::localeAwareCompare(it.key(), topArtist) < 0)) {
            topArtist = it.key();
            topArtistPlays = aggregate.plays;
            topArtistMilliseconds = aggregate.milliseconds;
        }
    }

    // Для «любимых» значений без прослушиваний лучше показать пустоту,
    // чем название случайной песни с нулём.
    if (topSongPlays == 0) {
        topSongTitle.clear();
        topSongArtist.clear();
        topSongMilliseconds = 0;
    }
    if (topArtistPlays == 0)
        topArtist.clear();

    // Топ-5 песен года. partial_sort дешевле полной сортировки, если в
    // библиотеке за год накопились тысячи треков.
    QVariantList topSongs;
    if (!orderedSongs.isEmpty()) {
        const auto compare = [](const SongStat *a, const SongStat *b) {
            if (a->plays != b->plays)
                return a->plays > b->plays;
            if (a->milliseconds != b->milliseconds)
                return a->milliseconds > b->milliseconds;
            return QString::localeAwareCompare(a->title, b->title) < 0;
        };

        const int topCount = qMin(5, orderedSongs.size());
        std::partial_sort(orderedSongs.begin(), orderedSongs.begin() + topCount,
                          orderedSongs.end(), compare);

        topSongs.reserve(topCount);
        for (int i = 0; i < topCount; ++i) {
            const SongStat *stat = orderedSongs.at(i);
            if (stat->plays == 0)
                continue;

            QVariantMap song;
            song.insert(QStringLiteral("title"),
                        normalizedTitle(stat->title, unknownTitle));
            song.insert(QStringLiteral("artist"),
                        normalizedArtist(stat->artist, unknownArtist));
            song.insert(QStringLiteral("plays"), stat->plays);
            song.insert(QStringLiteral("milliseconds"), stat->milliseconds);
            topSongs.append(song);
        }
    }

    result.insert(QStringLiteral("year"), year);
    result.insert(QStringLiteral("hasData"), totalPlays > 0);
    result.insert(QStringLiteral("plays"), totalPlays);
    result.insert(QStringLiteral("milliseconds"), totalMilliseconds);
    result.insert(QStringLiteral("uniqueSongs"), orderedSongs.size());
    result.insert(QStringLiteral("uniqueArtists"), artists.size());
    result.insert(QStringLiteral("topArtist"), topArtist);
    result.insert(QStringLiteral("topArtistPlays"), topArtistPlays);
    result.insert(QStringLiteral("topSong"), topSongTitle);
    result.insert(QStringLiteral("topSongArtist"), topSongArtist);
    result.insert(QStringLiteral("topSongPlays"), topSongPlays);
    result.insert(QStringLiteral("topSongMilliseconds"), topSongMilliseconds);
    result.insert(QStringLiteral("topSongs"), topSongs);
    return result;
}

void ListeningStats::reset()
{
    if (m_years.isEmpty())
        return;

    m_years.clear();
    m_saveTimer.stop();
    m_dirty = true;
    saveNow();
    emit changed();
}
