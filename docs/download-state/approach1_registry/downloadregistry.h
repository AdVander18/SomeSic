#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

// Вариант 1: отдельный реестр скачанных треков.
//
// Автономный класс, зависимость только QtCore. Готов к копированию в проект.
//
// Ключ трека стабилен и не зависит от подписанных ссылок CDN:
//   * SoundCloud  — «soundcloud:<числовой id>» (id берётся из locator-ссылки);
//   * локальный  — путь к файлу.
// Данные лежат в JSON в каталоге данных приложения, запись атомарная
// (QSaveFile), поэтому отметка переживает перезапуск и внезапное закрытие.
class DownloadRegistry : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QStringList downloadedKeys READ downloadedKeys NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)

public:
    explicit DownloadRegistry(QObject *parent = nullptr);
    ~DownloadRegistry() override;

    QStringList downloadedKeys() const;
    int count() const;

    Q_INVOKABLE bool isDownloaded(const QString &key) const;

    // Запомнить успешно скачанный трек. path может быть пустым, если итоговый
    // путь неизвестен (на Android это content://-URI, который создаёт SAF).
    Q_INVOKABLE void markDownloaded(const QString &key, const QString &title,
                                    const QString &artist,
                                    const QString &path = QString());

    // Удалить одну отметку или всю историю.
    Q_INVOKABLE void forget(const QString &key);
    Q_INVOKABLE void clear();

    // Перечитать файл с диска (например, после ручного редактирования).
    Q_INVOKABLE void reload();

    // Стабильный ключ по ссылкам трека. Порядок поиска id:
    // refreshSource -> source -> downloadSource. Если id не нашёлся, но ссылка
    // сетевая, возвращается «soundcloud-url:<url без query>»; локальный путь
    // возвращается как есть.
    static QString keyFromSource(const QString &source,
                                 const QString &refreshSource = QString(),
                                 const QString &downloadSource = QString());

    // Тот же ключ, но вызываемый из QML (удобно, если в модели нет
    // готового поля downloadKey).
    Q_INVOKABLE QString keyFor(const QString &source,
                               const QString &refreshSource = QString(),
                               const QString &downloadSource = QString()) const;

    static QString storageFilePath();

signals:
    void changed();

private:
    struct Entry
    {
        QString title;
        QString artist;
        QString path;
        QString savedAt;
    };

    void load();
    void save() const;

    QHash<QString, Entry> m_entries;
};
