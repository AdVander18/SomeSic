#include "downloadmanager.h"

#include "listeningstats.h"

#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QtConcurrentRun>

#include <exception>

#include <taglib/flac/flacfile.h>
#include <taglib/mp4/mp4file.h>
#include <taglib/mp4/mp4tag.h>
#include <taglib/mpeg/mpegfile.h>
#include <taglib/mpeg/id3v2/id3v2tag.h>
#include <taglib/ogg/opus/opusfile.h>
#include <taglib/ogg/vorbis/vorbisfile.h>
#include <taglib/ogg/xiphcomment.h>

#ifndef Q_OS_ANDROID
#include <QFileDialog>
#else
#include <QCoreApplication>
#include <QtCore/qcoreapplication_platform.h>
#include <QJniEnvironment>
#include <QJniObject>
#endif

namespace {

const QString kUserAgent = QStringLiteral("SomeSic/0.1");

TagLib::String tagString(const QString &text)
{
    const QByteArray utf8 = text.toUtf8();
    return TagLib::String(utf8.constData(), TagLib::String::UTF8);
}

// SoundCloud отдаёт поток без тегов, поэтому название и исполнитель нужно
// записать в файл самостоятельно. Без этого при следующем сканировании
// библиотека видит только имя файла и подставляет «Неизвестный исполнитель».
// Ошибки записи тегов не должны ломать уже успешно скачанный файл.
bool writeSongTags(const QString &path, const QString &extension,
                   const QString &title, const QString &artist)
{
    if (title.trimmed().isEmpty() && artist.trimmed().isEmpty())
        return false;

#ifdef Q_OS_WIN
    const std::wstring nativePath = QDir::toNativeSeparators(path).toStdWString();
    const TagLib::FileName fileName(nativePath.c_str());
#else
    const QByteArray nativePath = QFile::encodeName(path);
    const TagLib::FileName fileName(nativePath.constData());
#endif

    const TagLib::String titleValue = tagString(title.trimmed());
    const TagLib::String artistValue = tagString(artist.trimmed());
    const QString suffix = extension.toLower();

    try {
        if (suffix == QStringLiteral(".mp3")) {
            TagLib::MPEG::File file(fileName);
            if (!file.isValid())
                return false;
            // У скачанного файла тегов может не быть вовсе, поэтому ID3v2
            // нужно создать явно: TagUnion сам его не добавляет.
            TagLib::ID3v2::Tag *tag = file.ID3v2Tag(true);
            if (!tag)
                return false;
            tag->setTitle(titleValue);
            tag->setArtist(artistValue);
            return file.save();
        }

        if (suffix == QStringLiteral(".m4a") || suffix == QStringLiteral(".mp4")
            || suffix == QStringLiteral(".aac")) {
            TagLib::MP4::File file(fileName);
            if (!file.isValid())
                return false;
            TagLib::MP4::Tag *tag = file.tag();
            if (!tag)
                return false;
            tag->setTitle(titleValue);
            tag->setArtist(artistValue);
            return file.save();
        }

        if (suffix == QStringLiteral(".flac")) {
            TagLib::FLAC::File file(fileName);
            if (!file.isValid())
                return false;
            TagLib::Ogg::XiphComment *tag = file.xiphComment(true);
            if (!tag)
                return false;
            tag->setTitle(titleValue);
            tag->setArtist(artistValue);
            return file.save();
        }

        if (suffix == QStringLiteral(".ogg")) {
            TagLib::Ogg::Vorbis::File file(fileName);
            if (!file.isValid())
                return false;
            TagLib::Ogg::XiphComment *tag = file.tag();
            if (!tag)
                return false;
            tag->setTitle(titleValue);
            tag->setArtist(artistValue);
            return file.save();
        }

        if (suffix == QStringLiteral(".opus")) {
            TagLib::Ogg::Opus::File file(fileName);
            if (!file.isValid())
                return false;
            TagLib::Ogg::XiphComment *tag = file.tag();
            if (!tag)
                return false;
            tag->setTitle(titleValue);
            tag->setArtist(artistValue);
            return file.save();
        }
    } catch (const std::exception &e) {
        qWarning("SomeSic: failed to write tags to \"%s\": %s",
                 qPrintable(path), e.what());
    } catch (...) {
        qWarning("SomeSic: failed to write tags to \"%s\"", qPrintable(path));
    }

    return false;
}

// Небольшая помощь для случая, когда временный файл и папка загрузок
// находятся на разных дисках: rename() тогда не работает, нужен copy().
bool moveFile(const QString &from, const QString &to)
{
    if (QFile::rename(from, to))
        return true;
    if (!QFile::exists(from))
        return false;
    if (QFile::exists(to) && !QFile::remove(to))
        return false;
    if (!QFile::copy(from, to))
        return false;
    QFile::remove(from);
    return true;
}

QString downloadRegistryFilePath()
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return {};
    return dir + QStringLiteral("/download_registry.json");
}

// Сравнение имён файлов и пар «исполнитель + название» не должно зависеть
// от регистра, лишних пробелов и символов, которые Windows не разрешает
// в именах (DownloadManager заменяет их пробелами).
QString normalizedName(const QString &text)
{
    QString result = text.trimmed().toCaseFolded();

    const QString invalid = QStringLiteral("<>:\"/\\|?*");
    for (int i = 0; i < result.size(); ++i) {
        const QChar ch = result.at(i);
        if (ch.unicode() < 0x20 || invalid.contains(ch))
            result[i] = QLatin1Char(' ');
    }

    result.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    result = result.trimmed();
    while (result.endsWith(QLatin1Char('.')))
        result.chop(1);
    return result.trimmed();
}

} // namespace

DownloadManager *DownloadManager::s_instance = nullptr;

DownloadManager::DownloadManager(QObject *parent)
    : QObject(parent)
{
    s_instance = this;
    m_network.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);

    QSettings settings;
    QString folder = settings.value(QStringLiteral("downloads/folder")).toString().trimmed();
