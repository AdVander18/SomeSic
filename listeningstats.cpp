#include "listeningstats.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <limits>

namespace {

// v2: у каждого трека явно хранится тип источника (SoundCloud/локальный),
// а SoundCloud-треки ключуются по стабильному id, а не по подписанной ссылке.
constexpr int kStorageVersion = 2;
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

QString ListeningStats::extractSoundCloudTrackId(const QString &url)
{
    if (url.isEmpty())
        return {};

    // Вид транскодинга: .../media/soundcloud:tracks:123456/...
    static const QRegularExpression urnPattern(
        QStringLiteral("soundcloud:tracks:(\\d+)"));
    QRegularExpressionMatch match = urnPattern.match(url);
    if (match.hasMatch())
        return match.captured(1);

    // Вид API-локатора: .../tracks/123456/stream?client_id=...
    static const QRegularExpression pathPattern(
        QStringLiteral("/tracks/(\\d+)(?:[/?#]|$)"));
    match = pathPattern.match(url);
    if (match.hasMatch())
        return match.captured(1);

    return {};
}

QString ListeningStats::trackKey(const QString &source,
                                 const QString &refreshSource)
{
    // refreshSource — стабильный локатор SoundCloud (/media/... или
    // /tracks/{id}/stream), поэтому id сначала ищем в нём.
    const QString id = extractSoundCloudTrackId(refreshSource);
    if (!id.isEmpty())
        return QStringLiteral("soundcloud:") + id;

    const QString sourceId = extractSoundCloudTrackId(source);
    if (!sourceId.isEmpty())
        return QStringLiteral("soundcloud:") + sourceId;

    const bool remote = source.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
                        || source.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
    if (remote || !refreshSource.trimmed().isEmpty()) {
        // Сетевой трек без распознаваемого id: убираем изменчивые query
        // (подпись/токен), чтобы хотя бы один и тот же поток не считался
        // новым треком при каждом запуске.
        QUrl url(source);
        if (url.isValid() && !url.scheme().isEmpty())
            url = url.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment);

        // Прямые MP3-ссылки VK не должны попадать в статистику SoundCloud:
        // выделяем их отдельным префиксом. Отдельной VK-статистики нет.
        const QString host = url.host().toLower();
        if (host.endsWith(QStringLiteral("vk.com"))
            || host.endsWith(QStringLiteral("vk.ru"))
            || host.endsWith(QStringLiteral("userapi.com"))
            || host.endsWith(QStringLiteral("mycdn.me"))) {
            return QStringLiteral("vk-url:") + url.toString();
        }

        return QStringLiteral("soundcloud-url:") + url.toString();
    }

    return source;
}

bool ListeningStats::isSoundCloudKey(const QString &key)
{
    return key.startsWith(QStringLiteral("soundcloud:"))
           || key.startsWith(QStringLiteral("soundcloud-url:"));
}

