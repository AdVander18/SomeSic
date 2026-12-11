#pragma once

#include <QDate>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

class ListeningStats : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int installYear READ installYear NOTIFY installYearChanged)

public:
    explicit ListeningStats(QObject *parent = nullptr);
    ~ListeningStats() override;

    int installYear() const { return m_installDate.isValid() ? m_installDate.year() : 0; }

    // Начало воспроизведения трека: счётчик прослушиваний +1.
    void recordPlay(const QString &source, const QString &title,
                    const QString &artist);
    // Фактически прослушанное время (складывается с прошлыми значениями).
    void addListeningTime(const QString &source, qint64 milliseconds);

    // Немедленная запись, если есть несохранённые изменения.
    void saveNow();

    // Годы, доступные для выбора: с года установки приложения по текущий.
    Q_INVOKABLE QVariantList availableYears() const;
    // Агрегированная статистика за конкретный год.
    Q_INVOKABLE QVariantMap yearStatistics(int year) const;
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
    };

    void load();
    void markDirty();
    static QString storageFilePath();

    QHash<int, QHash<QString, SongStat>> m_years;
    QDate m_installDate;
    QTimer m_saveTimer;
    bool m_dirty = false;
};