#ifndef Q_OS_ANDROID
    if (!folder.isEmpty() && !QDir(folder).exists()) {
        folder.clear();
        settings.remove(QStringLiteral("downloads/folder"));
    }
#endif
    m_folder = folder;

    connect(&m_indexWatcher, &QFutureWatcher<FolderIndex>::finished, this,
            &DownloadManager::onIndexScanFinished);

    loadDownloadedHistory();
    // Индексация папки загрузок (SAF/диск) может быть тяжёлой на Android.
    // Откладываем, чтобы не замедлять показ окна; состояние обновится сразу
    // после завершения фонового сканирования.
    QTimer::singleShot(1500, this, [this]() { refreshDownloadIndex(); });
}

DownloadManager::~DownloadManager()
{
    if (s_instance == this)
        s_instance = nullptr;

    const QList<Job *> jobs = m_jobs.values();
    for (Job *job : jobs) {
        if (job->reply) {
            job->reply->disconnect(this);
            job->reply->abort();
            job->reply->deleteLater();
        }
        if (job->file.isOpen())
            job->file.close();
        if (!job->partPath.isEmpty())
            QFile::remove(job->partPath);
        delete job;
    }
    m_jobs.clear();
}

int DownloadManager::activeDownloads() const
{
    return int(m_jobs.size());
}

QStringList DownloadManager::downloadingKeys() const
{
    QStringList keys;
    keys.reserve(m_jobs.size());
    for (Job *job : m_jobs)
        keys.append(job->key);
    return keys;
}

QStringList DownloadManager::downloadedKeys() const
{
    QStringList keys = m_downloadedEntries.keys();
    keys.sort();
    return keys;
}

int DownloadManager::downloadedCount() const
{
    int count = int(m_downloadedEntries.size());
    if (m_folderNameKeys.isEmpty())
        return count;

    // Не считаем дважды трек, который есть и в истории, и в папке.
    QSet<QString> historyNames;
    historyNames.reserve(m_downloadedEntries.size());
    for (auto it = m_downloadedEntries.constBegin();
         it != m_downloadedEntries.constEnd(); ++it) {
        const QString nameKey = trackNameKey(it.value().title, it.value().artist);
        if (!nameKey.isEmpty())
            historyNames.insert(nameKey);
    }

    for (const QString &nameKey : m_folderNameKeys) {
        if (!historyNames.contains(nameKey))
            ++count;
    }
    return count;
}

bool DownloadManager::isDownloaded(const QString &key, const QString &title,
                                   const QString &artist) const
{
    if (!key.isEmpty()) {
        if (m_downloadedEntries.contains(key))
            return true;

        // Имя файла старых загрузок содержит SoundCloud-id: это надёжнее
        // сравнения названий, если в файле другая раскладка или транслит.
        const QString trackId = trackIdFromKey(key);
        if (!trackId.isEmpty() && m_folderTrackIds.contains(trackId))
            return true;
    }

    // Файл мог быть скачан до появления истории приложения или другим
    // инструментом: тогда остаётся сверка по имени «Исполнитель - Название».
    const QString nameKey = trackNameKey(title, artist);
    return !nameKey.isEmpty() && m_folderNameKeys.contains(nameKey);
}

void DownloadManager::loadDownloadedHistory()
{
    m_downloadedEntries.clear();

    const QString path = downloadRegistryFilePath();
    if (!path.isEmpty()) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
            if (document.isObject()) {
                const QJsonArray tracks =
                    document.object().value(QStringLiteral("tracks")).toArray();
                for (const QJsonValue &value : tracks) {
                    const QJsonObject object = value.toObject();
                    const QString key = object.value(QStringLiteral("key")).toString();
                    if (key.isEmpty())
                        continue;

                    DownloadEntry entry;
                    entry.title = object.value(QStringLiteral("title")).toString();
                    entry.artist = object.value(QStringLiteral("artist")).toString();
                    entry.path = object.value(QStringLiteral("path")).toString();
                    entry.savedAt = object.value(QStringLiteral("savedAt")).toString();
                    m_downloadedEntries.insert(key, entry);
                }
            } else {
                qWarning("SomeSic: damaged download registry %s", qPrintable(path));
            }
        }
    }

    // Переносим облегчённую историю из QSettings (первые версии приложения).
    QSettings settings;
    const QStringList legacy =
        settings.value(QStringLiteral("downloads/completed")).toStringList();
    bool migrated = false;
    for (const QString &key : legacy) {
        const QString trimmed = key.trimmed();
        if (trimmed.isEmpty() || m_downloadedEntries.contains(trimmed))
            continue;
        DownloadEntry entry;
        entry.savedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        m_downloadedEntries.insert(trimmed, entry);
        migrated = true;
    }
    if (migrated) {
        saveDownloadedHistory();
        settings.remove(QStringLiteral("downloads/completed"));
    }
}

void DownloadManager::saveDownloadedHistory() const
{
    const QString path = downloadRegistryFilePath();
    if (path.isEmpty())
        return;

    QJsonArray tracks;
    const QStringList keys = downloadedKeys();
    for (const QString &key : keys) {
        const DownloadEntry entry = m_downloadedEntries.value(key);

        QJsonObject object;
        object.insert(QStringLiteral("key"), key);
        object.insert(QStringLiteral("title"), entry.title);
        object.insert(QStringLiteral("artist"), entry.artist);
        object.insert(QStringLiteral("path"), entry.path);
        object.insert(QStringLiteral("savedAt"), entry.savedAt);
        tracks.append(object);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("tracks"), tracks);

    QDir().mkpath(QFileInfo(path).absolutePath());

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning("SomeSic: could not write download registry %s", qPrintable(path));
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit())
        qWarning("SomeSic: could not save download registry %s", qPrintable(path));
}

