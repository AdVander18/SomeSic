#pragma once

#include <QFutureWatcher>
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include "songmodel.h"

class MusicLibrary : public QObject
{
    Q_OBJECT
    Q_PROPERTY(SongModel *songs READ songs CONSTANT)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)

public:
    explicit MusicLibrary(QObject *parent = nullptr);
    ~MusicLibrary() override;

    SongModel *songs() { return &m_songs; }
    const QVector<Song> &songList() const { return m_songs.songs(); }
    bool scanning() const { return m_scanning; }
    QString statusText() const { return m_statusText; }

    Q_INVOKABLE void chooseFolder();
    // Повторное сканирование последней папки (если она ещё известна).
    Q_INVOKABLE void rescan();

    // Статистика вычисляется по запросу (при открытии экрана),
    // а не на каждое изменение модели — так UI остаётся отзывчивым
    // на больших библиотеках и на Android.
    Q_INVOKABLE QVariantMap statistics() const;

#ifdef Q_OS_ANDROID
    static void handleAndroidFolderPicked(const QString &treeUri);
#endif

signals:
    void scanningChanged();
    void statusTextChanged();
    void songsChanged();

private:
    void startScan(const QString &location);
    void onScanFinished();
    void setScanning(bool scanning);
    void setStatusText(const QString &text);

    void loadLibrary();
    void saveLibrary() const;
    static QString libraryFilePath();

    static QVector<Song> scanLocalFolder(const QString &folder);
    static Song readLocalFile(const QString &path);
    static Song readMemoryFile(const QByteArray &data, const QString &fallbackTitle,
                               const QString &source);

#ifdef Q_OS_ANDROID
    static QVector<Song> scanAndroidTree(const QString &treeUri);
#endif

    SongModel m_songs;
    QFutureWatcher<QVector<Song>> m_scanWatcher;
    bool m_scanning = false;
    QString m_statusText;
    QString m_lastLocation;

    static MusicLibrary *s_instance;
};