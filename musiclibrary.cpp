#include "musiclibrary.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPair>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrentMap>
#include <QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <exception>
#include <string>
#include <utility>

#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/toolkit/tbytevector.h>
#include <taglib/toolkit/tbytevectorstream.h>

#ifndef Q_OS_ANDROID
#include <QFileDialog>
#else
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QtCore/qcoreapplication_platform.h>
#include <QJniObject>

#include <unistd.h>

#include <taglib/toolkit/tfilestream.h>
#endif

MusicLibrary *MusicLibrary::s_instance = nullptr;

namespace {

QString tagToString(const TagLib::String &value)
{
    return QString::fromStdString(value.to8Bit(true)).trimmed();
}

QString fallbackTitle(const QString &fileName)
{
    return QFileInfo(fileName).completeBaseName();
}

void applyFileTags(Song &song, TagLib::FileRef &file)
{
    if (file.isNull() || !file.tag())
        return;

    const QString title = tagToString(file.tag()->title());
    const QString artist = tagToString(file.tag()->artist());
    if (!title.isEmpty())
        song.title = title;
    if (!artist.isEmpty())
        song.artist = artist;
}

// Если тегов в файле нет, но имя сохранено в формате «Исполнитель - Название»
// (так называют файлы загрузки SoundCloud), используем его как запасной
// источник. Это также исправляет треки, скачанные до появления записи тегов.
void applyFileNameTags(Song &song, const QString &baseName)
{
    const int separator = baseName.indexOf(QStringLiteral(" - "));
    if (separator <= 0)
        return;

    const QString artist = baseName.left(separator).trimmed();
    const QString title = baseName.mid(separator + 3).trimmed();
    if (artist.isEmpty() || title.isEmpty())
        return;

    if (song.artist == MusicLibrary::tr("Неизвестный исполнитель"))
        song.artist = artist;

    // Название считаем взятым из имени файла, если оно совпадает с ним.
    if (song.title == baseName)
        song.title = title;
}

void sortSongs(QVector<Song> &songs)
{
    std::sort(songs.begin(), songs.end(), [](const Song &a, const Song &b) {
        const int artistOrder = QString::localeAwareCompare(a.artist, b.artist);
        if (artistOrder != 0)
            return artistOrder < 0;
        return QString::localeAwareCompare(a.title, b.title) < 0;
    });
}

#ifdef Q_OS_ANDROID
// FileStream(int fd) has an empty name, which forces TagLib to guess the
// format from the content. Providing the real file name lets TagLib use the
// much cheaper extension-based detection.
class NamedFileStream : public TagLib::FileStream
{
public:
    NamedFileStream(int fd, std::string name)
        : TagLib::FileStream(fd, true)
        , m_name(std::move(name))
    {
    }

    TagLib::FileName name() const override { return m_name.c_str(); }

private:
    std::string m_name;
};

// Metadata cache. Like Auxio, tags from unchanged files are reused between
// scans: a document is considered unchanged when both its SAF size and
// last-modified time match the cached values. This turns a rescan into a pure
// directory enumeration for the common case.
struct CachedMetadata
{
    QString title;
    QString artist;
    qint64 size = -1;
    qint64 modified = -1;
    qint64 seen = 0;
};

constexpr int kCacheVersion = 2;

QString metadataCacheFilePath()
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return {};
    return dir + QStringLiteral("/metadata_cache.json");
}

QHash<QString, CachedMetadata> loadMetadataCache()
{
    QHash<QString, CachedMetadata> cache;

    const QString path = metadataCacheFilePath();
    if (path.isEmpty())
        return cache;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return cache;

    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return cache;

    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("version")).toInt() != kCacheVersion)
        return cache;

    const QJsonObject entries = root.value(QStringLiteral("entries")).toObject();
    cache.reserve(entries.size());
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        const QJsonObject object = it.value().toObject();
        CachedMetadata entry;
        entry.title = object.value(QStringLiteral("title")).toString();
        entry.artist = object.value(QStringLiteral("artist")).toString();
        entry.size = qint64(object.value(QStringLiteral("size")).toDouble(-1));
        entry.modified = qint64(object.value(QStringLiteral("modified")).toDouble(-1));
        entry.seen = qint64(object.value(QStringLiteral("seen")).toDouble(0));
        cache.insert(it.key(), entry);
    }

    return cache;
}