void DownloadManager::markDownloaded(const QString &key, const QString &title,
                                     const QString &artist, const QString &path)
{
    if (key.isEmpty())
        return;

    DownloadEntry entry;
    entry.title = title;
    entry.artist = artist;
    entry.path = path;
    entry.savedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    m_downloadedEntries.insert(key, entry);

    // Новый файл сразу делаем известным индексу папки: не нужно ждать
    // повторного сканирования, чтобы кнопка в выдаче стала «✓».
    const QString nameKey = trackNameKey(title, artist);
    if (!nameKey.isEmpty())
        m_folderNameKeys.insert(nameKey);
    const QString trackId = trackIdFromKey(key);
    if (!trackId.isEmpty())
        m_folderTrackIds.insert(trackId);
    // Если скан папки уже шёл, он мог начаться до появления файла: после
    // завершения повторим его, чтобы индекс соответствовал диску.
    if (m_indexScanning)
        m_indexRescanQueued = true;

    saveDownloadedHistory();
    ++m_indexVersion;
    emit indexChanged();
    emit downloadedKeysChanged();
    emit downloadedStateChanged();
}

void DownloadManager::clearDownloadedHistory()
{
    if (m_downloadedEntries.isEmpty())
        return;

    m_downloadedEntries.clear();
    // Имена из истории могли быть добавлены без реального файла в папке,
    // поэтому не доверяем им: набор заново соберёт фоновая сверка.
    m_folderNameKeys.clear();
    m_folderTrackIds.clear();
    saveDownloadedHistory();
    ++m_indexVersion;
    emit indexChanged();
    emit downloadedKeysChanged();
    emit downloadedStateChanged();
    refreshDownloadIndex();
}

void DownloadManager::setIndexScanning(bool scanning)
{
    if (m_indexScanning == scanning)
        return;

    m_indexScanning = scanning;
    emit indexScanningChanged();
}

void DownloadManager::refreshDownloadIndex()
{
    if (m_indexScanning) {
        // Скан уже идёт: после него обязательно повторим, файл мог
        // появиться именно сейчас.
        m_indexRescanQueued = true;
        return;
    }

    if (m_folder.isEmpty()) {
        m_indexRescanQueued = false;
        if (!m_folderNameKeys.isEmpty() || !m_folderTrackIds.isEmpty()) {
            m_folderNameKeys.clear();
            m_folderTrackIds.clear();
            ++m_indexVersion;
            emit indexChanged();
            emit downloadedStateChanged();
        }
        return;
    }

    const QString folder = m_folder;
    setIndexScanning(true);
    m_indexWatcher.setFuture(
        QtConcurrent::run([folder]() { return scanDownloadFolder(folder); }));
}

void DownloadManager::onIndexScanFinished()
{
    const FolderIndex index = m_indexWatcher.result();
    m_folderNameKeys = index.names;
    m_folderTrackIds = index.trackIds;
    qInfo("SomeSic: download folder index has %d audio file(s), %d with SoundCloud id",
          int(m_folderNameKeys.size()), int(m_folderTrackIds.size()));
    setIndexScanning(false);
    ++m_indexVersion;
    emit indexChanged();
    emit downloadedStateChanged();

    if (m_indexRescanQueued) {
        m_indexRescanQueued = false;
        refreshDownloadIndex();
    }
}

DownloadManager::FolderIndex
DownloadManager::scanDownloadFolder(const QString &folder)
{
    FolderIndex index;

#ifdef Q_OS_ANDROID
    if (!folder.startsWith(QStringLiteral("content://"), Qt::CaseInsensitive))
        return index;

    const QJniObject context =
        QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return index;

    QJniEnvironment env;
    const QJniObject uri = QJniObject::fromString(folder);
    const QJniObject entries = QJniObject::callStaticObjectMethod(
        "org/somesic/SafScanner", "listAudioFiles",
        "(Landroid/content/Context;Ljava/lang/String;)[Ljava/lang/String;",
        context.object(), uri.object());

    if (env.checkAndClearExceptions())
        qWarning("SomeSic: Java exception while scanning download folder");
    if (!entries.isValid())
        return index;

    // Каждый документ — четыре строки: URI, имя, размер, дата изменения.
    const jobjectArray array = entries.object<jobjectArray>();
    const jsize count = env->GetArrayLength(array);
    for (jsize i = 0; i + 3 < count; i += 4) {
        const auto value =
            static_cast<jstring>(env->GetObjectArrayElement(array, i + 1));
        const QString fileName = QJniObject::fromLocalRef(value).toString();
        const QString nameKey = fileNameKey(fileName);
        if (!nameKey.isEmpty())
            index.names.insert(nameKey);
        const QString trackId = trackIdFromFileName(fileName);
        if (!trackId.isEmpty())
            index.trackIds.insert(trackId);
    }
#else
    const QStringList suffixes = {QStringLiteral("mp3"),  QStringLiteral("m4a"),
                                  QStringLiteral("aac"),  QStringLiteral("flac"),
                                  QStringLiteral("ogg"),  QStringLiteral("opus"),
                                  QStringLiteral("wav")};

    QDirIterator it(folder, QDir::Files | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (!suffixes.contains(QFileInfo(path).suffix().toLower()))
            continue;
        const QString fileName = QFileInfo(path).fileName();
        const QString nameKey = fileNameKey(fileName);
        if (!nameKey.isEmpty())
            index.names.insert(nameKey);
        const QString trackId = trackIdFromFileName(fileName);
        if (!trackId.isEmpty())
            index.trackIds.insert(trackId);
    }
#endif

    return index;
}

QString DownloadManager::trackNameKey(const QString &title, const QString &artist)
{
    const QString artistPart = sanitizeFileName(artist);
    const QString titlePart = sanitizeFileName(title);
    if (artistPart.isEmpty() && titlePart.isEmpty())
        return {};
    if (artistPart.isEmpty())
        return normalizedName(titlePart);
    if (titlePart.isEmpty())
        return normalizedName(artistPart);
    return normalizedName(artistPart + QStringLiteral(" - ") + titlePart);
}

QString DownloadManager::fileNameKey(const QString &fileName)
{
    // «Исполнитель - Название (2).mp3» -> «исполнитель - название».
    // « (2)» добавляет uniqueFilePath(), когда такой файл уже существует.
    QString base = QFileInfo(fileName).completeBaseName();
    static const QRegularExpression duplicateSuffix(
        QStringLiteral("\\s*\\(\\d+\\)$"));
    base.remove(duplicateSuffix);
    return normalizedName(base);
}

