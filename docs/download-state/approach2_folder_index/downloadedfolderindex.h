#pragma once

#include <QFutureWatcher>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

// Вариант 2: индекс папки загрузок.
//
// Автономный класс: ничего не хранит на диске, а при запуске и по запросу
// сканирует папку загрузок и запоминает имена аудиофайлов. Скачанные треки
// называются «Исполнитель - Название.ext» (так их создаёт DownloadManager),
// поэтому имя файла сравнивается с парой «исполнитель + название» из
// результата поиска. Теги не читаются — это делает скан дешёвым даже на
// Android, где папка открыта через SAF.
//
// Windows: обход QDirIterator в фоновом потоке.
// Android: SafScanner.listAudioFiles (URI + display name) в фоновом потоке.
class DownloadedFolderIndex : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString folder READ folder NOTIFY folderChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    // Растёт после каждого завершённого сканирования. QML-биндинг должен
    // прочитать это свойство, чтобы пересчитаться, когда скан закончится.
    Q_PROPERTY(int version READ version NOTIFY indexChanged)
    Q_PROPERTY(QStringList downloadedFiles READ downloadedFiles NOTIFY indexChanged)

public:
    explicit DownloadedFolderIndex(QObject *parent = nullptr);

    QString folder() const { return m_folder; }
    bool scanning() const { return m_scanning; }
    int version() const { return m_version; }
    QStringList downloadedFiles() const { return m_files; }

    // Сменить папку и сразу запустить скан. Ключ QSettings «downloads/folder»
    // тот же, что у DownloadManager, поэтому папка подхватывается автоматически.
    Q_INVOKABLE void setFolder(const QString &folder);

    // Пересканировать текущую папку (например, после скачивания трека).
    Q_INVOKABLE void refresh();

    // Есть ли в папке файл для этой пары исполнитель/название.
    Q_INVOKABLE bool isDownloaded(const QString &title,
                                  const QString &artist) const;

    // Приведение к общему виду: регистр, запрещённые в именах символы,
    // повторные пробелы. Те же правила применяет DownloadManager при
    // сохранении файла.
    static QString normalizeText(const QString &text);

    // Ключ по данным трека и по имени файла должен получаться одинаковым.
    static QString keyForTrack(const QString &title, const QString &artist);
    static QString keyForFileName(const QString &fileName);

signals:
    void folderChanged();
    void scanningChanged();
    void indexChanged();

private:
    static QStringList scanFolder(const QString &folder);

    void setScanning(bool scanning);
    void onScanFinished();

    QString m_folder;
    bool m_scanning = false;
    // Запрос на повторный скан, пришедший во время текущего сканирования.
    bool m_rescanQueued = false;
    int m_version = 0;
    QSet<QString> m_keys;
    QStringList m_files;
    QFutureWatcher<QStringList> m_scanWatcher;
};