void saveMetadataCache(const QHash<QString, CachedMetadata> &cache)
{
    const QString path = metadataCacheFilePath();
    if (path.isEmpty())
        return;

    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject entries;
    for (auto it = cache.begin(); it != cache.end(); ++it) {
        QJsonObject object;
        object.insert(QStringLiteral("title"), it.value().title);
        object.insert(QStringLiteral("artist"), it.value().artist);
        object.insert(QStringLiteral("size"), double(it.value().size));
        object.insert(QStringLiteral("modified"), double(it.value().modified));
        object.insert(QStringLiteral("seen"), double(it.value().seen));
        entries.insert(it.key(), object);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kCacheVersion);
    root.insert(QStringLiteral("entries"), entries);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    file.commit();
}
#endif

} // namespace

QString MusicLibrary::libraryFilePath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return {};
    return dir + QStringLiteral("/library.json");
}

void MusicLibrary::loadLibrary()
{
    const QString path = libraryFilePath();
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject())
        return;

    const QJsonObject root = document.object();
    m_lastLocation = root.value(QStringLiteral("lastLocation")).toString();

    const QJsonArray songsArray = root.value(QStringLiteral("songs")).toArray();
    QVector<Song> songs;
    songs.reserve(songsArray.size());
    for (const QJsonValue &value : songsArray) {
        const QJsonObject object = value.toObject();
        Song song;
        song.title = object.value(QStringLiteral("title")).toString();
        song.artist = object.value(QStringLiteral("artist")).toString();
        song.source = object.value(QStringLiteral("source")).toString();
        song.refreshSource = object.value(QStringLiteral("refreshSource")).toString();
        if (song.source.isEmpty())
            continue;
        if (song.title.isEmpty())
            song.title = QFileInfo(song.source).completeBaseName();
        if (song.artist.isEmpty())
            song.artist = tr("Неизвестный исполнитель");
        applyFileNameTags(song, QFileInfo(song.source).completeBaseName());
        songs.append(song);
    }

    if (!songs.isEmpty()) {
        m_songs.setSongs(songs);
        emit songsChanged();
        setStatusText(tr("Загружено треков: %1").arg(songs.size()));
    } else if (!m_lastLocation.isEmpty()) {
        // We know the last folder but have no cached songs (e.g. old/corrupt file).
        // Trigger a rescan so the user doesn't have to pick the folder again.
        startScan(m_lastLocation);
    }
}

void MusicLibrary::saveLibrary() const
{
    const QString path = libraryFilePath();
    if (path.isEmpty())
        return;

    QDir().mkpath(QFileInfo(path).absolutePath());

    // Persist the model contents directly: SongModel exposes the raw vector,
    // so no QVariant round-trip through model roles is needed.
    const QVector<Song> &songs = m_songs.songs();

    QJsonArray songsArray;
    for (const Song &song : songs) {
        if (song.source.isEmpty())
            continue;

        QJsonObject object;
        object.insert(QStringLiteral("title"), song.title);
        object.insert(QStringLiteral("artist"), song.artist);
        object.insert(QStringLiteral("source"), song.source);
        if (!song.refreshSource.isEmpty())
            object.insert(QStringLiteral("refreshSource"), song.refreshSource);
        songsArray.append(object);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("lastLocation"), m_lastLocation);
    root.insert(QStringLiteral("songs"), songsArray);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    file.commit();
}

MusicLibrary::MusicLibrary(QObject *parent)
    : QObject(parent)
{
    s_instance = this;
    setStatusText(tr("Выберите папку с музыкой"));

    connect(&m_scanWatcher, &QFutureWatcher<QVector<Song>>::finished,
            this, &MusicLibrary::onScanFinished);

    loadLibrary();
}

MusicLibrary::~MusicLibrary()
{
    if (s_instance == this)
        s_instance = nullptr;
}