void ListeningStats::load()
{
    m_years.clear();
    m_installDate = {};

    const QString path = storageFilePath();
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return;

    const QJsonObject root = document.object();
    const int version = root.value(QStringLiteral("version")).toInt();
    if (version < 1 || version > kStorageVersion)
        return;

    m_installDate = QDate::fromString(
        root.value(QStringLiteral("installDate")).toString(), Qt::ISODate);

    const QJsonObject years = root.value(QStringLiteral("years")).toObject();
    for (auto yearIt = years.begin(); yearIt != years.end(); ++yearIt) {
        bool ok = false;
        const int year = yearIt.key().toInt(&ok);
        if (!ok || year < 1970 || year > 9999)
            continue;

        const QJsonObject songsObject = yearIt.value().toObject();
        QHash<QString, SongStat> songs;
        songs.reserve(songsObject.size());
        for (auto songIt = songsObject.begin(); songIt != songsObject.end();
             ++songIt) {
            const QString storedKey = songIt.key();
            if (storedKey.isEmpty())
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

            // Данные v1 хранили ключом сырую ссылку. Приводим её к
            // стабильному ключу, чтобы старые записи SoundCloud тоже
            // группировались по треку.
            QString key = storedKey;
            if (version >= 2) {
                const QJsonValue soundCloudValue =
                    object.value(QStringLiteral("soundcloud"));
                stat.soundCloud = soundCloudValue.isBool()
                                      ? soundCloudValue.toBool()
                                      : isSoundCloudKey(key);
            } else {
                key = trackKey(storedKey);
                stat.soundCloud = isSoundCloudKey(key);
            }

            auto existing = songs.find(key);
            if (existing != songs.end()) {
                existing->plays += stat.plays;
                existing->milliseconds += stat.milliseconds;
                existing->soundCloud = existing->soundCloud || stat.soundCloud;
                if (existing->title.isEmpty())
                    existing->title = stat.title;
                if (existing->artist.isEmpty())
                    existing->artist = stat.artist;
            } else {
                songs.insert(key, stat);
            }
        }

        if (!songs.isEmpty())
            m_years.insert(year, songs);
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
                                const QString &artist,
                                const QString &refreshSource)
{
    if (source.isEmpty())
        return;

    const QString key = trackKey(source, refreshSource);
    const int year = QDate::currentDate().year();
    SongStat &stat = m_years[year][key];
    stat.soundCloud = isSoundCloudKey(key);
    ++stat.plays;

    if (!title.trimmed().isEmpty())
        stat.title = title.trimmed();
    if (!artist.trimmed().isEmpty())
        stat.artist = artist.trimmed();

    markDirty();
}

void ListeningStats::addListeningTime(const QString &source, qint64 milliseconds,
                                      const QString &refreshSource)
{
    if (source.isEmpty() || milliseconds <= 0)
        return;

    const QString key = trackKey(source, refreshSource);
    const int year = QDate::currentDate().year();
    SongStat &stat = m_years[year][key];
    stat.soundCloud = isSoundCloudKey(key);
    stat.milliseconds += milliseconds;
    markDirty();
}

void ListeningStats::markDirty()
{
    m_dirty = true;
    // Не перезапускаем таймер на каждое изменение: иначе при непрерывном
    // воспроизведении запись могла бы откладываться бесконечно.
    if (!m_saveTimer.isActive())
        m_saveTimer.start();
    // Открытые экраны статистики пересчитывают данные только по сигналу,
    // поэтому обновляем их по факту изменения (не чаще раза в минуту).
    emit changed();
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
            object.insert(QStringLiteral("soundcloud"), stat.soundCloud);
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

QVariantMap ListeningStats::summarize(const QVector<const SongStat *> &songs,
                                      int year) const
{
    const QString unknownArtist = tr("Неизвестный исполнитель");
    const QString unknownTitle = tr("Неизвестная песня");

    struct ArtistAggregate
    {
        qint64 plays = 0;
        qint64 milliseconds = 0;
    };

    QHash<QString, ArtistAggregate> artists;
    artists.reserve(songs.size());

    qint64 totalPlays = 0;
    qint64 totalMilliseconds = 0;

    qint64 soundCloudPlays = 0;
    qint64 soundCloudMilliseconds = 0;
    qint64 soundCloudSongs = 0;
    qint64 localPlays = 0;
    qint64 localMilliseconds = 0;
    qint64 localSongs = 0;

    QString topSongTitle;
    QString topSongArtist;
    qint64 topSongPlays = 0;
    qint64 topSongMilliseconds = 0;

    for (const SongStat *stat : songs) {
        totalPlays += stat->plays;
        totalMilliseconds += stat->milliseconds;

        if (stat->soundCloud) {
            soundCloudPlays += stat->plays;
            soundCloudMilliseconds += stat->milliseconds;
            ++soundCloudSongs;
        } else {
            localPlays += stat->plays;
            localMilliseconds += stat->milliseconds;
            ++localSongs;
        }

        const QString artist = normalizedArtist(stat->artist, unknownArtist);
        ArtistAggregate &aggregate = artists[artist];
        aggregate.plays += stat->plays;
        aggregate.milliseconds += stat->milliseconds;

        if (stat->plays == 0)
            continue;

        const QString title = normalizedTitle(stat->title, unknownTitle);
        if (topSongTitle.isEmpty() || stat->plays > topSongPlays
            || (stat->plays == topSongPlays
                && stat->milliseconds > topSongMilliseconds)
            || (stat->plays == topSongPlays
                && stat->milliseconds == topSongMilliseconds
                && QString::localeAwareCompare(title, topSongTitle) < 0)) {
            topSongTitle = title;
            topSongArtist = artist;
            topSongPlays = stat->plays;
            topSongMilliseconds = stat->milliseconds;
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
    if (topArtistPlays == 0)
        topArtist.clear();

    const auto compare = [](const SongStat *a, const SongStat *b) {
        if (a->plays != b->plays)
            return a->plays > b->plays;
        if (a->milliseconds != b->milliseconds)
            return a->milliseconds > b->milliseconds;
        return QString::localeAwareCompare(a->title, b->title) < 0;
    };

    const auto buildTopSongs = [&](QVector<const SongStat *> candidates,
                                   int limit) {
        QVariantList result;
        if (candidates.isEmpty())
            return result;

        // partial_sort дешевле полной сортировки, если за период
        // накопились тысячи треков.
        const int count = qMin(limit, candidates.size());
        std::partial_sort(candidates.begin(), candidates.begin() + count,
                          candidates.end(), compare);

        result.reserve(count);
        for (int i = 0; i < count; ++i) {
            const SongStat *stat = candidates.at(i);
            if (stat->plays == 0)
                continue;

            QVariantMap song;
            song.insert(QStringLiteral("title"),
                        normalizedTitle(stat->title, unknownTitle));
            song.insert(QStringLiteral("artist"),
                        normalizedArtist(stat->artist, unknownArtist));
            song.insert(QStringLiteral("plays"), stat->plays);
            song.insert(QStringLiteral("milliseconds"), stat->milliseconds);
            song.insert(QStringLiteral("soundcloud"), stat->soundCloud);
            result.append(song);
        }
        return result;
    };

    QVector<const SongStat *> soundCloudOnly;
    soundCloudOnly.reserve(songs.size());
    for (const SongStat *stat : songs) {
        if (stat->soundCloud)
            soundCloudOnly.append(stat);
    }

    QVariantMap result;
    result.insert(QStringLiteral("year"), year);
    result.insert(QStringLiteral("hasData"), totalPlays > 0);
    result.insert(QStringLiteral("plays"), totalPlays);
    result.insert(QStringLiteral("milliseconds"), totalMilliseconds);
    result.insert(QStringLiteral("uniqueSongs"), songs.size());
    result.insert(QStringLiteral("uniqueArtists"), artists.size());
    result.insert(QStringLiteral("topArtist"), topArtist);
    result.insert(QStringLiteral("topArtistPlays"), topArtistPlays);
    result.insert(QStringLiteral("topSong"), topSongTitle);
    result.insert(QStringLiteral("topSongArtist"), topSongArtist);
    result.insert(QStringLiteral("topSongPlays"), topSongPlays);
    result.insert(QStringLiteral("topSongMilliseconds"), topSongMilliseconds);
    result.insert(QStringLiteral("soundcloudPlays"), soundCloudPlays);
    result.insert(QStringLiteral("soundcloudMilliseconds"), soundCloudMilliseconds);
    result.insert(QStringLiteral("soundcloudSongs"), soundCloudSongs);
    result.insert(QStringLiteral("localPlays"), localPlays);
    result.insert(QStringLiteral("localMilliseconds"), localMilliseconds);
    result.insert(QStringLiteral("localSongs"), localSongs);
    result.insert(QStringLiteral("topSongs"), buildTopSongs(songs, 5));
    result.insert(QStringLiteral("topSoundCloudSongs"),
                  buildTopSongs(soundCloudOnly, 5));
    return result;
}

QVariantMap ListeningStats::yearStatistics(int year) const
{
    QVector<const SongStat *> songs;
    const auto yearIt = m_years.constFind(year);
    if (yearIt != m_years.constEnd()) {
        const auto &yearSongs = yearIt.value();
        songs.reserve(yearSongs.size());
        for (auto it = yearSongs.constBegin(); it != yearSongs.constEnd(); ++it)
            songs.append(&it.value());
    }
    return summarize(songs, year);
}

QVariantMap ListeningStats::overallStatistics() const
{
    // Один и тот же трек мог слушаться в разные годы: для итогов за всё
    // время объединяем записи по ключу, иначе уникальные треки и топы
    // считались бы по каждому году отдельно.
    QHash<QString, SongStat> merged;
    for (auto yearIt = m_years.constBegin(); yearIt != m_years.constEnd();
         ++yearIt) {
        const auto &yearSongs = yearIt.value();
        for (auto it = yearSongs.constBegin(); it != yearSongs.constEnd(); ++it) {
            const SongStat &stat = it.value();
            SongStat &total = merged[it.key()];
            if (total.title.isEmpty())
                total.title = stat.title;
            if (total.artist.isEmpty())
                total.artist = stat.artist;
            total.plays += stat.plays;
            total.milliseconds += stat.milliseconds;
            total.soundCloud = total.soundCloud || stat.soundCloud;
        }
    }

    QVector<const SongStat *> songs;
    songs.reserve(merged.size());
    for (auto it = merged.constBegin(); it != merged.constEnd(); ++it)
        songs.append(&it.value());
    return summarize(songs, -1);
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
