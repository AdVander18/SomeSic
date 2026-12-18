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

QString ListeningStats::sourceKindForKey(const QString &key, const QString &source)
{
    const QString k = key.trimmed();
    if (k.startsWith(QStringLiteral("soundcloud:")) || k.startsWith(QStringLiteral("soundcloud-url:")))
        return QStringLiteral("soundcloud");
    if (k.startsWith(QStringLiteral("vk:")) || k.startsWith(QStringLiteral("vk-url:")))
        return QStringLiteral("vk");
    if (k.startsWith(QStringLiteral("spotify:")) || k.startsWith(QStringLiteral("spotify-url:")))
        return QStringLiteral("spotify");

    const QString s = source.isEmpty() ? k : source;
    if (!extractSoundCloudTrackId(s).isEmpty())
        return QStringLiteral("soundcloud");

    QUrl url(s);
    const QString host = url.host().toLower();
    if (host.endsWith(QStringLiteral("vk.com")) || host.endsWith(QStringLiteral("vk.ru"))
        || host.endsWith(QStringLiteral("userapi.com")) || host.endsWith(QStringLiteral("mycdn.me")))
        return QStringLiteral("vk");
    if (host.endsWith(QStringLiteral("spotify.com")) || host.endsWith(QStringLiteral("spotifycdn.com"))
        || host.endsWith(QStringLiteral("scdn.co")) || host.contains(QStringLiteral("spotify")))
        return QStringLiteral("spotify");
    if (host.endsWith(QStringLiteral("soundcloud.com")) || host.endsWith(QStringLiteral("sndcdn.com")))
        return QStringLiteral("soundcloud");

    const bool remote = s.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
                        || s.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
    return remote ? QStringLiteral("remote") : QStringLiteral("local");
}

QString ListeningStats::trackKey(const QString &source,
                                 const QString &refreshSource)
{
    const QString src = source.trimmed();
    const QString ref = refreshSource.trimmed();

    // Stable provider keys.
    if (src.startsWith(QStringLiteral("vk:")) || src.startsWith(QStringLiteral("spotify:"))
        || src.startsWith(QStringLiteral("soundcloud:")))
        return src;
    if (ref.startsWith(QStringLiteral("vk:")) || ref.startsWith(QStringLiteral("spotify:"))
        || ref.startsWith(QStringLiteral("soundcloud:")))
        return ref;

    // SoundCloud locator/API URL -> stable track id key.
    const QString id = extractSoundCloudTrackId(ref);
    if (!id.isEmpty())
        return QStringLiteral("soundcloud:") + id;
    const QString sourceId = extractSoundCloudTrackId(src);
    if (!sourceId.isEmpty())
        return QStringLiteral("soundcloud:") + sourceId;

    const bool remote = src.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
                        || src.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
    if (remote || !ref.isEmpty()) {
        QUrl url(src);
        if (url.isValid() && !url.scheme().isEmpty())
            url = url.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment);

        const QString kind = sourceKindForKey(QString(), url.toString());
        if (kind == QStringLiteral("vk"))
            return QStringLiteral("vk-url:") + url.toString();
        if (kind == QStringLiteral("spotify"))
            return QStringLiteral("spotify-url:") + url.toString();
        if (kind == QStringLiteral("soundcloud"))
            return QStringLiteral("soundcloud-url:") + url.toString();
        return QStringLiteral("remote-url:") + url.toString();
    }

    return src;
}