QString DownloadManager::trackIdFromKey(const QString &key)
{
    static const QRegularExpression keyPattern(
        QStringLiteral("^soundcloud:(\\d+)$"));
    const QRegularExpressionMatch match = keyPattern.match(key);
    return match.hasMatch() ? match.captured(1) : QString();
}

QString DownloadManager::trackIdFromFileName(const QString &fileName)
{
    // Старые версии сохраняли файлы как «Artist_-_Title_49163457.mp3»:
    // числовой хвост — это SoundCloud-id трека.
    QString base = QFileInfo(fileName).completeBaseName();
    static const QRegularExpression duplicateSuffix(
        QStringLiteral("\\s*\\(\\d+\\)$"));
    base.remove(duplicateSuffix);

    static const QRegularExpression idSuffix(QStringLiteral("_(\\d{5,})$"));
    const QRegularExpressionMatch match = idSuffix.match(base);
    return match.hasMatch() ? match.captured(1) : QString();
}

QString DownloadManager::folderLabel() const
{
    if (m_folder.isEmpty())
        return tr("Папка не выбрана");

    if (m_folder.startsWith(QStringLiteral("content://"), Qt::CaseInsensitive)) {
        // content://com.android.externalstorage.documents/tree/primary%3AMusic
        const QUrl url(m_folder);
        QString segment = url.path().section(QLatin1Char('/'), -1);
        segment = QUrl::fromPercentEncoding(segment.toUtf8());
        const int colon = segment.indexOf(QLatin1Char(':'));
        if (colon >= 0)
            segment = segment.mid(colon + 1);
        return segment.isEmpty() ? tr("Выбранная папка") : segment;
    }

    return QDir::toNativeSeparators(m_folder);
}

void DownloadManager::setFolder(const QString &folder)
{
    const QString trimmed = folder.trimmed();
    if (m_folder == trimmed)
        return;

    m_folder = trimmed;

    QSettings settings;
    if (m_folder.isEmpty())
        settings.remove(QStringLiteral("downloads/folder"));
    else
        settings.setValue(QStringLiteral("downloads/folder"), m_folder);

    emit downloadFolderChanged();
    refreshDownloadIndex();
}

void DownloadManager::setStatusText(const QString &text)
{
    if (m_statusText == text)
        return;
    m_statusText = text;
    emit statusTextChanged();
}

void DownloadManager::setErrorText(const QString &text)
{
    if (m_errorText == text)
        return;
    m_errorText = text;
    emit errorTextChanged();
}

