#include "downloadregistry.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

namespace {

constexpr int kFormatVersion = 1;

// Числовой id трека SoundCloud. Те же шаблоны, что в ListeningStats:
//   .../media/soundcloud:tracks:123456/...
//   .../tracks/123456/stream?client_id=...
QString extractSoundCloudTrackId(const QString &url)
{
    if (url.isEmpty())
        return {};

    static const QRegularExpression urnPattern(
        QStringLiteral("soundcloud:tracks:(\\d+)"));
    QRegularExpressionMatch match = urnPattern.match(url);
    if (match.hasMatch())
        return match.captured(1);

    static const QRegularExpression pathPattern(
        QStringLiteral("/tracks/(\\d+)(?:[/?#]|$)"));
    match = pathPattern.match(url);
    if (match.hasMatch())
        return match.captured(1);

    return {};
}

} // namespace

DownloadRegistry::DownloadRegistry(QObject *parent)
    : QObject(parent)
{
    load();
}

DownloadRegistry::~DownloadRegistry() = default;

QStringList DownloadRegistry::downloadedKeys() const
{
    QStringList keys;
    keys.reserve(m_entries.size());
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it)
        keys.append(it.key());
    keys.sort();
    return keys;
}

int DownloadRegistry::count() const
{
    return m_entries.size();
}

bool DownloadRegistry::isDownloaded(const QString &key) const
{
    return !key.isEmpty() && m_entries.contains(key);
}

void DownloadRegistry::markDownloaded(const QString &key, const QString &title,
                                      const QString &artist, const QString &path)
{
    if (key.trimmed().isEmpty())
        return;

    Entry entry;
    entry.title = title;
    entry.artist = artist;
    entry.path = path;
    entry.savedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    const auto existing = m_entries.constFind(key);
    if (existing != m_entries.constEnd() && existing->title == entry.title
        && existing->artist == entry.artist && existing->path == entry.path) {
        // Ничего не изменилось: не переписываем файл зря.
        return;
    }

    m_entries.insert(key, entry);
    save();
    emit changed();
}

void DownloadRegistry::forget(const QString &key)
{
    if (m_entries.remove(key) == 0)
        return;

    save();
    emit changed();
}

void DownloadRegistry::clear()
{
    if (m_entries.isEmpty())
        return;

    m_entries.clear();
    save();
    emit changed();
}

void DownloadRegistry::reload()
{
    load();
    emit changed();
}

QString DownloadRegistry::keyFromSource(const QString &source,
                                        const QString &refreshSource,
                                        const QString &downloadSource)
{
    // refreshSource — самый стабильный локатор, затем source, затем ссылка
    // на progressive-файл: id в них один и тот же.
    const QString candidates[] = {refreshSource, source, downloadSource};
    for (const QString &candidate : candidates) {
        const QString id = extractSoundCloudTrackId(candidate);
        if (!id.isEmpty())
            return QStringLiteral("soundcloud:") + id;
    }

    const bool remote =
        source.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
        || source.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
    if (remote) {
        // Сетевая ссылка без распознаваемого id: убираем подпись/токен,
        // иначе один и тот же поток считался бы новым при каждом запуске.
        QUrl url(source);
        if (url.isValid() && !url.scheme().isEmpty())
            url = url.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment);
        return QStringLiteral("soundcloud-url:") + url.toString();
    }

    return source;
}

QString DownloadRegistry::keyFor(const QString &source,
                                 const QString &refreshSource,
                                 const QString &downloadSource) const
{
    return keyFromSource(source, refreshSource, downloadSource);
}

QString DownloadRegistry::storageFilePath()
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return {};
    return dir + QStringLiteral("/download_registry.json");
}

void DownloadRegistry::load()
{
    m_entries.clear();

    const QString path = storageFilePath();
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.exists())
        return;
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning("DownloadRegistry: не удалось открыть %s", qPrintable(path));
        return;
    }

    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        qWarning("DownloadRegistry: повреждённый файл %s", qPrintable(path));
        return;
    }

    const QJsonArray tracks =
        document.object().value(QStringLiteral("tracks")).toArray();
    for (const QJsonValue &value : tracks) {
        const QJsonObject object = value.toObject();
        const QString key = object.value(QStringLiteral("key")).toString();
        if (key.isEmpty())
            continue;

        Entry entry;
        entry.title = object.value(QStringLiteral("title")).toString();
        entry.artist = object.value(QStringLiteral("artist")).toString();
        entry.path = object.value(QStringLiteral("path")).toString();
        entry.savedAt = object.value(QStringLiteral("savedAt")).toString();
        m_entries.insert(key, entry);
    }
}

void DownloadRegistry::save() const
{
    const QString path = storageFilePath();
    if (path.isEmpty())
        return;

    QJsonArray tracks;
    const QStringList keys = downloadedKeys();
    for (const QString &key : keys) {
        const Entry entry = m_entries.value(key);

        QJsonObject object;
        object.insert(QStringLiteral("key"), key);
        object.insert(QStringLiteral("title"), entry.title);
        object.insert(QStringLiteral("artist"), entry.artist);
        object.insert(QStringLiteral("path"), entry.path);
        object.insert(QStringLiteral("savedAt"), entry.savedAt);
        tracks.append(object);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kFormatVersion);
    root.insert(QStringLiteral("tracks"), tracks);

    QDir().mkpath(QFileInfo(path).absolutePath());

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning("DownloadRegistry: не удалось записать %s", qPrintable(path));
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit())
        qWarning("DownloadRegistry: не удалось сохранить %s", qPrintable(path));
}
