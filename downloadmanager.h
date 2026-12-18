#pragma once

#include <QFile>
#include <QFutureWatcher>
#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

class QNetworkReply;

// Сохраняет треки SoundCloud в локальную папку, выбранную пользователем.
// Поддерживает два пути: прямой progressive-файл (MP3) и HLS-поток
// (фрагменты AAC/MP4 собираются в один файл). На Windows папка — обычный
// путь в файловой системе, на Android — дерево Storage Access Framework.
class DownloadManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString downloadFolder READ downloadFolder NOTIFY downloadFolderChanged)
    Q_PROPERTY(QString folderLabel READ folderLabel NOTIFY downloadFolderChanged)
    Q_PROPERTY(bool hasFolder READ hasFolder NOTIFY downloadFolderChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    // Стабильные ключи (Song.downloadKey) треков, которые скачиваются сейчас.
    Q_PROPERTY(QStringList downloadingKeys READ downloadingKeys NOTIFY downloadsChanged)
    Q_PROPERTY(int activeDownloads READ activeDownloads NOTIFY downloadsChanged)
    // Стабильные ключи треков из истории приложения. Для кнопки «уже
    // скачано» в QML используется isDownloaded(): он учитывает ещё и файлы
    // в папке загрузок, о которых история ничего не знает.
    Q_PROPERTY(QStringList downloadedKeys READ downloadedKeys NOTIFY downloadedKeysChanged)
    // Сколько треков уже есть: история приложения плюс найденные в папке
    // загрузок файлы, о которых история ничего не знает.
    Q_PROPERTY(int downloadedCount READ downloadedCount NOTIFY downloadedStateChanged)
    // Идёт ли сейчас сверка с папкой загрузок.
    Q_PROPERTY(bool indexScanning READ indexScanning NOTIFY indexScanningChanged)
    // Растёт после каждой сверки с папкой. QML читает это свойство, чтобы
    // биндинг кнопки пересчитался, когда скан закончится.
    Q_PROPERTY(int indexVersion READ indexVersion NOTIFY indexChanged)

public:
    explicit DownloadManager(QObject *parent = nullptr);
    ~DownloadManager() override;

    QString downloadFolder() const { return m_folder; }
    QString folderLabel() const;
    bool hasFolder() const { return !m_folder.isEmpty(); }
    QString statusText() const { return m_statusText; }
    QString errorText() const { return m_errorText; }
    QStringList downloadingKeys() const;
    QStringList downloadedKeys() const;
    int downloadedCount() const;
    bool indexScanning() const { return m_indexScanning; }
    int indexVersion() const { return m_indexVersion; }
    int activeDownloads() const;

    // Уже сохранён ли трек: точная история по ключу SoundCloud или файл
    // «Исполнитель - Название» в папке загрузок. Второе условие нужно для
    // песен, скачанных до появления истории (или после её сброса).
    Q_INVOKABLE bool isDownloaded(const QString &key, const QString &title,
                                  const QString &artist) const;

    // Открывает системный диалог выбора папки (на Android — SAF).
    Q_INVOKABLE void chooseDownloadFolder();
    // Пересверить папку загрузок (например, после того как пользователь
    // добавил в неё файлы сторонним менеджером).
    Q_INVOKABLE void refreshDownloadIndex();

    // Скачивает трек. downloadKey — стабильный ключ (Song.downloadKey),
    // не зависящий от подписанных ссылок CDN. Если он пуст, ключ выводится
    // из ссылок (так работают локальные и SoundCloud-треки).
    // Если папка ещё не выбрана, сначала предлагает её выбрать и только
    // затем начинает загрузку.
    Q_INVOKABLE void downloadSong(const QString &title, const QString &artist,
                                  const QString &source, const QString &refreshSource,
                                  const QString &downloadSource,
                                  const QString &downloadKey = QString());
    // Забыть историю скачиваний. Треки, которых нет в папке, снова станут
    // доступны для загрузки; реально лежащие в папке файлы по-прежнему
    // считаются скачанными (их видно при сверке).
    Q_INVOKABLE void clearDownloadedHistory();

#ifdef Q_OS_ANDROID
    static void handleAndroidFolderPicked(const QString &treeUri);
#endif

signals:
    void downloadFolderChanged();
    void statusTextChanged();
    void errorTextChanged();
    void downloadsChanged();
    void downloadedKeysChanged();
    void downloadedStateChanged();
    void indexScanningChanged();
    void indexChanged();

private:
    struct Job {
        qint64 id = 0;
        QString key;             // стабильный ключ трека (Song.downloadKey) для UI и защиты от дублей
        QString title;
        QString artist;
        QString baseName;        // «Исполнитель - Название», уже без запрещённых символов
        QString savedPath;       // итоговый путь (на Android — content://-URI)
        QString folder;          // папка на диске (пусто на Android)
        QString treeUri;         // дерево SAF (только Android)
        QString partPath;        // временный файл до полного скачивания
        QString extension;       // определяется по ответу сервера
        QByteArray buffer;       // накопленное тело JSON/m3u8 между readyRead
        QFile file;
        QNetworkReply *reply = nullptr;
        QVector<QUrl> segments;  // HLS-фрагменты (первым идёт init-сегмент)
        int segmentIndex = 0;
        qint64 bytes = 0;
        qint64 total = 0;
        bool streaming = false;  // пишем прямой аудио-поток в файл
        bool hls = false;        // собираем HLS-фрагменты
        bool saving = false;     // копируем готовый файл в выбранную папку
    };

    void setFolder(const QString &folder);
    void setStatusText(const QString &text);
    void setErrorText(const QString &text);
    void updateProgressStatus();

    // Итог фоновой сверки с папкой загрузок: нормализованные имена файлов и
    // числовые SoundCloud-id, которые встречаются в именах старых загрузок
    // («Artist_-_Title_49163457.mp3»).
    struct FolderIndex
    {
        QSet<QString> names;
        QSet<QString> trackIds;
    };

    // Отметка «трек уже скачан»: ключ стабилен, поэтому переживает смену
    // подписанных ссылок CDN и перезапуск приложения. Кроме истории по ключу
    // приложение сверяется с именами файлов в папке загрузок — так видны
    // треки, скачанные до появления истории.
    void loadDownloadedHistory();
    void saveDownloadedHistory() const;
    void markDownloaded(const QString &key, const QString &title,
                        const QString &artist, const QString &path = QString());
    void setIndexScanning(bool scanning);
    void onIndexScanFinished();
    static FolderIndex scanDownloadFolder(const QString &folder);
    // Ключ из пары «исполнитель + название» по тем же правилам, по которым
    // DownloadManager формирует имя файла.
    static QString trackNameKey(const QString &title, const QString &artist);
    // Ключ по имени файла: без расширения, без суффикса « (2)», без учёта
    // регистра и запрещённых символов.
    static QString fileNameKey(const QString &fileName);
    // Числовой SoundCloud-id из ключа «soundcloud:<id>» или из хвоста имени
    // файла старых загрузок («Artist_-_Title_49163457.mp3»). Пусто, если id
    // в строке нет.
    static QString trackIdFromKey(const QString &key);
    static QString trackIdFromFileName(const QString &fileName);

    void startPendingDownload();
    void startJob(const QString &title, const QString &artist, const QString &source,
                  const QString &locator);
    Job *jobById(qint64 id) const;
    void requestLocator(qint64 id, const QString &url, int depth);
    bool beginDirectDownload(Job *job, const QString &contentType, const QUrl &url);
    void handlePlaylist(Job *job, const QUrl &baseUrl, const QString &text, int depth);
    void requestSegment(qint64 id);
    bool writeBytes(Job *job, const QByteArray &data);
    void finishStreaming(Job *job);
    void finishHls(Job *job);
    void completeJob(Job *job);
    void completeOnDesktop(Job *job);
#ifdef Q_OS_ANDROID
    void completeOnAndroid(Job *job);
#endif
    void succeedJob(Job *job);
    void failJob(Job *job, const QString &message);
    void destroyJob(Job *job);

    static QString tempPartPath(qint64 id);
    static QString uniqueFilePath(const QString &folder, const QString &baseName,
                                  const QString &suffix);
    static QString sanitizeFileName(const QString &text);
    static QString extensionFor(const QString &contentType, const QUrl &url);
    static QString mimeTypeForExtension(const QString &extension);
    static bool looksLikeAudio(const QString &contentType, const QUrl &url);

    QNetworkAccessManager m_network;
    QHash<qint64, Job *> m_jobs;
    qint64 m_nextId = 1;
    QString m_folder;
    QString m_statusText;
    QString m_errorText;
    QString m_lastMessage;
    // История успешно сохранённых треков: стабильный ключ -> данные записи.
    struct DownloadEntry
    {
        QString title;
        QString artist;
        QString path;
        QString savedAt;
    };
    QHash<QString, DownloadEntry> m_downloadedEntries;
    // Нормализованные имена файлов «Исполнитель - Название», найденные в
    // папке загрузок. Пустая папка — пустой набор.
    QSet<QString> m_folderNameKeys;
    // SoundCloud-id из имён старых загрузок — точное совпадение с ключом
    // трека, даже если исполнитель и название в файле записаны иначе.
    QSet<QString> m_folderTrackIds;
    QFutureWatcher<FolderIndex> m_indexWatcher;
    bool m_indexScanning = false;
    bool m_indexRescanQueued = false;
    int m_indexVersion = 0;

    // Запрос, ожидающий асинхронного выбора папки на Android.
    bool m_pendingValid = false;
    QString m_pendingTitle;
    QString m_pendingArtist;
    QString m_pendingSource;
    QString m_pendingRefresh;
    QString m_pendingDownload;
    QString m_pendingKey;

    static DownloadManager *s_instance;
};