void DownloadManager::updateProgressStatus()
{
    if (m_jobs.isEmpty()) {
        setStatusText(m_lastMessage);
        return;
    }

    if (m_jobs.size() > 1) {
        setStatusText(tr("Скачивание треков: %1").arg(m_jobs.size()));
        return;
    }

    Job *job = *m_jobs.constBegin();
    if (job->saving) {
        setStatusText(tr("Сохранение: %1").arg(job->title));
        return;
    }

    QString text = tr("Скачивание: %1").arg(job->title);
    if (job->total > 0 && job->bytes > 0) {
        const int percent = qBound(0, int(job->bytes * 100 / job->total), 100);
        text += QStringLiteral(" — %1%").arg(percent);
    } else if (job->bytes > 0) {
        text += tr(" — %1 МБ")
                    .arg(double(job->bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    }
    setStatusText(text);
}

void DownloadManager::chooseDownloadFolder()
{
#ifdef Q_OS_ANDROID
    QJniObject::callStaticMethod<void>("org/somesic/SomeSicActivity",
                                       "pickDownloadFolder", "()V");
#else
    QString startDir = m_folder;
    if (startDir.isEmpty() || !QDir(startDir).exists())
        startDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    const QString folder = QFileDialog::getExistingDirectory(
        nullptr,
        tr("Выберите папку для загрузок"),
        startDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (!folder.isEmpty())
        setFolder(folder);
#endif
}

void DownloadManager::downloadSong(const QString &title, const QString &artist,
                                   const QString &source, const QString &refreshSource,
                                   const QString &downloadSource,
                                   const QString &downloadKey)
{
    // Ключ трека для списка и защиты от дублей. Если клиент передал
    // стабильный ключ (например, «vk:<owner>_<id>»), используем его: у VK
    // прямые ссылки содержат подпись и меняются между сессиями. Для
    // SoundCloud ключ «soundcloud:<id>» вычисляется из locator'а, если
    // downloadKey не передан.
    QString key = downloadKey.trimmed();
    if (key.isEmpty())
        key = ListeningStats::trackKey(source, refreshSource);
    if (key.isEmpty())
        key = ListeningStats::trackKey(downloadSource);
    if (key.isEmpty()) {
        setErrorText(tr("Не удалось определить трек для загрузки"));
        return;
    }

    // Не запускаем второй раз тот же трек, пока он ещё качается.
    for (Job *job : m_jobs) {
        if (job->key == key)
            return;
    }

    // Progressive MP3 удобнее сохранять, но если его нет — используем
    // стабильный locator, по которому SoundCloud отдаст HLS-поток.
    const QString locator = !downloadSource.isEmpty()
                                ? downloadSource
                                : (!refreshSource.isEmpty() ? refreshSource : source);
    if (locator.isEmpty()) {
        setErrorText(tr("Не удалось получить ссылку на трек"));
        return;
    }

    setErrorText({});

    if (!hasFolder()) {
        // Запрос ставится в очередь и продолжится после выбора папки.
        m_pendingValid = true;
        m_pendingTitle = title;
        m_pendingArtist = artist;
        m_pendingSource = source;
        m_pendingRefresh = refreshSource;
        m_pendingDownload = downloadSource;
        m_pendingKey = key;

        chooseDownloadFolder();

#ifndef Q_OS_ANDROID
        // На компьютере диалог блокирующий, папка уже известна.
        if (hasFolder())
            startPendingDownload();
        else {
            m_pendingValid = false;
            setErrorText(tr("Папка для загрузок не выбрана"));
        }
#endif
        return;
    }

    startJob(title, artist, key, locator);
}

void DownloadManager::startPendingDownload()
{
    if (!m_pendingValid)
        return;

    const QString title = m_pendingTitle;
    const QString artist = m_pendingArtist;
    const QString source = m_pendingSource;
    const QString refresh = m_pendingRefresh;
    const QString download = m_pendingDownload;
    const QString key = m_pendingKey;
    m_pendingValid = false;
    m_pendingTitle.clear();
    m_pendingArtist.clear();
    m_pendingSource.clear();
    m_pendingRefresh.clear();
    m_pendingDownload.clear();
    m_pendingKey.clear();

    downloadSong(title, artist, source, refresh, download, key);
}

void DownloadManager::startJob(const QString &title, const QString &artist,
                               const QString &source, const QString &locator)
{
    Job *job = new Job;
    job->id = m_nextId++;
    job->key = source;
    job->title = title.trimmed().isEmpty() ? tr("Без названия") : title.trimmed();
    job->artist = artist.trimmed();

    const QString artistPart = sanitizeFileName(job->artist);
    const QString titlePart = sanitizeFileName(job->title);
    if (artistPart.isEmpty())
        job->baseName = titlePart;
    else if (titlePart.isEmpty())
        job->baseName = artistPart;
    else
        job->baseName = artistPart + QStringLiteral(" - ") + titlePart;
    if (job->baseName.isEmpty())
        job->baseName = QStringLiteral("track");

    const bool androidTree =
        m_folder.startsWith(QStringLiteral("content://"), Qt::CaseInsensitive);
    job->folder = androidTree ? QString() : m_folder;
    job->treeUri = androidTree ? m_folder : QString();
    job->partPath = tempPartPath(job->id);
    QFile::remove(job->partPath);

    m_jobs.insert(job->id, job);
    emit downloadsChanged();
    updateProgressStatus();

    requestLocator(job->id, locator, 0);
}

DownloadManager::Job *DownloadManager::jobById(qint64 id) const
{
    const auto it = m_jobs.constFind(id);
    return it == m_jobs.constEnd() ? nullptr : it.value();
}

void DownloadManager::requestLocator(qint64 id, const QString &url, int depth)
{
    Job *job = jobById(id);
    if (!job)
        return;

    if (depth > 3) {
        failJob(job, tr("слишком много перенаправлений"));
        return;
    }

    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::UserAgentHeader, kUserAgent);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);

    QNetworkReply *reply = m_network.get(request);
    job->reply = reply;

    // Определяем тип ответа сразу по заголовкам: аудио пишем на диск
    // потоком, а JSON/m3u8 (они небольшие) ждут завершения запроса.
    connect(reply, &QNetworkReply::readyRead, this, [this, id, reply]() {
        Job *job = jobById(id);
        if (!job || job->reply != reply)
            return;

        const QByteArray data = reply->readAll();
        if (job->streaming || job->hls) {
            writeBytes(job, data);
            return;
        }

        const QString contentType =
            reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        if (looksLikeAudio(contentType, reply->url())) {
            if (!beginDirectDownload(job, contentType, reply->url()))
                return;
            writeBytes(job, data);
            return;
        }

        // JSON с медиа-ссылкой или m3u8-плейлист разбираем после завершения
        // запроса, поэтому тело нужно накапливать между readyRead.
        job->buffer.append(data);
    });

    connect(reply, &QNetworkReply::downloadProgress, this,
            [this, id, reply](qint64 received, qint64 total) {
                Q_UNUSED(received);
                Job *job = jobById(id);
                if (!job || job->reply != reply || job->hls)
                    return;
                job->total = total;
                updateProgressStatus();
            });

    connect(reply, &QNetworkReply::finished, this, [this, id, reply, depth]() {
        Job *job = jobById(id);
        if (!job || job->reply != reply) {
            reply->deleteLater();
            return;
        }
        job->reply = nullptr;

        const QNetworkReply::NetworkError error = reply->error();
        const QString errorString = reply->errorString();
        const QString contentType =
            reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        const QUrl finalUrl = reply->url();

        if (job->streaming) {
            writeBytes(job, reply->readAll());
            reply->deleteLater();
            Job *still = jobById(id);
            if (!still)
                return;
            if (error != QNetworkReply::NoError) {
                failJob(still, tr("ошибка сети: %1").arg(errorString));
                return;
            }
            finishStreaming(still);
            return;
        }

        const QByteArray tail = reply->readAll();
        reply->deleteLater();

        if (error != QNetworkReply::NoError) {
            failJob(job, tr("ошибка сети: %1").arg(errorString));
            return;
        }

        const QByteArray body = job->buffer + tail;
        job->buffer.clear();

        // Заголовок не был аудио, но тело всё же оказалось медиафайлом.
        if (looksLikeAudio(contentType, finalUrl)) {
            if (!beginDirectDownload(job, contentType, finalUrl))
                return;
            if (!writeBytes(job, body))
                return;
            finishStreaming(job);
            return;
        }

        const QString text = QString::fromUtf8(body).trimmed();
        if (text.contains(QStringLiteral("#EXTM3U"))) {
            handlePlaylist(job, finalUrl, text, depth);
            return;
        }

        const QJsonDocument document = QJsonDocument::fromJson(body);
        if (document.isObject()) {
            const QString mediaUrl =
                document.object().value(QStringLiteral("url")).toString().trimmed();
            if (!mediaUrl.isEmpty()) {
                job->bytes = 0;
                job->total = 0;
                requestLocator(id, mediaUrl, depth + 1);
                return;
            }
        }

        if (text.startsWith(QStringLiteral("http"), Qt::CaseInsensitive)) {
            const QString mediaUrl = text.section(QLatin1Char('\n'), 0, 0).trimmed();
            job->bytes = 0;
            job->total = 0;
            requestLocator(id, mediaUrl, depth + 1);
            return;
        }

        failJob(job, tr("SoundCloud вернул неожиданный ответ"));
    });
}

bool DownloadManager::beginDirectDownload(Job *job, const QString &contentType,
                                          const QUrl &url)
{
    if (job->streaming)
        return true;

    job->extension = extensionFor(contentType, url);
    if (job->file.isOpen())
        job->file.close();
    job->file.setFileName(job->partPath);
    if (!job->file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        failJob(job, tr("не удалось создать файл: %1").arg(job->file.errorString()));
        return false;
    }
    job->streaming = true;
    return true;
}

void DownloadManager::handlePlaylist(Job *job, const QUrl &baseUrl, const QString &text,
                                     int depth)
{
    if (text.contains(QStringLiteral("#EXT-X-BYTERANGE"))) {
        failJob(job, tr("этот HLS-поток защищён и не может быть сохранён"));
        return;
    }

    const QStringList lines = text.split(QLatin1Char('\n'));

    // Поток с реальным шифрованием сохранить нельзя, а METHOD=NONE
    // встречается в обычных незашифрованных плейлистах.
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.startsWith(QStringLiteral("#EXT-X-KEY:"))
            && !line.contains(QStringLiteral("METHOD=NONE"))) {
            failJob(job, tr("этот HLS-поток защищён и не может быть сохранён"));
            return;
        }
    }

    if (text.contains(QStringLiteral("#EXT-X-STREAM-INF"))) {
        // Master playlist: берём вариант с наибольшим битрейтом.
        QUrl best;
        qint64 bestBandwidth = -1;
        const QRegularExpression bandwidthRe(QStringLiteral("BANDWIDTH=(\\d+)"));

        for (int i = 0; i < lines.size(); ++i) {
            const QString line = lines.at(i).trimmed();
            if (!line.startsWith(QStringLiteral("#EXT-X-STREAM-INF:")))
                continue;

            qint64 bandwidth = 0;
            const QRegularExpressionMatch match = bandwidthRe.match(line);
            if (match.hasMatch())
                bandwidth = match.captured(1).toLongLong();

            for (int j = i + 1; j < lines.size(); ++j) {
                const QString candidate = lines.at(j).trimmed();
                if (candidate.isEmpty() || candidate.startsWith(QLatin1Char('#')))
                    continue;
                if (bandwidth > bestBandwidth) {
                    bestBandwidth = bandwidth;
                    best = baseUrl.resolved(QUrl(candidate));
                }
                break;
            }
        }

        if (best.isEmpty() || depth >= 3) {
            failJob(job, tr("не удалось выбрать качество HLS-потока"));
            return;
        }
        requestLocator(job->id, best.toString(), depth + 1);
        return;
    }

    QUrl mapUrl;
    QVector<QUrl> segments;
    const QRegularExpression uriRe(QStringLiteral("URI=\"([^\"]+)\""));

    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QStringLiteral("#EXT-X-MAP:"))) {
            const QRegularExpressionMatch match = uriRe.match(line);
            if (match.hasMatch())
                mapUrl = baseUrl.resolved(QUrl(match.captured(1)));
        } else if (!line.startsWith(QLatin1Char('#'))) {
            segments.append(baseUrl.resolved(QUrl(line)));
        }
    }

    if (segments.isEmpty()) {
        failJob(job, tr("в HLS-потоке нет фрагментов для загрузки"));
        return;
    }

    job->hls = true;
    job->segments = segments;
    // fMP4-поток начинается с init-сегмента, поэтому итоговый файл — .m4a.
    job->extension = mapUrl.isEmpty() ? QString() : QStringLiteral(".m4a");
    if (!mapUrl.isEmpty())
        job->segments.prepend(mapUrl);
    job->segmentIndex = 0;
    job->bytes = 0;
    job->total = 0;

    if (job->file.isOpen())
        job->file.close();
    job->file.setFileName(job->partPath);
    if (!job->file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        failJob(job, tr("не удалось создать файл: %1").arg(job->file.errorString()));
        return;
    }

    requestSegment(job->id);
}