bool ListeningStats::isSoundCloudKey(const QString &key)
{
    return sourceKindForKey(key) == QStringLiteral("soundcloud");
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
                stat.sourceKind = object.value(QStringLiteral("sourceKind")).toString().trimmed();
                if (stat.sourceKind.isEmpty())
                    stat.sourceKind = sourceKindForKey(key);
                if (stat.sourceKind == QStringLiteral("soundcloud"))
                    stat.soundCloud = true;
            } else {
                key = trackKey(storedKey);
                stat.sourceKind = sourceKindForKey(key);
                stat.soundCloud = stat.sourceKind == QStringLiteral("soundcloud");
            }

            auto existing = songs.find(key);
            if (existing != songs.end()) {
                existing->plays += stat.plays;
                existing->milliseconds += stat.milliseconds;
                existing->soundCloud = existing->soundCloud || stat.soundCloud;
                if (existing->sourceKind.isEmpty())
                    existing->sourceKind = stat.sourceKind;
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
    stat.sourceKind = sourceKindForKey(key, source);
    stat.soundCloud = stat.sourceKind == QStringLiteral("soundcloud");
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
    stat.sourceKind = sourceKindForKey(key, source);
    stat.soundCloud = stat.sourceKind == QStringLiteral("soundcloud");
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
            object.insert(QStringLiteral("sourceKind"),
                          stat.sourceKind.isEmpty()
                              ? (stat.soundCloud ? QStringLiteral("soundcloud") : QStringLiteral("local"))
                              : stat.sourceKind);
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
    qint64 vkPlays = 0;
    qint64 vkMilliseconds = 0;
    qint64 vkSongs = 0;
    qint64 spotifyPlays = 0;
    qint64 spotifyMilliseconds = 0;
    qint64 spotifySongs = 0;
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

        const QString kind = stat->sourceKind.isEmpty()
                                 ? (stat->soundCloud ? QStringLiteral("soundcloud") : QStringLiteral("local"))
                                 : stat->sourceKind;
        if (kind == QStringLiteral("soundcloud")) {
            soundCloudPlays += stat->plays;
            soundCloudMilliseconds += stat->milliseconds;
            ++soundCloudSongs;
        } else if (kind == QStringLiteral("vk")) {
            vkPlays += stat->plays;
            vkMilliseconds += stat->milliseconds;
            ++vkSongs;
        } else if (kind == QStringLiteral("spotify")) {
            spotifyPlays += stat->plays;
            spotifyMilliseconds += stat->milliseconds;
            ++spotifySongs;
        } else if (kind == QStringLiteral("local")) {
            localPlays += stat->plays;
            localMilliseconds += stat->milliseconds;
            ++localSongs;
        } else {
            // Treat unknown remote as local bucket for backward-compatible totals? No, keep separate by counting as local-like only in totals.
            // We'll count other/remote as local section? Better: count as local for now-less confusing? No.
            // Keep in local bucket to avoid losing data in UI that only shows local+services.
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
            song.insert(QStringLiteral("sourceKind"),
                        stat->sourceKind.isEmpty()
                            ? (stat->soundCloud ? QStringLiteral("soundcloud") : QStringLiteral("local"))
                            : stat->sourceKind);
            result.append(song);
        }
        return result;
    };

    const auto kindOf = [](const SongStat *stat) {
        if (!stat->sourceKind.isEmpty())
            return stat->sourceKind;
        return stat->soundCloud ? QStringLiteral("soundcloud") : QStringLiteral("local");
    };

    QVector<const SongStat *> soundCloudOnly;
    QVector<const SongStat *> vkOnly;
    QVector<const SongStat *> spotifyOnly;
    soundCloudOnly.reserve(songs.size());
    vkOnly.reserve(songs.size());
    spotifyOnly.reserve(songs.size());
    for (const SongStat *stat : songs) {
        const QString kind = kindOf(stat);
        if (kind == QStringLiteral("soundcloud"))
            soundCloudOnly.append(stat);
        else if (kind == QStringLiteral("vk"))
            vkOnly.append(stat);
        else if (kind == QStringLiteral("spotify"))
            spotifyOnly.append(stat);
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
    result.insert(QStringLiteral("vkPlays"), vkPlays);
    result.insert(QStringLiteral("vkMilliseconds"), vkMilliseconds);
    result.insert(QStringLiteral("vkSongs"), vkSongs);
    result.insert(QStringLiteral("spotifyPlays"), spotifyPlays);
    result.insert(QStringLiteral("spotifyMilliseconds"), spotifyMilliseconds);
    result.insert(QStringLiteral("spotifySongs"), spotifySongs);
    result.insert(QStringLiteral("localPlays"), localPlays);
    result.insert(QStringLiteral("localMilliseconds"), localMilliseconds);
    result.insert(QStringLiteral("localSongs"), localSongs);
    result.insert(QStringLiteral("topSongs"), buildTopSongs(songs, 5));
    result.insert(QStringLiteral("topSoundCloudSongs"), buildTopSongs(soundCloudOnly, 5));
    result.insert(QStringLiteral("topVkSongs"), buildTopSongs(vkOnly, 5));
    result.insert(QStringLiteral("topSpotifySongs"), buildTopSongs(spotifyOnly, 5));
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
