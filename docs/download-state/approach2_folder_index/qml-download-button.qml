// Кнопка загрузки в делегате результата поиска SoundCloud.
// Вариант 2: сравнение с индексом имён файлов в папке загрузок.
//
// Требования к контексту:
//   downloader   — DownloadManager (уже есть);
//   folderIndex  — DownloadedFolderIndex (см. INTEGRATION.md);
//   songDelegate — корень ItemDelegate с ролями
//                  title/artist/source/refreshSource/downloadSource.
ToolButton {
    visible: window.soundCloudSearchActive

    // Стабильный ключ трека: у SoundCloud — «soundcloud:<id>» из
    // Song.downloadKey, у локальных файлов — путь в source.
    readonly property string trackKey:
        songDelegate.downloadKey.length > 0 ? songDelegate.downloadKey
                                            : songDelegate.source

    readonly property bool downloading:
        downloader.downloadingKeys.indexOf(trackKey) !== -1

    readonly property bool downloaded:
        // Важно: version всегда >= 0, но его чтение создаёт зависимость
        // биндинга — без него QML не пересчитает кнопку после скана папки.
        folderIndex.version >= 0
        && folderIndex.isDownloaded(songDelegate.title, songDelegate.artist)

    // ⏳ — идёт загрузка, ✓ — файл уже есть в папке (повторно нельзя),
    // ⬇ — можно скачать.
    text: downloading ? "⏳" : (downloaded ? "✓" : "⬇")
    font.pixelSize: downloaded ? 18 : 14
    opacity: downloaded && !downloading ? 0.45 : 1.0
    enabled: !downloading && !downloaded
    palette.buttonText: songDelegate.highlighted
                        ? window.themeOnAccent
                        : window.themeText
    Layout.alignment: Qt.AlignVCenter

    onClicked: downloader.downloadSong(songDelegate.title,
                                       songDelegate.artist,
                                       songDelegate.source,
                                       songDelegate.refreshSource,
                                       songDelegate.downloadSource)

    ToolTip.visible: hovered && enabled
    ToolTip.delay: 500
    ToolTip.text: qsTr("Скачать трек")
    Accessible.name: downloaded ? qsTr("Уже скачано")
                                : (downloading ? qsTr("Скачивание")
                                               : qsTr("Скачать трек"))
}