void DownloadManager::requestSegment(qint64 id)
{
    Job *job = jobById(id);
    if (!job || !job->hls)
        return;

    if (job->segmentIndex >= job->segments.size()) {
        finishHls(job);
        return;
    }

    const QUrl url = job->segments.at(job->segmentIndex);
    QNetworkRequest request{url};
    request.setHeader(QNetworkRequest::UserAgentHeader, kUserAgent);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);

    QNetworkReply *reply = m_network.get(request);
    job->reply = reply;

    connect(reply, &QNetworkReply::readyRead, this, [this, id, reply]() {
        Job *job = jobById(id);
        if (!job || job->reply != reply)
            return;
        writeBytes(job, reply->readAll());
    });

    connect(reply, &QNetworkReply::finished, this, [this, id, reply]() {
        Job *job = jobById(id);
        if (!job || job->reply != reply) {
            reply->deleteLater();
            return;
        }
        job->reply = nullptr;

        const QNetworkReply::NetworkError error = reply->error();
        const QString errorString = reply->errorString();
        const QString contentType =
            reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        const QUrl finalUrl = reply->url();
        const QByteArray data = reply->readAll();
        reply->deleteLater();

        if (error != QNetworkReply::NoError) {
            failJob(job, tr("ошибка сети: %1").arg(errorString));
            return;
        }
        if (!writeBytes(job, data))
            return;

        // Тип первого фрагмента подсказывает расширение, если init-сегмента
        // (EXT-X-MAP) не было (например, поток из MP3-фрагментов).
        if (job->extension.isEmpty())
            job->extension = extensionFor(contentType, finalUrl);

        ++job->segmentIndex;
        requestSegment(id);
    });
}

bool DownloadManager::writeBytes(Job *job, const QByteArray &data)
{
    if (data.isEmpty())
        return true;
    if (!job->file.isOpen()) {
        failJob(job, tr("файл закрыт до завершения загрузки"));
        return false;
    }
    if (job->file.write(data) != data.size()) {
        failJob(job, tr("не удалось записать файл: %1").arg(job->file.errorString()));
        return false;
    }
    job->bytes += data.size();
    updateProgressStatus();
    return true;
}

