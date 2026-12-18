#pragma once

#include <QDate>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

class ListeningStats : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int installYear READ installYear NOTIFY installYearChanged)

public:
    explicit ListeningStats(QObject *parent = nullptr);
    ~ListeningStats() override;

    int installYear() const { return m_installDate.isValid() ? m_installDate.year() : 0; }

    // Стабильный ключ трека для статистики. Для SoundCloud ссылки на медиа
    // подписываются и меняются при каждой загрузке, поэтому ключ строится по
    // числовому id трека (из refreshSource или из API-URL). Для локальных
    // файлов ключом остаётся путь.
    static QString trackKey(const QString &source,
                            const QString &refreshSource = QString());

    // Начало воспроизведения трека: счётчик прослушиваний +1.
    void recordPlay(const QString &source, const QString &title,
                    const QString &artist,
                    const QString &refreshSource = QString());
    // Фактически прослушанное время (складывается с прошлыми значениями).
    void addListeningTime(const QString &source, qint64 milliseconds,
                          const QString &refreshSource = QString());

    // Немедленная запись, если есть несохранённые изменения.
    void saveNow();

    // Годы, доступные для выбора: с года установки приложения по текущий.
    Q_INVOKABLE QVariantList availableYears() const;
    // Агрегированная статистика за конкретный год.
    Q_INVOKABLE QVariantMap yearStatistics(int year) const;
    // Статистика за всё время (та же структура, что и за год).
    Q_INVOKABLE QVariantMap overallStatistics() const;
    // Полный сброс накопленной статистики (год установки сохраняется).
    Q_INVOKABLE void reset();

signals:
    void installYearChanged();
    void changed();

private:
        struct SongStat
    {
        QString title;
        QString artist;
        qint64 plays = 0;
        qint64 milliseconds = 0;
        // Source kind: soundcloud/vk/spotify/local/remote.
        QString sourceKind;
        // Backward-compat flag.
        bool soundCloud = false;
    };

    void load();
    void markDirty();
    static QString storageFilePath();
    static bool isSoundCloudKey(const QString &key);
    static QString extractSoundCloudTrackId(const QString &url);
    static QString sourceKindForKey(const QString &key, const QString &source = QString());
    QVariantMap summarize(const QVector<const SongStat *> &songs, int year) const;

    QHash<int, QHash<QString, SongStat>> m_years;
    QDate m_installDate;
    QTimer m_saveTimer;
    bool m_dirty = false;
};
