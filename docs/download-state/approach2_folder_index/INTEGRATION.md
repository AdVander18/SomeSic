# Вариант 2: индекс папки загрузок — подключение

Файлы: `downloadedfolderindex.h`, `downloadedfolderindex.cpp`.
Нужны QtCore, QtConcurrent (уже подключён в проекте) и на Android —
`SafScanner` из `android/src/org/somesic/SafScanner.java` (уже есть).
В основной сборке файлы не участвуют.

## 1. Скопировать файлы

Положить `downloadedfolderindex.h/.cpp` в корень проекта.

## 2. Добавить в CMakeLists.txt

В список исходников `qt_add_executable(appSomeSic ...)`:

```cmake
    downloadedfolderindex.h
    downloadedfolderindex.cpp
```

`Qt6::Concurrent` уже linked, менять `find_package`/`target_link_libraries`
не нужно.

## 3. Создать индекс в main.cpp

```cpp
#include "downloadedfolderindex.h"
```

После `DownloadManager downloader;`:

```cpp
    // Индекс папки загрузок (вариант 2). Папку берёт из QSettings
    // («downloads/folder») и сразу сканирует её в фоновом потоке.
    DownloadedFolderIndex folderIndex;
    QObject::connect(&downloader, &DownloadManager::downloadFolderChanged,
                     &folderIndex, [&downloader, &folderIndex]() {
                         folderIndex.setFolder(downloader.downloadFolder());
                     });
```

И рядом с остальными `setContextProperty`:

```cpp
    engine.rootContext()->setContextProperty(QStringLiteral("folderIndex"),
                                             &folderIndex);
```

Порядок важен: `downloader` должен быть создан раньше — оба читают один и
тот же ключ `QSettings`.

Обновлять папку при смене можно и напрямую в QML (см. шаг 5), тогда
`QObject::connect` в `main.cpp` не нужен.

## 4. Заменить привязку кнопки в Main.qml

В делегате `songDelegate` заменить кнопку загрузки на содержимое
`qml-download-button.qml`. Ключевой фрагмент:

```qml
    readonly property bool downloaded:
        folderIndex.version >= 0
        && folderIndex.isDownloaded(songDelegate.title, songDelegate.artist)
```

Чтение `folderIndex.version` обязательно: без него QML не создаст
зависимость и после фонового сканирования биндинг не пересчитается.

## 5. Обновлять индекс при смене папки и после скачивания

В корне `ApplicationWindow` (или рядом с карточкой загрузок):

```qml
    Connections {
        target: downloader

        function onDownloadFolderChanged() {
            // Пользователь выбрал другую папку — сразу строим новый индекс.
            folderIndex.setFolder(downloader.downloadFolder)
        }

        function onDownloadsChanged() {
            // Сигнал приходит при старте и завершении загрузки.
            // Скан дешёвый: имена файлов, без чтения тегов.
            folderIndex.refresh()
        }
    }
```

`DownloadedFolderIndex::refresh()` не запускает второй скан параллельно:
если скан уже идёт, он запомнит запрос и повторит его после завершения.

Пересканировать вручную можно кнопкой:

```qml
    Button {
        text: qsTr("Обновить список скачанного")
        enabled: !folderIndex.scanning
        onClicked: folderIndex.refresh()
    }
```

## 6. Android: какие файлы видит скан

`SafScanner.listAudioFiles` возвращает `mp3`, `flac`, `m4a` — это совпадает
с типичными результатами загрузок. Если появятся `ogg/opus/wav`, добавить их
в фильтр в `android/src/org/somesic/SafScanner.java` (метод `walk`):

```java
if (lowerName.endsWith(".mp3") || lowerName.endsWith(".flac")
        || lowerName.endsWith(".m4a") || lowerName.endsWith(".ogg")
        || lowerName.endsWith(".opus") || lowerName.endsWith(".wav")) {
```

## 7. Гибрид с вариантом 1 (необязательно)

Если реестр уже используется, индекс папки можно применить как «сверку»
после переустановки/потери истории. Кнопка «Сверить с папкой загрузок»
запускает `folderIndex.refresh()`, а после `onIndexChanged` (или по таймеру
после `folderIndex.scanning == false`) переносит найденные имена в реестр.
Готового кода здесь нет специально: для сверки нужны те же title/artist,
что и в выдаче поиска, а восстановить их из одного имени файла можно только
разбором «Исполнитель - Название»:

```cpp
// Только для формата «Исполнитель - Название.ext».
const QString base = QFileInfo(fileName).completeBaseName();
const int separator = base.indexOf(QStringLiteral(" - "));
if (separator > 0) {
    const QString artist = base.left(separator);
    const QString title = base.mid(separator + 3);
    // registry.markDownloaded(DownloadRegistry::keyFromSource(...), title, artist);
}
```

Для настоящей сверки с SoundCloud нужен числовой id, которого в имени файла
нет: придётся либо искать трек в API повторно, либо сверять только пары
«исполнитель + название» и считать это приблизительной проверкой.

## Ограничения

- Совпадение идёт по имени файла, а не по id: два разных трека с одинаковыми
  «Исполнитель - Название» неразличимы.
- Если пользователь переименовал файл (или в названии были символы, которые
  `sanitizeFileName` заменил), совпадение может не найтись.
- `DownloadManager::sanitizeFileName` обрезает каждую часть имени до 90
  символов; у очень длинных названий ключ из имени файла и ключ из данных
  трека могут отличаться.
- Индекс ничего не хранит: после перезапуска он строится заново (это плюс —
  всегда соответствует реальной папке, и минус — на Android скан повторяется).
- Если SAF-провайдер не ответит, скан вернёт пустой список, и все отметки
  пропадут до следующего успешного сканирования. Это сознательный выбор в
  пользу «файла нет»: иначе удалённые треки нельзя было бы скачать снова.
- При смене папки индекс полностью перестраивается (старые файлы больше
  не учитываются).