void DownloadManager::finishStreaming(Job *job)
{
    job->streaming = false;
    if (job->file.isOpen())
        job->file.close();
    if (job->bytes <= 0) {
        failJob(job, tr("получен пустой файл"));
        return;
    }
    completeJob(job);
}

void DownloadManager::finishHls(Job *job)
{
    job->hls = false;
    if (job->file.isOpen())
        job->file.close();
    if (job->bytes <= 0) {
        failJob(job, tr("получен пустой файл"));
        return;
    }
    completeJob(job);
}

void DownloadManager::completeJob(Job *job)
{
    job->saving = true;
    updateProgressStatus();

#ifdef Q_OS_ANDROID
    if (job->treeUri.startsWith(QStringLiteral("content://"), Qt::CaseInsensitive)) {
        completeOnAndroid(job);
        return;
    }
#endif
    completeOnDesktop(job);
}

void DownloadManager::completeOnDesktop(Job *job)
{
    QDir targetDir(job->folder);
    if (!targetDir.exists() && !targetDir.mkpath(QStringLiteral("."))) {
        failJob(job, tr("папка «%1» недоступна").arg(QDir::toNativeSeparators(job->folder)));
        return;
    }

    const QString suffix = job->extension.isEmpty() ? QStringLiteral(".mp3")
                                                    : job->extension;

    // Теги пишем во временный файл до перемещения: так в папке никогда не
    // появляется трек без метаданных, даже если запись тегов не удалась.
    if (!writeSongTags(job->partPath, suffix, job->title, job->artist))
        qWarning() << "SomeSic: could not embed tags into" << job->partPath;

    const QString target = uniqueFilePath(job->folder, job->baseName, suffix);
    if (!moveFile(job->partPath, target)) {
        failJob(job, tr("не удалось сохранить файл в папку «%1»")
                        .arg(QDir::toNativeSeparators(job->folder)));
        return;
    }

    job->savedPath = target;
    succeedJob(job);
}

#ifdef Q_OS_ANDROID
void DownloadManager::completeOnAndroid(Job *job)
{
    const qint64 id = job->id;
    const QString part = job->partPath;
    const QString extension =
        job->extension.isEmpty() ? QStringLiteral(".mp3") : job->extension;
    const QString displayName = job->baseName + extension;
    const QString mimeType = mimeTypeForExtension(extension);
    const QString treeUri = job->treeUri;
    const QString title = job->title;
    const QString artist = job->artist;

    // Копирование в SAF — это дисковый ввод-вывод, его нельзя делать в
    // UI-потоке: на телефоне он заметно подвесил бы интерфейс.
    const QPointer<DownloadManager> self(this);
    (void)QtConcurrent::run([self, id, part, extension, displayName, mimeType, treeUri,
                             title, artist]() {
        // Теги записываем во временный файл до копирования через SAF:
        // у content://-документа нет обычного пути, который понимает TagLib.
        if (!writeSongTags(part, extension, title, artist))
            qWarning() << "SomeSic: could not embed tags into" << part;

        QString savedUri;
        {
            QJniEnvironment env;
            const QJniObject context = QNativeInterface::QAndroidApplication::context();
            const QJniObject result = QJniObject::callStaticObjectMethod(
                "org/somesic/SafWriter",
                "copyFromFile",
                "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;"
                "Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
                context.object(),
                QJniObject::fromString(treeUri).object(),
                QJniObject::fromString(displayName).object(),
                QJniObject::fromString(mimeType).object(),
                QJniObject::fromString(part).object());

            if (env.checkAndClearExceptions())
                qWarning("SomeSic: Java exception while saving download");
            if (result.isValid())
                savedUri = result.toString();
        }

        if (!self) {
            QFile::remove(part);
            return;
        }

        QMetaObject::invokeMethod(self, [self, id, part, savedUri]() {
            DownloadManager *manager = self.data();
            if (!manager)
                return;
            Job *job = manager->jobById(id);
            if (!job) {
                QFile::remove(part);
                return;
            }
            if (savedUri.isEmpty()) {
                manager->failJob(job, tr("не удалось сохранить файл в выбранную папку"));
                return;
            }
            QFile::remove(part);
            job->savedPath = savedUri;
            manager->succeedJob(job);
        }, Qt::QueuedConnection);
    });
}
#endif

void DownloadManager::succeedJob(Job *job)
{
    m_lastMessage = tr("Скачано: %1").arg(job->title);
    setErrorText({});
    // Файл уже в выбранной папке: трек можно помечать скачанным.
    markDownloaded(job->key, job->title, job->artist, job->savedPath);
    destroyJob(job);

    // Сообщение об успехе не должно висеть в интерфейсе вечно.
    QTimer::singleShot(8000, this, [this]() {
        m_lastMessage.clear();
        updateProgressStatus();
    });
}

void DownloadManager::failJob(Job *job, const QString &message)
{
    if (!job)
        return;

    qWarning() << "SomeSic: download failed:" << job->title << message;
    if (m_jobs.size() <= 1)
        m_lastMessage.clear();
    setErrorText(tr("Не удалось скачать «%1»: %2").arg(job->title, message));
    destroyJob(job);
}

void DownloadManager::destroyJob(Job *job)
{
    if (!job)
        return;

    if (job->reply) {
        job->reply->disconnect(this);
        job->reply->abort();
        job->reply->deleteLater();
        job->reply = nullptr;
    }
    if (job->file.isOpen())
        job->file.close();
    if (!job->partPath.isEmpty())
        QFile::remove(job->partPath);

    m_jobs.remove(job->id);
    delete job;

    emit downloadsChanged();
    updateProgressStatus();
}

QString DownloadManager::tempPartPath(qint64 id)
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty())
        base = QDir::tempPath();

    QDir dir(base + QStringLiteral("/downloads"));
    dir.mkpath(QStringLiteral("."));
    return dir.absoluteFilePath(QStringLiteral("track-%1.part").arg(id));
}

