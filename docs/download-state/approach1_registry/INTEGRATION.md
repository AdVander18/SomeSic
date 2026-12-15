# Вариант 1: реестр скачанных треков — подключение

Файлы: `downloadregistry.h`, `downloadregistry.cpp`. Зависимость — только
QtCore. В основной сборке они не участвуют.

## 1. Скопировать файлы

Положить `downloadregistry.h/.cpp` в корень проекта (рядом с остальными
`.h/.cpp`).

## 2. Добавить в CMakeLists.txt

В список исходников `qt_add_executable(appSomeSic ...)`:

```cmake
    downloadregistry.h
    downloadregistry.cpp
```

Других изменений в CMake не нужно.

## 3. Создать реестр в main.cpp

```cpp
#include "downloadregistry.h"
```

После `DownloadManager downloader;`:

```cpp
    // Постоянная история скачанного (вариант 1).
    DownloadRegistry downloadRegistry;
    QObject::connect(
        &downloader, &DownloadManager::downloadFinished, &downloadRegistry,
        [&downloadRegistry](const QString &key, const QString &title,
                            const QString &artist) {
            downloadRegistry.markDownloaded(key, title, artist);
        });
```

И рядом с остальными `setContextProperty`:

```cpp
    engine.rootContext()->setContextProperty(QStringLiteral("downloadRegistry"),
                                             &downloadRegistry);
```

## 4. Сообщать реестру об успешном скачивании

`DownloadManager` ничего не знает о реестре, поэтому добавить в
`downloadmanager.h` новый сигнал (в блок `signals:`):

```cpp
    // Трек успешно сохранён: key — стабильный Song.downloadKey.
    void downloadFinished(const QString &key, const QString &title,
                          const QString &artist);
```

И в `DownloadManager::succeedJob()` перед `destroyJob(job)`:

```cpp
    emit downloadFinished(job->key, job->title, job->artist);
```

Контекст `succeedJob`:

```cpp
void DownloadManager::succeedJob(Job *job)
{
    m_lastMessage = tr("Скачано: %1").arg(job->title);
    setErrorText({});
    markDownloaded(job->key);                       // облегчённая история (если уже есть)
    emit downloadFinished(job->key, job->title, job->artist);
    destroyJob(job);
}
```

## 5. Заменить привязку кнопки в Main.qml

В делегате `songDelegate` заменить кнопку загрузки на содержимое
`qml-download-button.qml`. Ключевая разница с облегчённой версией:

```qml
readonly property bool downloaded:
    downloadRegistry.downloadedKeys.indexOf(trackKey) !== -1
```

## 6. Кнопка сброса истории

Если в карточке «Загрузки из SoundCloud» есть кнопка сброса, заменить вызов
`downloader.clearDownloadedHistory()` на:

```qml
onClicked: downloadRegistry.clear()
```

Счётчик в той же карточке тоже перевести на реестр:

```qml
text: qsTr("Уже скачано треков: %1").arg(downloadRegistry.count)
```

Облегчённую историю (`downloader.downloadedKeys`) после этого можно не
удалять: она останется как быстрый кэш. Если она больше не нужна, убрать
`Q_PROPERTY(downloadedKeys)`, `markDownloaded()`/`loadDownloadedHistory()`
и вызовы из `succeedJob`, а в `DownloadManager::downloadSong()` оставить
только расчёт `key` для защиты от повторного запуска.

## 7. Перенос старых отметок (необязательно)

Если облегчённая история уже накопила ключи в `QSettings`, их можно один раз
перенести:

```cpp
    const QStringList legacy =
        QSettings().value(QStringLiteral("downloads/completed")).toStringList();
    for (const QString &key : legacy)
        downloadRegistry.markDownloaded(key, {}, {});
```

## Ограничения

- Реестр помнит факт скачивания, а не наличие файла: если файл удалили
  вручную, трек останется «уже скачано» до сброса истории или `forget(key)`.
- Ключ SoundCloud строится по числовому id. Если SoundCloud когда-нибудь
  сменит формат ссылок, старые ключи перестанут совпадать (историю можно
  очистить).
- При смене папки загрузок старые отметки сохраняются: для другой папки
  можно завести отдельный файл реестра или очищать историю.
