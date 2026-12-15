// Кнопка загрузки в делегате результата поиска SoundCloud.
// Вариант 1: сравнение со списком скачанных ключей из DownloadRegistry.
//
// Требования к контексту:
//   downloader       — DownloadManager (уже есть);
//   downloadRegistry — DownloadRegistry (см. INTEGRATION.md);
//   songDelegate     — корень ItemDelegate, у него есть роли модели
//                      title/artist/source/refreshSource/downloadSource/downloadKey.
ToolButton {
    visible: window.soundCloudSearchActive

    // Стабильный ключ трека. У SoundCloud это «soundcloud:<id>» из
    // Song.downloadKey, у локальных файлов — путь в source.
    readonly property string trackKey:
        songDelegate.downloadKey.length > 0 ? songDelegate.downloadKey
                                            : songDelegate.source

    readonly property bool downloading:
        downloader.downloadingKeys.indexOf(trackKey) !== -1
    readonly property bool downloaded:
        downloadRegistry.downloadedKeys.indexOf(trackKey) !== -1

    // ⏳ — идёт загрузка, ✓ — уже скачано (приглушённая, повторно нельзя),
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