QString DownloadManager::uniqueFilePath(const QString &folder, const QString &baseName,
                                        const QString &suffix)
{
    QDir dir(folder);
    QString name = baseName + suffix;
    int counter = 2;
    while (dir.exists(name) && counter < 10000) {
        name = QStringLiteral("%1 (%2)%3").arg(baseName).arg(counter++).arg(suffix);
    }
    return dir.absoluteFilePath(name);
}

QString DownloadManager::sanitizeFileName(const QString &text)
{
    QString result = text.trimmed();
    if (result.isEmpty())
        return result;

    const QString invalid = QStringLiteral("<>:\"/\\|?*");
    for (int i = 0; i < result.size(); ++i) {
        const QChar ch = result.at(i);
        if (ch.unicode() < 0x20 || invalid.contains(ch))
            result[i] = QLatin1Char(' ');
    }

    result.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    result = result.trimmed();
    // Windows не разрешает имена, оканчивающиеся точкой.
    while (result.endsWith(QLatin1Char('.')))
        result.chop(1);
    if (result.size() > 90)
        result.truncate(90);
    return result.trimmed();
}

QString DownloadManager::extensionFor(const QString &contentType, const QUrl &url)
{
    const QString type = contentType.toLower();

    if (type.startsWith(QStringLiteral("audio/mpeg")) && !type.contains(QStringLiteral("mpegurl")))
        return QStringLiteral(".mp3");
    if (type.startsWith(QStringLiteral("audio/mp4"))
        || type.startsWith(QStringLiteral("audio/x-m4a"))
        || type == QStringLiteral("audio/m4a"))
        return QStringLiteral(".m4a");
    if (type.startsWith(QStringLiteral("audio/aac")))
        return QStringLiteral(".m4a");
    if (type.startsWith(QStringLiteral("audio/flac"))
        || type.startsWith(QStringLiteral("audio/x-flac")))
        return QStringLiteral(".flac");
    if (type.startsWith(QStringLiteral("audio/ogg")) || type == QStringLiteral("audio/opus"))
        return QStringLiteral(".ogg");
    if (type.startsWith(QStringLiteral("audio/wav"))
        || type.startsWith(QStringLiteral("audio/x-wav")))
        return QStringLiteral(".wav");
    if (type == QStringLiteral("video/mp2t"))
        return QStringLiteral(".ts");

    const QString path = url.path().toLower();
    const QStringList known = {QStringLiteral(".mp3"),  QStringLiteral(".m4a"),
                               QStringLiteral(".aac"),  QStringLiteral(".flac"),
                               QStringLiteral(".ogg"),  QStringLiteral(".wav"),
                               QStringLiteral(".opus"), QStringLiteral(".mp4")};
    for (const QString &extension : known) {
        if (path.endsWith(extension))
            return extension == QStringLiteral(".mp4") ? QStringLiteral(".m4a") : extension;
    }

    return QStringLiteral(".mp3");
}

QString DownloadManager::mimeTypeForExtension(const QString &extension)
{
    const QString ext = extension.toLower();
    if (ext == QStringLiteral(".mp3"))
        return QStringLiteral("audio/mpeg");
    if (ext == QStringLiteral(".m4a") || ext == QStringLiteral(".mp4"))
        return QStringLiteral("audio/mp4");
    if (ext == QStringLiteral(".aac"))
        return QStringLiteral("audio/aac");
    if (ext == QStringLiteral(".flac"))
        return QStringLiteral("audio/flac");
    if (ext == QStringLiteral(".ogg") || ext == QStringLiteral(".opus"))
        return QStringLiteral("audio/ogg");
    if (ext == QStringLiteral(".wav"))
        return QStringLiteral("audio/x-wav");
    if (ext == QStringLiteral(".ts"))
        return QStringLiteral("video/mp2t");
    return QStringLiteral("application/octet-stream");
}

bool DownloadManager::looksLikeAudio(const QString &contentType, const QUrl &url)
{
    const QString type = contentType.toLower();

    // Плейлисты и JSON — это не аудио, их нужно разобрать в памяти.
    if (type.contains(QStringLiteral("mpegurl"))
        || type.startsWith(QStringLiteral("text/"))
        || type.contains(QStringLiteral("json"))) {
        return false;
    }

    if (type.startsWith(QStringLiteral("audio/")) || type.startsWith(QStringLiteral("video/")))
        return true;

    if (type.isEmpty() || type == QStringLiteral("application/octet-stream")
        || type == QStringLiteral("binary/octet-stream")) {
        const QString path = url.path().toLower();
        const QStringList audioExtensions = {
            QStringLiteral(".mp3"),  QStringLiteral(".m4a"),  QStringLiteral(".aac"),
            QStringLiteral(".mp4"),  QStringLiteral(".flac"), QStringLiteral(".ogg"),
            QStringLiteral(".wav"),  QStringLiteral(".opus")
        };
        for (const QString &extension : audioExtensions) {
            if (path.endsWith(extension))
                return true;
        }
    }

    return false;
}

#ifdef Q_OS_ANDROID
void DownloadManager::handleAndroidFolderPicked(const QString &treeUri)
{
    DownloadManager *manager = s_instance;
    if (!manager)
        return;

    QMetaObject::invokeMethod(manager, [manager, treeUri]() {
        if (treeUri.isEmpty()) {
            // Отмена диалога: ошибку показываем, только если загрузка уже
            // ждала выбора папки.
            const bool wasPending = manager->m_pendingValid;
            manager->m_pendingValid = false;
            if (wasPending)
                manager->setErrorText(tr("Папка для загрузок не выбрана"));
            return;
        }
        manager->setFolder(treeUri);
        manager->startPendingDownload();
    }, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL
Java_org_somesic_SomeSicActivity_nativeOnDownloadFolderPicked(JNIEnv *, jclass, jstring uri)
{
    const QString treeUri = QJniObject::fromLocalRef(uri).toString();
    DownloadManager::handleAndroidFolderPicked(treeUri);
}
#endif // Q_OS_ANDROID