void MusicLibrary::chooseFolder()
{
    if (m_scanWatcher.isRunning())
        return;

#ifdef Q_OS_ANDROID
    QJniObject::callStaticMethod<void>("org/somesic/SomeSicActivity",
                                       "pickFolder", "()V");
#else
    const QString startDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    const QString folder = QFileDialog::getExistingDirectory(
        nullptr,
        tr("Выбрать папку с музыкой"),
        startDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (!folder.isEmpty())
        startScan(folder);
#endif
}

void MusicLibrary::rescan()
{
    if (m_scanWatcher.isRunning())
        return;

    if (m_lastLocation.isEmpty()) {
        chooseFolder();
        return;
    }
    startScan(m_lastLocation);
}

void MusicLibrary::startScan(const QString &location)
{
    if (m_scanWatcher.isRunning())
        return;

    m_lastLocation = location;
    setStatusText(tr("Сканирование…"));
    setScanning(true);

    // Модель не очищаем: пока идёт сканирование, пользователь продолжает
    // видеть (и может слушать) текущую библиотеку. Если скан не удастся,
    // она останется целой.

#ifdef Q_OS_ANDROID
    m_scanWatcher.setFuture(QtConcurrent::run([location]() {
        return scanAndroidTree(location);
    }));
#else
    m_scanWatcher.setFuture(QtConcurrent::run([location]() {
        return scanLocalFolder(location);
    }));
#endif
}

void MusicLibrary::onScanFinished()
{
    const QVector<Song> found = m_scanWatcher.result();
    setScanning(false);

    if (found.isEmpty()) {
        // Пустой результат бывает не только у пустой папки: провайдер SAF
        // мог отозвать доступ или не ответить. Затирать уже сохранённую
        // библиотеку в этом случае нельзя.
        if (m_songs.rowCount() == 0)
            setStatusText(tr("Аудиофайлы не найдены"));
        else
            setStatusText(tr("Аудиофайлы не найдены. Показана предыдущая библиотека."));
        return;
    }

    m_songs.setSongs(found);
    emit songsChanged();
    setStatusText(tr("Найдено треков: %1").arg(found.size()));
    saveLibrary();
}

void MusicLibrary::setScanning(bool scanning)
{
    if (m_scanning == scanning)
        return;

    m_scanning = scanning;
    emit scanningChanged();
}

void MusicLibrary::setStatusText(const QString &text)
{
    if (m_statusText == text)
        return;

    m_statusText = text;
    emit statusTextChanged();
}

QVariantMap MusicLibrary::statistics() const
{
    QVariantMap result;

    const QVector<Song> &songs = m_songs.songs();

    QHash<QString, int> artistCounts;
    artistCounts.reserve(songs.size());

    int mp3Count = 0;
    int flacCount = 0;
    int otherCount = 0;

    for (const Song &song : songs) {
        QString artist = song.artist.trimmed();
        if (artist.isEmpty())
            artist = tr("Неизвестный исполнитель");
        ++artistCounts[artist];

        const QString suffix = QFileInfo(song.source).suffix().toLower();
        if (suffix == QStringLiteral("mp3"))
            ++mp3Count;
        else if (suffix == QStringLiteral("flac"))
            ++flacCount;
        else
            ++otherCount;
    }

    QString topArtist;
    int topArtistTracks = 0;
    for (auto it = artistCounts.constBegin(); it != artistCounts.constEnd(); ++it) {
        if (it.value() > topArtistTracks
            || (it.value() == topArtistTracks
                && QString::localeAwareCompare(it.key(), topArtist) < 0)) {
            topArtist = it.key();
            topArtistTracks = it.value();
        }
    }

    result.insert(QStringLiteral("tracks"), songs.size());
    result.insert(QStringLiteral("artists"), artistCounts.size());
    result.insert(QStringLiteral("mp3"), mp3Count);
    result.insert(QStringLiteral("flac"), flacCount);
    result.insert(QStringLiteral("other"), otherCount);
    result.insert(QStringLiteral("topArtist"), topArtist);
    result.insert(QStringLiteral("topArtistTracks"), topArtistTracks);
    return result;
}

QVector<Song> MusicLibrary::scanLocalFolder(const QString &folder)
{
    QVector<Song> result;

    QDirIterator it(folder, QDir::Files | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (suffix != QStringLiteral("mp3") && suffix != QStringLiteral("flac")
            && suffix != QStringLiteral("m4a")) {
            continue;
        }

        result.append(readLocalFile(path));
    }

    sortSongs(result);
    return result;
}

Song MusicLibrary::readLocalFile(const QString &path)
{
    Song song;
    song.title = fallbackTitle(path);
    song.artist = tr("Неизвестный исполнитель");
    song.source = path;

    try {
#ifdef Q_OS_WIN
        const std::wstring nativePath = QDir::toNativeSeparators(path).toStdWString();
        TagLib::FileRef file(nativePath.c_str(), false);
#else
        const QByteArray nativePath = QFile::encodeName(path);
        TagLib::FileRef file(nativePath.constData(), false);
#endif

        applyFileTags(song, file);
    } catch (const std::exception &e) {
        qWarning("SomeSic: failed to read tags from \"%s\": %s",
                 qPrintable(path), e.what());
    } catch (...) {
        qWarning("SomeSic: failed to read tags from \"%s\"", qPrintable(path));
    }

    applyFileNameTags(song, fallbackTitle(path));

    return song;
}

Song MusicLibrary::readMemoryFile(const QByteArray &data, const QString &fallbackTitle,
                                  const QString &source)
{
    Song song;
    song.title = fallbackTitle;
    song.artist = tr("Неизвестный исполнитель");
    song.source = source;

    if (data.isEmpty())
        return song;

    try {
        const TagLib::ByteVector bytes(data.constData(), size_t(data.size()));
        TagLib::ByteVectorStream stream(bytes);
        TagLib::FileRef file(&stream, false);

        applyFileTags(song, file);
    } catch (const std::exception &e) {
        qWarning("SomeSic: failed to read tags from \"%s\": %s",
                 qPrintable(source), e.what());
    } catch (...) {
        qWarning("SomeSic: failed to read tags from \"%s\"", qPrintable(source));
    }

    applyFileNameTags(song, fallbackTitle);

    return song;
}

#ifdef Q_OS_ANDROID

QVector<Song> MusicLibrary::scanAndroidTree(const QString &treeUri)
{
    QVector<Song> result;

    QElapsedTimer timer;
    timer.start();

    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return result;

    const QJniObject uri = QJniObject::fromString(treeUri);

    QJniEnvironment env;
    const QJniObject entries = QJniObject::callStaticObjectMethod(
        "org/somesic/SafScanner",
        "listAudioFiles",
        "(Landroid/content/Context;Ljava/lang/String;)[Ljava/lang/String;",
        context.object(),
        uri.object());

    // A Java exception left pending would make all following JNI calls invalid.
    if (env.checkAndClearExceptions())
        qWarning("SomeSic: Java exception while listing audio files");

    if (!entries.isValid()) {
        qWarning("SomeSic: SafScanner.listAudioFiles failed for %s", qPrintable(treeUri));
        return result;
    }

    const jobjectArray array = entries.object<jobjectArray>();
    const jsize count = env->GetArrayLength(array);

    struct SafEntry
    {
        QString uri;
        QString name;
        qint64 size = -1;
        qint64 modified = -1;
    };

    // Each document is described by four consecutive strings: URI, display
    // name, size, last-modified.
    QVector<SafEntry> files;
    files.reserve(count / 4);
    for (jsize i = 0; i + 3 < count; i += 4) {
        const auto takeString = [&](jsize index) {
            const auto value = static_cast<jstring>(env->GetObjectArrayElement(array, index));
            // fromLocalRef() takes ownership of the local reference and releases
            // it, so the references must not be deleted manually afterwards.
            return QJniObject::fromLocalRef(value).toString();
        };

        SafEntry entry;
        entry.uri = takeString(i);
        entry.name = takeString(i + 1);
        entry.size = takeString(i + 2).toLongLong();
        entry.modified = takeString(i + 3).toLongLong();
        files.append(entry);
    }

    qInfo("SomeSic: SAF returned %d audio entries (enumeration %lld ms)",
          int(files.size()), timer.restart());

    const qint64 scanStartedMs = QDateTime::currentMSecsSinceEpoch();
    QHash<QString, CachedMetadata> cache = loadMetadataCache();
    const int cachedEntries = int(cache.size());

    std::atomic<int> cacheHits{0};
    std::atomic<int> fdFailures{0};
    std::atomic<int> parseFailures{0};
    std::atomic<int> fallbackCount{0};
    std::atomic<qint64> fallbackBytes{0};
    std::atomic<int> slowLogged{0};

    struct ScannedEntry
    {
        Song song;
        bool tagsAvailable = false;
    };

    const auto readAndroidFile = [&](const SafEntry &entry) -> ScannedEntry {
        const QString &fileUri = entry.uri;
        const QString &displayName = entry.name;

        Song song;
        song.title = fallbackTitle(displayName);
        song.artist = MusicLibrary::tr("Неизвестный исполнитель");
        song.source = fileUri;

        // Reuse cached tags when the document is unchanged. Both size and
        // last-modified time must match; an unknown modification time disables
        // the cache for that file.
        const auto cached = cache.constFind(fileUri);
        if (cached != cache.constEnd() && entry.size >= 0 && entry.modified > 0
            && cached->size == entry.size && cached->modified == entry.modified
            && !cached->title.isEmpty()) {
            song.title = cached->title;
            if (!cached->artist.isEmpty())
                song.artist = cached->artist;
            ++cacheHits;
            return {song, true};
        }

        // TagLib and the JNI calls run on pool threads, so every thread needs
        // its own JNI environment (the constructor attaches it if needed).
        QJniEnvironment threadEnv;

        QElapsedTimer fileTimer;
        fileTimer.start();

        const QJniObject fileUriString = QJniObject::fromString(fileUri);
        const jint fd = QJniObject::callStaticMethod<jint>(
            "org/somesic/SafScanner",
            "openFileDescriptor",
            "(Landroid/content/Context;Ljava/lang/String;)I",
            context.object(),
            fileUriString.object());

        if (threadEnv.checkAndClearExceptions())
            qWarning("SomeSic: Java exception while opening %s", qPrintable(displayName));

        if (fd >= 0) {
            bool streamOpened = false;
            bool parsed = false;
            try {
                // Build the name before the descriptor is handed to TagLib, so
                // nothing can throw between fdopen() and the stream owning fd.
                const std::string streamName = displayName.toUtf8().toStdString();

                // TagLib reads only the blocks it needs (headers/trailers),
                // instead of loading the whole audio file into memory.
                // FileStream takes ownership of fd and closes it on destruction.
                NamedFileStream stream(fd, streamName);
                streamOpened = stream.isOpen();
                if (streamOpened) {
                    TagLib::FileRef file(&stream, false);
                    if (!file.isNull() && file.tag()) {
                        applyFileTags(song, file);
                        parsed = true;
                    }
                }
            } catch (const std::exception &e) {
                qWarning("SomeSic: tag read failed for %s: %s",
                         qPrintable(displayName), e.what());
            } catch (...) {
                qWarning("SomeSic: tag read failed for %s", qPrintable(displayName));
            }
            if (!streamOpened)
                ::close(fd);
            if (parsed) {
                const qint64 ms = fileTimer.elapsed();
                if (ms >= 50 && slowLogged++ < 10) {
                    qInfo("SomeSic: slow fd parse %lld ms: %s", ms, qPrintable(displayName));
                }
                return {song, true};
            }
            ++parseFailures;
        } else {
            ++fdFailures;
        }

        // Fallback for providers that cannot expose a seekable descriptor
        // (for example some cloud document providers).
        ++fallbackCount;
        const QJniObject bytes = QJniObject::callStaticObjectMethod(
            "org/somesic/SafScanner",
            "readFile",
            "(Landroid/content/Context;Ljava/lang/String;)[B",
            context.object(),
            fileUriString.object());

        QByteArray data;
        if (threadEnv.checkAndClearExceptions())
            qWarning("SomeSic: Java exception while reading %s", qPrintable(displayName));

        if (bytes.isValid()) {
            const jbyteArray raw = bytes.object<jbyteArray>();
            const jsize size = threadEnv->GetArrayLength(raw);
            data.resize(size);
            if (size > 0) {
                threadEnv->GetByteArrayRegion(raw, 0, size,
                                              reinterpret_cast<jbyte *>(data.data()));
            }
        }

        fallbackBytes += data.size();

        const qint64 ms = fileTimer.elapsed();
        if (ms >= 50 && slowLogged++ < 10) {
            qInfo("SomeSic: slow fallback %lld ms, %lld KB: %s",
                  ms, qint64(data.size() / 1024), qPrintable(displayName));
        }

        const Song parsedSong =
            MusicLibrary::readMemoryFile(data, fallbackTitle(displayName), fileUri);
        // An empty read means we learned nothing, so keep this file out of the
        // cache and retry it on the next scan.
        return {parsedSong, !data.isEmpty()};
    };

    // Parsing tags over SAF is latency-bound (each file open and each read is a
    // round trip through the storage provider), so overlap several files, like
    // Auxio's multithreaded scan. A dedicated pool keeps this nested use from
    // starving the global QtConcurrent pool.
    const int threadCount = qBound(2, QThread::idealThreadCount(), 6);
    QThreadPool pool;
    pool.setMaxThreadCount(threadCount);
    qInfo("SomeSic: reading tags with %d workers, cache has %d entries",
          threadCount, cachedEntries);

    const QVector<ScannedEntry> scanned =
        QtConcurrent::blockingMapped<QVector<ScannedEntry>>(&pool, files, readAndroidFile);

    result.reserve(scanned.size());
    for (int i = 0; i < scanned.size(); ++i) {
        result.append(scanned[i].song);
        if (scanned[i].tagsAvailable) {
            CachedMetadata &stored = cache[files[i].uri];
            stored.title = scanned[i].song.title;
            stored.artist = scanned[i].song.artist;
            stored.size = files[i].size;
            stored.modified = files[i].modified;
            stored.seen = scanStartedMs;
        }
    }

    // Drop entries that have not been seen for a long time, so the cache does
    // not grow forever after files or folders are deleted.
    constexpr qint64 kCacheMaxAgeMs = 90LL * 24 * 60 * 60 * 1000;
    for (auto it = cache.begin(); it != cache.end();) {
        if (it.value().seen > 0 && it.value().seen < scanStartedMs - kCacheMaxAgeMs)
            it = cache.erase(it);
        else
            ++it;
    }

    // Only rewrite the cache when entries were added or refreshed.
    if (cache.size() != cachedEntries || cacheHits.load() != int(files.size()))
        saveMetadataCache(cache);

    qInfo("SomeSic: SAF tag reading took %lld ms", timer.elapsed());
    qInfo("SomeSic: cache hits: %d/%d, fd failures: %d, parse failures: %d, fallbacks: %d (%lld MB read)",
          cacheHits.load(), int(files.size()), fdFailures.load(), parseFailures.load(),
          fallbackCount.load(), qint64(fallbackBytes.load() / (1024 * 1024)));

    sortSongs(result);
    return result;
}

void MusicLibrary::handleAndroidFolderPicked(const QString &treeUri)
{
    MusicLibrary *library = s_instance;
    if (!library)
        return;

    QMetaObject::invokeMethod(library, [library, treeUri]() {
        if (treeUri.isEmpty()) {
            library->setStatusText(tr("Папка не выбрана"));
            return;
        }
        library->startScan(treeUri);
    }, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL
Java_org_somesic_SomeSicActivity_nativeOnFolderPicked(JNIEnv *, jclass, jstring uri)
{
    const QString treeUri = QJniObject::fromLocalRef(uri).toString();
    MusicLibrary::handleAndroidFolderPicked(treeUri);
}

#endif // Q_OS_ANDROID
