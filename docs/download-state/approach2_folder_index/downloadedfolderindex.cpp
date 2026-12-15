#include "downloadedfolderindex.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QtConcurrentRun>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#endif

DownloadedFolderIndex::DownloadedFolderIndex(QObject *parent)
    : QObject(parent)
{
    connect(&m_scanWatcher, &QFutureWatcher<QStringList>::finished, this,
            &DownloadedFolderIndex::onScanFinished);

    // DownloadManager хранит выбранную папку в этом же ключе.
    QString saved =
        QSettings().value(QStringLiteral("downloads/folder")).toString().trimmed();
#ifndef Q_OS_ANDROID
    if (!saved.isEmpty() && !QDir(saved).exists())
        saved.clear();
#endif
    if (!saved.isEmpty()) {
        m_folder = saved;
        refresh();
    }
}

void DownloadedFolderIndex::setFolder(const QString &folder)
{
    const QString trimmed = folder.trimmed();
    if (m_folder == trimmed)
        return;

    m_folder = trimmed;

    QSettings settings;
    if (trimmed.isEmpty())
        settings.remove(QStringLiteral("downloads/folder"));
    else
        settings.setValue(QStringLiteral("downloads/folder"), trimmed);

    emit folderChanged();
    refresh();
}

void DownloadedFolderIndex::refresh()
{
    if (m_scanning) {
        // Скан уже идёт: не запускаем второй параллельно, но после него
        // обязательно пересканируем ещё раз (файл мог появиться только что).
        m_rescanQueued = true;
        return;
    }

    if (m_folder.isEmpty()) {
        m_rescanQueued = false;
        if (!m_keys.isEmpty() || !m_files.isEmpty()) {
            m_keys.clear();
            m_files.clear();
            ++m_version;
            emit indexChanged();
        }
        return;
    }

    const QString folder = m_folder;
    setScanning(true);
    m_scanWatcher.setFuture(
        QtConcurrent::run([folder]() { return scanFolder(folder); }));
}

bool DownloadedFolderIndex::isDownloaded(const QString &title,
                                         const QString &artist) const
{
    const QString key = keyForTrack(title, artist);
    return !key.isEmpty() && m_keys.contains(key);
}

QString DownloadedFolderIndex::normalizeText(const QString &text)
{
    QString result = text.trimmed().toCaseFolded();

    // Те же запрещённые символы, что вырезает DownloadManager::sanitizeFileName.
    const QString invalid = QStringLiteral("<>:\"/\\|?*");
    for (int i = 0; i < result.size(); ++i) {
        const QChar ch = result.at(i);
        if (ch.unicode() < 0x20 || invalid.contains(ch))
            result[i] = QLatin1Char(' ');
    }

    result.replace(QRegularExpression(QStringLiteral("\\s+")),
                   QStringLiteral(" "));
    return result.trimmed();
}

QString DownloadedFolderIndex::keyForTrack(const QString &title,
                                           const QString &artist)
{
    const QString normalizedArtist = normalizeText(artist);
    const QString normalizedTitle = normalizeText(title);
    if (normalizedArtist.isEmpty())
        return normalizedTitle;
    if (normalizedTitle.isEmpty())
        return normalizedArtist;
    return normalizedArtist + QStringLiteral(" - ") + normalizedTitle;
}

QString DownloadedFolderIndex::keyForFileName(const QString &fileName)
{
    // «Исполнитель - Название (2).mp3» -> «исполнитель - название».
    // « (2)» добавляет DownloadManager, когда такой файл уже существует.
    QString base = QFileInfo(fileName).completeBaseName();
    static const QRegularExpression duplicateSuffix(
        QStringLiteral("\\s*\\(\\d+\\)$"));
    base.remove(duplicateSuffix);
    return normalizeText(base);
}

QStringList DownloadedFolderIndex::scanFolder(const QString &folder)
{
    QStringList names;

#ifdef Q_OS_ANDROID
    if (!folder.startsWith(QStringLiteral("content://"), Qt::CaseInsensitive))
        return names;

    const QJniObject context =
        QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return names;

    QJniEnvironment env;
    const QJniObject uri = QJniObject::fromString(folder);
    const QJniObject entries = QJniObject::callStaticObjectMethod(
        "org/somesic/SafScanner", "listAudioFiles",
        "(Landroid/content/Context;Ljava/lang/String;)[Ljava/lang/String;",
        context.object(), uri.object());

    if (env.checkAndClearExceptions())
        qWarning("DownloadedFolderIndex: exception while listing audio files");
    if (!entries.isValid()) {
        qWarning("DownloadedFolderIndex: SafScanner.listAudioFiles failed");
        return names;
    }

    // Каждый документ — четыре строки: URI, имя, размер, дата изменения.
    // Для сопоставления нужно только имя.
    const jobjectArray array = entries.object<jobjectArray>();
    const jsize count = env->GetArrayLength(array);
    for (jsize i = 0; i + 3 < count; i += 4) {
        const auto value =
            static_cast<jstring>(env->GetObjectArrayElement(array, i + 1));
        const QString name = QJniObject::fromLocalRef(value).toString();
        if (!name.isEmpty())
            names.append(name);
    }
#else
    const QStringList suffixes = {QStringLiteral("mp3"),  QStringLiteral("m4a"),
                                  QStringLiteral("flac"), QStringLiteral("ogg"),
                                  QStringLiteral("opus"), QStringLiteral("wav"),
                                  QStringLiteral("aac")};

    QDirIterator it(folder, QDir::Files | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (!suffixes.contains(suffix))
            continue;
        names.append(QFileInfo(path).fileName());
    }
#endif

    return names;
}

void DownloadedFolderIndex::setScanning(bool scanning)
{
    if (m_scanning == scanning)
        return;

    m_scanning = scanning;
    emit scanningChanged();
}

void DownloadedFolderIndex::onScanFinished()
{
    m_files = m_scanWatcher.result();
    m_files.sort(Qt::CaseInsensitive);

    m_keys.clear();
    m_keys.reserve(m_files.size());
    for (const QString &name : m_files) {
        const QString key = keyForFileName(name);
        if (!key.isEmpty())
            m_keys.insert(key);
    }

    setScanning(false);
    ++m_version;
    emit indexChanged();

    if (m_rescanQueued) {
        m_rescanQueued = false;
        refresh();
    }
}
