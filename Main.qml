import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: window
    width: 640
    height: 480
    minimumWidth: 320
    minimumHeight: 240
    visible: false
    title: qsTr("SomeSic")

    // Состояние выдвижной панели поиска.
    // ??+?'????? ??'>?? '??, ? ??'??? >'? (window.palette)
    //  ???>?????? ?>? ??'>???  ''????? ?? '>"??.
    readonly property bool darkTheme: Application.styleHints.colorScheme === Qt.ColorScheme.Dark

    readonly property color themeBackground: darkTheme ? "#14161a" : "#f4f5f7"
    readonly property color themeCard: darkTheme ? "#20242a" : "#ffffff"
    readonly property color themeBorder: darkTheme ? "#3a404a" : "#d7dbe1"
    readonly property color themeText: darkTheme ? "#eef1f5" : "#16181c"
    readonly property color themeMutedText: darkTheme ? "#a9b2be" : "#5c6472"
    readonly property color themeAccent: darkTheme ? "#6ea8fe" : "#255bd1"
    readonly property color themeOnAccent: darkTheme ? "#0e1420" : "#ffffff"
    readonly property color themeError: darkTheme ? "#ff9d90" : "#c0392b"

    color: themeBackground

    palette.window: themeBackground
    palette.windowText: themeText
    palette.base: darkTheme ? "#191d22" : "#ffffff"
    palette.alternateBase: darkTheme ? "#1b1f24" : "#eef0f3"
    palette.text: themeText
    palette.placeholderText: themeMutedText
    palette.button: darkTheme ? "#272c33" : "#e9ebef"
    palette.buttonText: themeText
    palette.brightText: "#ffffff"
    palette.highlight: themeAccent
    palette.highlightedText: themeOnAccent
    palette.light: darkTheme ? "#2b3139" : "#ffffff"
    palette.midlight: darkTheme ? "#2f353d" : "#e3e6eb"
    palette.mid: darkTheme ? "#8b93a1" : "#8b929e"
    palette.dark: darkTheme ? "#3f6cb5" : "#3b4250"
    palette.shadow: "#000000"
    palette.link: themeAccent
    palette.linkVisited: themeAccent
    palette.toolTipBase: themeCard
    palette.toolTipText: themeText

    // Состояние выдвижной панели поиска.
    // Startup loading overlay (real readiness milestones, no artificial delay).
    property real startupProgress: 0.12
    property bool startupDone: false

    function isStartupReady() {
        // Ready when library finished its initial work (or reported status),
        // or when we already have songs to show.
        if (library.songs && library.songs.totalCount > 0)
            return true
        return !library.scanning && library.statusText.length > 0
    }

    function updateStartupProgress() {
        if (startupDone)
            return
        let target = 0.2
        if (library.scanning)
            target = Math.max(target, 0.6)
        if (library.songs && library.songs.totalCount > 0)
            target = Math.max(target, 0.85)
        if (!library.scanning && library.statusText.length > 0)
            target = Math.max(target, 0.9)
        startupProgress = Math.max(startupProgress, target)
        if (isStartupReady())
            finishStartup()
    }

    function finishStartup() {
        if (startupDone)
            return
        startupProgress = 1.0
        startupHideTimer.restart()
    }

    Timer {
        id: startupKickTimer
        interval: 80
        repeat: false
        onTriggered: window.updateStartupProgress()
    }

    // Fallback so the overlay never gets stuck if no readiness signal arrives.
    Timer {
        id: startupFallbackTimer
        interval: 2500
        repeat: false
        onTriggered: window.finishStartup()
    }

    Timer {
        id: startupHideTimer
        interval: 220
        repeat: false
        onTriggered: window.startupDone = true
    }

    Connections {
        target: library
        function onScanningChanged() { window.updateStartupProgress() }
        function onSongsChanged() { window.updateStartupProgress() }
        function onStatusTextChanged() { window.updateStartupProgress() }
    }

    Component.onCompleted: {
        startupProgress = 0.35
        startupKickTimer.restart()
        startupFallbackTimer.restart()
    }

    property bool searchOpen: false

    // Состояние выдвижной панели поиска.
    property bool sourceListOpen: false

    // Состояние выдвижной панели поиска.
    property bool soundCloudSearchEnabled: false

    // Spotify search source (preview URLs, like VK/SC search/play/download).
    property bool spotifySearchEnabled: false

    // Состояние выдвижной панели поиска.
    property bool vkSearchEnabled: false

    // Состояние выдвижной панели поиска.
    readonly property bool searchQueryActive: searchField.text.trim().length > 0

    // Состояние выдвижной панели поиска.
    readonly property bool soundCloudSearchActive:
        soundCloudSearchEnabled && searchQueryActive

    readonly property bool spotifySearchActive:
        spotifySearchEnabled && searchQueryActive

    readonly property bool vkSearchActive: vkSearchEnabled && searchQueryActive

    // Состояние выдвижной панели поиска.
    readonly property bool remoteSearchActive:
        soundCloudSearchActive || spotifySearchActive || vkSearchActive

    // Состояние выдвижной панели поиска.
    readonly property var remoteSearchClient:
        vkSearchActive ? vkClient
                       : (spotifySearchActive ? spotifyClient : soundCloudClient)

    readonly property string remoteSearchName:
        vkSearchActive ? "Vk"
                       : (spotifySearchActive ? "Spotify" : "SoundCloud")

    // Состояние выдвижной панели поиска.
    ListModel {
        id: searchSourcesModel
        ListElement { sourceName: "SoundCloud"; isChecked: false; available: true }
        ListElement { sourceName: "Spotify"; isChecked: false; available: true }
        ListElement { sourceName: "Vk"; isChecked: false; available: true }
        ListElement { sourceName: "hitmos"; isChecked: false; available: false }
    }

    function formatTime(milliseconds) {
        const total = Math.max(0, Math.floor(milliseconds / 1000))
        const minutes = Math.floor(total / 60)
        const seconds = total % 60
        return minutes + ":" + (seconds < 10 ? "0" : "") + seconds
    }

    function formatDuration(milliseconds) {
        const totalMinutes = Math.floor(Math.max(0, milliseconds) / 60000)
        if (totalMinutes < 1)
            return qsTr("меньше минуты")
        const hours = Math.floor(totalMinutes / 60)
        const minutes = totalMinutes % 60
        if (hours > 0 && minutes > 0)
            return qsTr("%1 ч %2 мин").arg(hours).arg(minutes)
        if (hours > 0)
            return qsTr("%1 ч").arg(hours)
        return qsTr("%1 мин").arg(totalMinutes)
    }

    // Общая отрисовка иконок для круглых кнопок (поиск, источники, очередь,
    // статистика, настройки) — тот же язык линий, что у кнопок плеера.
    function paintRoundIcon(ctx, name, color) {
        ctx.reset()
        ctx.strokeStyle = color
        ctx.fillStyle = color
        ctx.lineWidth = 1.7
        ctx.lineCap = "round"
        ctx.lineJoin = "round"

        switch (name) {
        case "search":
            ctx.beginPath()
            ctx.arc(7.5, 7.5, 4.6, 0, Math.PI * 2)
            ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(11, 11)
            ctx.lineTo(15.5, 15.5)
            ctx.stroke()
            break
        case "settings":
            ctx.beginPath()
            for (let i = 0; i < 16; ++i) {
                const a = i * Math.PI / 8
                const r = (i % 2 === 0) ? 8 : 6.3
                const x = 9 + r * Math.cos(a)
                const y = 9 + r * Math.sin(a)
                if (i === 0) ctx.moveTo(x, y)
                else ctx.lineTo(x, y)
            }
            ctx.closePath()
            ctx.stroke()
            ctx.beginPath()
            ctx.arc(9, 9, 2.6, 0, Math.PI * 2)
            ctx.stroke()
            break
        case "stats":
            ctx.beginPath()
            ctx.moveTo(2, 16)
            ctx.lineTo(16, 16)
            ctx.stroke()
            ctx.fillRect(3.5, 10.5, 3, 4)
            ctx.fillRect(7.5, 6.5, 3, 8)
            ctx.fillRect(11.5, 3, 3, 11.5)
            break
        case "queue":
            ctx.beginPath()
            ctx.moveTo(3, 4)
            ctx.lineTo(16, 4)
            ctx.moveTo(3, 8.5)
            ctx.lineTo(16, 8.5)
            ctx.moveTo(3, 13)
            ctx.lineTo(10, 13)
            ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(11, 10.5)
            ctx.lineTo(11, 15.5)
            ctx.lineTo(15, 13)
            ctx.closePath()
            ctx.fill()
            break
        case "sources":
            ctx.beginPath()
            ctx.moveTo(2, 5)
            ctx.lineTo(16, 5)
            ctx.moveTo(2, 9)
            ctx.lineTo(16, 9)
            ctx.moveTo(2, 13)
            ctx.lineTo(16, 13)
            ctx.stroke()
            ctx.beginPath()
            ctx.arc(6, 5, 2, 0, Math.PI * 2)
            ctx.fill()
            ctx.beginPath()
            ctx.arc(12, 9, 2, 0, Math.PI * 2)
            ctx.fill()
            ctx.beginPath()
            ctx.arc(8, 13, 2, 0, Math.PI * 2)
            ctx.fill()
            break
        case "clear":
            ctx.beginPath()
            ctx.moveTo(5, 5)
            ctx.lineTo(13, 13)
            ctx.moveTo(13, 5)
            ctx.lineTo(5, 13)
            ctx.stroke()
            break
        case "download":
            ctx.beginPath()
            ctx.moveTo(9, 2)
            ctx.lineTo(9, 11)
            ctx.moveTo(5.5, 7.5)
            ctx.lineTo(9, 11)
            ctx.lineTo(12.5, 7.5)
            ctx.moveTo(2.5, 13)
            ctx.lineTo(2.5, 15.5)
            ctx.lineTo(15.5, 15.5)
            ctx.lineTo(15.5, 13)
            ctx.stroke()
            break
        case "downloading":
            ctx.beginPath()
            ctx.arc(9, 9, 6.5, 0, Math.PI * 2)
            ctx.moveTo(9, 5)
            ctx.lineTo(9, 9)
            ctx.lineTo(12, 10.5)
            ctx.stroke()
            break
        case "downloaded":
            ctx.beginPath()
            ctx.arc(9, 9, 6.5, 0, Math.PI * 2)
            ctx.stroke()
            ctx.beginPath()
            ctx.moveTo(5.5, 9)
            ctx.lineTo(8, 11.5)
            ctx.lineTo(12.5, 6.5)
            ctx.stroke()
            break
        }
    }

    // Кнопка скачивания: тот же круглый стиль, что у кнопок плеера/настроек.
    Component {
        id: downloadButtonComponent

        Item {
            id: downloadButton
            property string trackTitle: ""
            property string trackArtist: ""
            property string trackSource: ""
            property string refreshSource: ""
            property string downloadSource: ""
            property string downloadKey: ""
            property bool highlightedRow: false

            readonly property string trackKey:
                downloadKey.length > 0 ? downloadKey : trackSource
            readonly property bool downloading:
                downloader.downloadingKeys.indexOf(trackKey) !== -1
            readonly property bool downloaded:
                downloader.indexVersion >= 0
                && downloader.isDownloaded(trackKey, trackTitle, trackArtist)

            readonly property string iconName: downloading ? "downloading"
                                                          : (downloaded ? "downloaded" : "download")
            readonly property color iconColor: downloading ? window.themeMutedText
                                                          : (downloadButton.downloaded || highlightedRow
                                                             ? window.themeAccent
                                                             : window.themeText)

            Layout.preferredWidth: 44
            Layout.preferredHeight: 44
            implicitWidth: 44
            implicitHeight: 44
            Layout.alignment: Qt.AlignVCenter
            opacity: downloaded ? 0.5 : 1.0
            Accessible.role: Accessible.Button
            Accessible.name: downloaded ? qsTr("Уже скачано")
                                        : (downloading ? qsTr("Скачивается")
                                                       : qsTr("Скачать трек"))

            Rectangle {
                anchors.centerIn: parent
                width: 36; height: 36; radius: 18
                color: {
                    if (downloadMouse.pressed)
                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                    if (downloadButton.downloaded)
                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                    if (downloadMouse.containsMouse)
                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                    return window.themeCard
                }
                border.color: (downloadMouse.pressed || downloadButton.downloaded)
                              ? window.themeAccent : window.themeBorder
                border.width: 1
                scale: downloadMouse.pressed ? 0.96 : 1.0
                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                Canvas {
                    id: downloadIcon
                    anchors.centerIn: parent
                    width: 18; height: 18
                    antialiasing: true
                    onPaint: window.paintRoundIcon(getContext("2d"), downloadButton.iconName,
                                                   downloadButton.iconColor)
                    Component.onCompleted: requestPaint()
                }
            }

            MouseArea {
                id: downloadMouse
                anchors.fill: parent
                hoverEnabled: true
                enabled: !downloadButton.downloading && !downloadButton.downloaded
                onClicked: downloader.downloadSong(
                               downloadButton.trackTitle,
                               downloadButton.trackArtist,
                               downloadButton.trackSource,
                               downloadButton.refreshSource,
                               downloadButton.downloadSource,
                               downloadButton.downloadKey)
            }

            ToolTip.visible: downloadMouse.containsMouse
            ToolTip.delay: 500
            ToolTip.text: downloadButton.downloaded ? qsTr("Уже скачано")
                                                    : (downloadButton.downloading
                                                       ? qsTr("Скачивается")
                                                       : qsTr("Скачать трек"))

            onIconColorChanged: downloadIcon.requestPaint()
            onIconNameChanged: downloadIcon.requestPaint()
        }
    }

    // Состояние выдвижной панели поиска.
    // SoundCloud, '??  - "??>-, ':? ?'?? ??'>???'"? >">?:"< +'+>'??"".
        function applySearch() {
        const query = searchField.text.trim()
        if (window.vkSearchEnabled && query.length > 0) {
            library.songs.searchText = ""
            soundCloudClient.clearSearch()
            spotifyClient.clearSearch()
            vkClient.search(query)
        } else if (window.spotifySearchEnabled && query.length > 0) {
            library.songs.searchText = ""
            soundCloudClient.clearSearch()
            vkClient.clearSearch()
            spotifyClient.search(query)
        } else if (window.soundCloudSearchEnabled && query.length > 0) {
            library.songs.searchText = ""
            vkClient.clearSearch()
            spotifyClient.clearSearch()
            soundCloudClient.search(query)
        } else {
            vkClient.clearSearch()
            spotifyClient.clearSearch()
            soundCloudClient.clearSearch()
            library.songs.searchText = query
        }
    }
function setSearchOpen(open) {
        if (window.searchOpen === open)
            return

        window.searchOpen = open
        if (open) {
            // Фокус (и экранная клавиатура на Android) появляется после
            // анимации — так переход остаётся плавным, без рывков layout.
            searchFocusTimer.restart()
        } else {
            searchFocusTimer.stop()
            searchField.text = ""
            searchDebounce.stop()
            vkClient.clearSearch()
            spotifyClient.clearSearch()
            soundCloudClient.clearSearch()
            library.songs.searchText = ""
            window.sourceListOpen = false
        }
    }

    Timer {
        id: searchFocusTimer
        interval: 230
        repeat: false
        onTriggered: {
            if (window.searchOpen)
                searchField.forceActiveFocus()
        }
    }

    Item {
        id: root
        anchors.fill: parent

        ColumnLayout {
            id: mainPage
            anchors.fill: parent
            anchors.margins: 12
            // На Android (edge-to-edge) учитываем системные панели,
            // чтобы плеер не уходил под строку состояния/навигации.
            anchors.topMargin: 12 + root.SafeArea.margins.top
            anchors.bottomMargin: 12 + root.SafeArea.margins.bottom
            anchors.leftMargin: 12 + root.SafeArea.margins.left
            anchors.rightMargin: 12 + root.SafeArea.margins.right
            spacing: 8

            // Состояние выдвижной панели поиска.
            // экран не рисуется: экономия GPU/батареи на Android.
            visible: !statsPage.fullyOpen && !settingsPage.fullyOpen

            // --- Шапка: поиск слева, статистика справа ---
            RowLayout {
                Layout.fillWidth: true
                spacing: 4

                Item {
                    id: searchButton
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    implicitWidth: 44
                    implicitHeight: 44
                    Layout.alignment: Qt.AlignVCenter
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Поиск")

                    property bool selected: window.searchOpen
                    readonly property color iconColor: selected ? window.themeAccent : window.themeText

                    Rectangle {
                        anchors.centerIn: parent
                        width: 36; height: 36; radius: 18
                        color: {
                            if (searchMouse.pressed)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                            if (searchButton.selected)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                            if (searchMouse.containsMouse)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                            return window.themeCard
                        }
                        border.color: (searchMouse.pressed || searchButton.selected)
                                      ? window.themeAccent : window.themeBorder
                        border.width: 1
                        scale: searchMouse.pressed ? 0.96 : 1.0
                        Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                        Canvas {
                            id: searchIcon
                            anchors.centerIn: parent
                            width: 18; height: 18
                            antialiasing: true
                            onPaint: window.paintRoundIcon(getContext("2d"), "search", searchButton.iconColor)
                            Component.onCompleted: requestPaint()
                        }
                    }

                    MouseArea {
                        id: searchMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: window.setSearchOpen(!window.searchOpen)
                    }

                    ToolTip.visible: searchMouse.containsMouse
                    ToolTip.delay: 500
                    ToolTip.text: window.searchOpen
                                  ? qsTr("Закрыть поиск")
                                  : qsTr("Открыть поиск")

                    onIconColorChanged: searchIcon.requestPaint()
                }

                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: qsTr("SomeSic")
                    font.pixelSize: 16
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                }

                Item {
                    id: settingsButton
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    implicitWidth: 44
                    implicitHeight: 44
                    Layout.alignment: Qt.AlignVCenter
                    opacity: enabled ? 1.0 : 0.45
                    enabled: !statsPage.open && !settingsPage.open
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Настройки")

                    property bool selected: settingsPage.open
                    readonly property color iconColor: selected ? window.themeAccent : window.themeText

                    Rectangle {
                        anchors.centerIn: parent
                        width: 36; height: 36; radius: 18
                        color: {
                            if (settingsMouse.pressed)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                            if (settingsButton.selected)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                            if (settingsMouse.containsMouse)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                            return window.themeCard
                        }
                        border.color: (settingsMouse.pressed || settingsButton.selected)
                                      ? window.themeAccent : window.themeBorder
                        border.width: 1
                        scale: settingsMouse.pressed ? 0.96 : 1.0
                        Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                        Canvas {
                            id: settingsIcon
                            anchors.centerIn: parent
                            width: 18; height: 18
                            antialiasing: true
                            onPaint: window.paintRoundIcon(getContext("2d"), "settings", settingsButton.iconColor)
                            Component.onCompleted: requestPaint()
                        }
                    }

                    MouseArea {
                        id: settingsMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: settingsButton.enabled
                        onClicked: settingsPage.showSettings()
                    }

                    ToolTip.visible: settingsMouse.containsMouse
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Настройки")

                    onIconColorChanged: settingsIcon.requestPaint()
                }

                Item {
                    id: statsButton
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    implicitWidth: 44
                    implicitHeight: 44
                    Layout.alignment: Qt.AlignVCenter
                    opacity: enabled ? 1.0 : 0.45
                    enabled: !statsPage.open && !settingsPage.open
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Статистика")

                    property bool selected: statsPage.open
                    readonly property color iconColor: selected ? window.themeAccent : window.themeText

                    Rectangle {
                        anchors.centerIn: parent
                        width: 36; height: 36; radius: 18
                        color: {
                            if (statsMouse.pressed)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                            if (statsButton.selected)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                            if (statsMouse.containsMouse)
                                return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                            return window.themeCard
                        }
                        border.color: (statsMouse.pressed || statsButton.selected)
                                      ? window.themeAccent : window.themeBorder
                        border.width: 1
                        scale: statsMouse.pressed ? 0.96 : 1.0
                        Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                        Canvas {
                            id: statsIcon
                            anchors.centerIn: parent
                            width: 18; height: 18
                            antialiasing: true
                            onPaint: window.paintRoundIcon(getContext("2d"), "stats", statsButton.iconColor)
                            Component.onCompleted: requestPaint()
                        }
                    }

                    MouseArea {
                        id: statsMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: statsButton.enabled
                        onClicked: statsPage.showStats()
                    }

                    ToolTip.visible: statsMouse.containsMouse
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Статистика")

                    onIconColorChanged: statsIcon.requestPaint()
                }
            }

            // --- Поиск (выезжает сверху вниз) ---
            Item {
                id: searchPanel
                Layout.fillWidth: true
                Layout.preferredHeight: window.searchOpen ? searchPanelColumn.implicitHeight : 0
                // ?" -:>? '<??>-:"??'>, ?? ?'''? : ''?"????
                // и не создаёт лишнюю нагрузку.
                visible: Layout.preferredHeight > 0.5
                clip: true

                // Состояние выдвижной панели поиска.
                // Список треков при этом не пересоздаётся.
                Behavior on Layout.preferredHeight {
                    NumberAnimation {
                        duration: 220
                        easing.type: Easing.OutCubic
                    }
                }

                ColumnLayout {
                    id: searchPanelColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    spacing: 4

                    RowLayout {
                        id: searchRow
                        Layout.fillWidth: true
                        spacing: 4

                        // Состояние выдвижной панели поиска.
                        Item {
                            id: sourceFilterButton
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 44
                            implicitWidth: 44
                            implicitHeight: 44
                            Layout.alignment: Qt.AlignVCenter
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Источники поиска")

                            property bool selected: window.sourceListOpen
                            readonly property color iconColor: selected ? window.themeAccent : window.themeText

                            Rectangle {
                                anchors.centerIn: parent
                                width: 36; height: 36; radius: 18
                                color: {
                                    if (sourcesMouse.pressed)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                                    if (sourceFilterButton.selected)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                                    if (sourcesMouse.containsMouse)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                                    return window.themeCard
                                }
                                border.color: (sourcesMouse.pressed || sourceFilterButton.selected)
                                              ? window.themeAccent : window.themeBorder
                                border.width: 1
                                scale: sourcesMouse.pressed ? 0.96 : 1.0
                                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                                Canvas {
                                    id: sourcesIcon
                                    anchors.centerIn: parent
                                    width: 18; height: 18
                                    antialiasing: true
                                    onPaint: window.paintRoundIcon(getContext("2d"), "sources", sourceFilterButton.iconColor)
                                    Component.onCompleted: requestPaint()
                                }
                            }

                            MouseArea {
                                id: sourcesMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: window.sourceListOpen = !window.sourceListOpen
                            }

                            ToolTip.visible: sourcesMouse.containsMouse
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Источники поиска")

                            onIconColorChanged: sourcesIcon.requestPaint()
                        }

                        TextField {
                            id: searchField
                            Layout.fillWidth: true
                                                        placeholderText: window.vkSearchEnabled
                                             ? qsTr("Поиск по Vk")
                                             : (window.spotifySearchEnabled
                                                ? qsTr("Поиск по Spotify")
                                                : (window.soundCloudSearchEnabled
                                                   ? qsTr("Поиск по SoundCloud")
                                                   : qsTr("Поиск по названию или исполнителю")))
                            selectByMouse: true

                            Timer {
                                id: searchDebounce
                                interval: window.vkSearchEnabled
                                          || window.spotifySearchEnabled
                                          || window.soundCloudSearchEnabled ? 350 : 100
                                repeat: false
                                onTriggered: window.applySearch()
                            }

                            onTextChanged: searchDebounce.restart()
                            onAccepted: {
                                searchDebounce.stop()
                                window.applySearch()
                            }
                        }

                        Item {
                            id: clearSearchButton
                            visible: searchField.text.length > 0
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 44
                            implicitWidth: 44
                            implicitHeight: 44
                            Layout.alignment: Qt.AlignVCenter
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Очистить поиск")

                            readonly property color iconColor: clearSearchMouse.containsMouse ? window.themeAccent : window.themeText

                            Rectangle {
                                anchors.centerIn: parent
                                width: 36; height: 36; radius: 18
                                color: {
                                    if (clearSearchMouse.pressed)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                                    if (clearSearchMouse.containsMouse)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                                    return window.themeCard
                                }
                                border.color: clearSearchMouse.pressed ? window.themeAccent : window.themeBorder
                                border.width: 1
                                scale: clearSearchMouse.pressed ? 0.96 : 1.0
                                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                                Canvas {
                                    id: clearSearchIcon
                                    anchors.centerIn: parent
                                    width: 18; height: 18
                                    antialiasing: true
                                    onPaint: window.paintRoundIcon(getContext("2d"), "clear", clearSearchButton.iconColor)
                                    Component.onCompleted: requestPaint()
                                }
                            }

                            MouseArea {
                                id: clearSearchMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: {
                                    searchField.text = ""
                                    searchDebounce.stop()
                                    window.applySearch()
                                    searchField.forceActiveFocus()
                                }
                            }

                            ToolTip.visible: clearSearchMouse.containsMouse
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Очистить поиск")

                            onIconColorChanged: clearSearchIcon.requestPaint()
                        }
                    }

                    // Состояние выдвижной панели поиска.
                    // --- Плеер (растёт вверх при открытии очереди) ---
                    Rectangle {
                        id: sourceListPanel
                        Layout.fillWidth: true
                        Layout.preferredHeight: window.sourceListOpen
                                                ? sourceListColumn.implicitHeight + 16
                                                : 0
                        visible: Layout.preferredHeight > 0.5
                        clip: true
                        radius: 8
                        color: window.themeCard
                        border.color: window.themeBorder
                        border.width: 1

                        Behavior on Layout.preferredHeight {
                            NumberAnimation {
                                duration: 160
                                easing.type: Easing.OutCubic
                            }
                        }

                        ColumnLayout {
                            id: sourceListColumn
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 8
                            spacing: 0

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Источники поиска")
                                color: window.themeMutedText
                                font.pixelSize: 12
                                font.bold: true
                            }

                            Repeater {
                                model: searchSourcesModel

                                delegate: CheckBox {
                                    required property int index
                                    required property string sourceName
                                    required property bool isChecked
                                    required property bool available

                                    Layout.fillWidth: true
                                    // : ?????'??? - :>??.
                                    enabled: available
                                    text: available ? sourceName
                                                    : qsTr("%1 (недоступно)").arg(sourceName)
                                    checked: isChecked
                                    onClicked: {
                                        // Локальная песня должна вернуть локальный
                                        // плейлист, даже если сейчас активен SoundCloud.
                                        if (checked) {
                                            for (let i = 0; i < searchSourcesModel.count; ++i)
                                                searchSourcesModel.setProperty(
                                                    i, "isChecked", i === index)
                                        } else {
                                            searchSourcesModel.setProperty(
                                                index, "isChecked", false)
                                        }

                                        window.soundCloudSearchEnabled =
                                            checked && sourceName === "SoundCloud"
                                        window.spotifySearchEnabled =
                                            checked && sourceName === "Spotify"
                                        window.vkSearchEnabled =
                                            checked && sourceName === "Vk"
                                        searchDebounce.stop()
                                        window.applySearch()
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Label {
                visible: window.searchOpen && window.searchQueryActive
                Layout.fillWidth: true
                text: {
                    if (window.remoteSearchActive) {
                        if (window.remoteSearchClient.searching)
                            return qsTr("Поиск в %1...").arg(window.remoteSearchName)
                        if (window.remoteSearchClient.searchError.length > 0)
                            return window.remoteSearchClient.searchError
                        const found = window.remoteSearchClient.searchResults.totalCount
                        const total = window.remoteSearchClient.totalResults
                        return total > found
                                   ? qsTr("Найдено в %1: %2 из %3")
                                     .arg(window.remoteSearchName)
                                     .arg(found).arg(total)
                                   : qsTr("Найдено в %1: %2")
                                     .arg(window.remoteSearchName).arg(found)
                    }
                    return qsTr("Найдено: %1 из %2")
                               .arg(library.songs.matchCount)
                               .arg(library.songs.totalCount)
                }
                color: window.remoteSearchActive
                       && window.remoteSearchClient.searchError.length > 0
                       ? window.themeError : window.themeMutedText
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignRight
            }

            // Состояние выдвижной панели поиска.
            Label {
                visible: window.remoteSearchActive
                         && (downloader.errorText.length > 0
                             || downloader.statusText.length > 0)
                Layout.fillWidth: true
                text: downloader.errorText.length > 0
                      ? downloader.errorText
                      : downloader.statusText
                color: downloader.errorText.length > 0
                       ? window.themeError
                       : window.themeMutedText
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            // Переключатель разделов (под верхней панелью)
            RowLayout {
                id: sectionTabs
                Layout.fillWidth: true
                spacing: 4

                Repeater {
                    model: [
                        { label: qsTr("Библиотека"), page: 0 },
                        { label: "SoundCloud", page: 1 },
                        { label: qsTr("Плейлисты"), page: 2 }
                    ]

                    delegate: Item {
                        id: sectionTab
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        Layout.preferredHeight: 36
                        implicitHeight: 36

                        readonly property bool selected: librarySectionsSwipe.currentIndex === modelData.page

                        Rectangle {
                            anchors.fill: parent
                            radius: 8
                            color: sectionTab.selected
                                   ? Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                                   : (sectionMouse.containsMouse ? window.themeCard : "transparent")
                            border.color: sectionTab.selected ? window.themeAccent : "transparent"
                            border.width: 1

                            Behavior on color { ColorAnimation { duration: 120 } }

                            Label {
                                anchors.centerIn: parent
                                width: parent.width - 12
                                horizontalAlignment: Text.AlignHCenter
                                elide: Text.ElideRight
                                text: sectionTab.modelData.label
                                font.pixelSize: 13
                                font.bold: sectionTab.selected
                                color: sectionTab.selected ? window.themeAccent : window.themeMutedText
                            }
                        }

                        MouseArea {
                            id: sectionMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: librarySectionsSwipe.currentIndex = sectionTab.modelData.page
                        }
                    }
                }
            }

            SwipeView {
                id: librarySectionsSwipe
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                interactive: true
                currentIndex: 0

                Item {
                    // Главный раздел: локальная библиотека (существующее поведение).
                    // ListView живёт постоянно (не пересоздаётся при свайпе), что важно для Android.
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 8

                        Item {
                            Layout.fillWidth: true
                            Layout.fillHeight: true

                            ListView {
                                id: songsView
                                anchors.fill: parent
                                clip: true
                                boundsBehavior: Flickable.StopAtBounds
                                // Небольшой буфер снижает пересоздание делегатов
                                // при быстром скролле на Android.
                                model: window.remoteSearchActive
                                       ? window.remoteSearchClient.searchResults
                                       : library.songs

                                ScrollBar.vertical: ScrollBar { }

                                // Состояние выдвижной панели поиска.
                                onAtYEndChanged: {
                                    if (atYEnd && window.remoteSearchActive
                                            && window.remoteSearchClient.hasMoreResults
                                            && !window.remoteSearchClient.loadingMore
                                            && !window.remoteSearchClient.searching) {
                                        window.remoteSearchClient.loadMoreSearchResults()
                                    }
                                }

                                footer: Item {
                                    width: songsView.width
                                    height: visible
                                            ? (limitLabel.visible
                                               ? limitLabel.implicitHeight + 16
                                               : loadMoreButton.implicitHeight + 16)
                                            : 0
                                    visible: window.remoteSearchActive
                                             && (window.remoteSearchClient.hasMoreResults
                                                 || window.remoteSearchClient.loadingMore
                                                 || window.remoteSearchClient.searchLimitReached)

                                    Button {
                                        id: loadMoreButton
                                        visible: window.remoteSearchClient.hasMoreResults
                                                 || window.remoteSearchClient.loadingMore
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        anchors.top: parent.top
                                        anchors.topMargin: 8
                                        text: window.remoteSearchClient.loadingMore
                                              ? qsTr("Загрузка...")
                                              : qsTr("Показать ещё")
                                        enabled: !window.remoteSearchClient.loadingMore
                                                 && !window.remoteSearchClient.searching
                                        onClicked: window.remoteSearchClient.loadMoreSearchResults()
                                    }

                                    // Состояние выдвижной панели поиска.
                                    // ' -''>-? "???:'??? -'?. ? VK ??"- -''> :??.
                                    Label {
                                        id: limitLabel
                                        visible: window.remoteSearchClient.searchLimitReached
                                                 && !window.remoteSearchClient.hasMoreResults
                                                 && !window.remoteSearchClient.loadingMore
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        anchors.top: parent.top
                                        anchors.topMargin: 8
                                        width: parent.width
                                        wrapMode: Text.WordWrap
                                        horizontalAlignment: Text.AlignHCenter
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                        text: qsTr("Показаны первые %1 из %2: %3 отдаёт не больше %4 результатов на один запрос. Уточните запрос, чтобы найти остальное.")
                                              .arg(window.remoteSearchClient.searchResults.totalCount)
                                              .arg(window.remoteSearchClient.totalResults)
                                              .arg(window.remoteSearchName)
                                              .arg(window.remoteSearchClient.searchResultLimit)
                                    }
                                }

                                delegate: ItemDelegate {
                                    id: songDelegate
                                    required property int index
                                    required property string title
                                    required property string artist
                                    required property string source
                                    required property string refreshSource
                                    required property string downloadSource
                                    required property string downloadKey

                                    // Состояние выдвижной панели поиска.
                                    // '<" ?"?:'>. ? "'>??::?? ??'" : -???': - id
                                    // ?:?<???? -'' "'? -'?".
                                    readonly property string trackKey:
                                        downloadKey.length > 0 ? downloadKey : source

                                    // Состояние выдвижной панели поиска.
                                    readonly property bool downloading:
                                        downloader.downloadingKeys.indexOf(trackKey) !== -1

                                    // Состояние выдвижной панели поиска.
                                    readonly property bool downloaded:
                                        downloader.indexVersion >= 0
                                        && downloader.isDownloaded(trackKey, title, artist)

                                    width: songsView.width
                                    highlighted: player.source === source

                                    MouseArea {
                                        anchors.fill: parent
                                        z: 2
                                        propagateComposedEvents: true
                                        property bool longPressHandled: false

                                        onPressed: longPressHandled = false
                                        onPressAndHold: {
                                            longPressHandled = true
                                            const p = mapToItem(window.contentItem, mouseX, mouseY)
                                            songContextMenu.openForTrack(
                                                p.x, p.y,
                                                songDelegate.title,
                                                songDelegate.artist,
                                                songDelegate.source,
                                                songDelegate.refreshSource,
                                                songDelegate.downloadSource,
                                                songDelegate.downloadKey)
                                        }
                                        onClicked: {
                                            if (longPressHandled) {
                                                longPressHandled = false
                                                mouse.accepted = true
                                                return
                                            }
                                            mouse.accepted = false
                                        }
                                    }

                                    onClicked: {
                                        if (window.remoteSearchActive) {
                                            window.remoteSearchClient.playSearchResult(index)
                                            return
                                        }
                                        // плейлист, даже если сейчас активен SoundCloud.
                                        if (soundCloudClient.active || soundCloudClient.loading)
                                            soundCloudClient.deactivate()
                                        if (spotifyClient.active)
                                            spotifyClient.deactivate()
                                        if (vkClient.active)
                                            vkClient.deactivate()
                                        player.play(source, title, artist)
                                    }

                                    background: Rectangle {
                                        color: songDelegate.highlighted ? window.themeAccent
                                                                        : "transparent"
                                    }

                                    contentItem: RowLayout {
                                        spacing: 4

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            spacing: 2

                                            Text {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: songDelegate.title
                                                color: songDelegate.highlighted ? window.themeOnAccent
                                                                                : window.themeText
                                                font.bold: true
                                                elide: Text.ElideRight
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: songDelegate.artist
                                                color: songDelegate.highlighted ? window.themeOnAccent
                                                                                : window.themeMutedText
                                                elide: Text.ElideRight
                                            }
                                        }

                                        Loader {
                                            id: songDownloadLoader
                                            sourceComponent: downloadButtonComponent
                                            visible: window.remoteSearchActive
                                            Layout.preferredWidth: 44
                                            Layout.preferredHeight: 44
                                            Layout.alignment: Qt.AlignVCenter
                                            property string trackTitle: songDelegate.title
                                            property string trackArtist: songDelegate.artist
                                            property string trackSource: songDelegate.source
                                            property string refreshSource: songDelegate.refreshSource
                                            property string downloadSource: songDelegate.downloadSource
                                            property string downloadKey: songDelegate.downloadKey
                                            property bool highlightedRow: songDelegate.highlighted

                                            onLoaded: {
                                                item.trackTitle = trackTitle
                                                item.trackArtist = trackArtist
                                                item.trackSource = trackSource
                                                item.refreshSource = refreshSource
                                                item.downloadSource = downloadSource
                                                item.downloadKey = downloadKey
                                            }

                                            Binding {
                                                target: songDownloadLoader.item
                                                property: "highlightedRow"
                                                value: songDelegate.highlighted
                                                when: songDownloadLoader.item !== null
                                            }
                                        }
                                    }
                                        Button {
                                            text: qsTr("+")
                                            flat: true
                                            Layout.preferredWidth: 40
                                            Layout.preferredHeight: 40
                                            Layout.alignment: Qt.AlignVCenter
                                            visible: !window.remoteSearchActive
                                            onClicked: addToPlaylistMenu.openForTrack(title, artist, source, "", "", "")
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Добавить в плейлист")
                                        }

                                        Button {
                                            text: qsTr("+")
                                            flat: true
                                            Layout.preferredWidth: 40
                                            Layout.preferredHeight: 40
                                            Layout.alignment: Qt.AlignVCenter
                                            visible: window.remoteSearchActive
                                            onClicked: addToPlaylistMenu.openForTrack(
                                                           songDelegate.title,
                                                           songDelegate.artist,
                                                           songDelegate.source,
                                                           songDelegate.refreshSource,
                                                           songDelegate.downloadSource,
                                                           songDelegate.downloadKey)
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Добавить в плейлист")
                                        }
                                }
                            }

                            Text {
                                anchors.centerIn: parent
                                width: parent.width - 24
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                color: window.themeMutedText
                                visible: songsView.count === 0
                                text: {
                                    if (window.remoteSearchActive) {
                                        if (window.remoteSearchClient.searching)
                                            return qsTr("Поиск в %1...").arg(window.remoteSearchName)
                                        if (window.remoteSearchClient.searchError.length > 0)
                                            return window.remoteSearchClient.searchError
                                    }
                                    return library.scanning
                                           ? qsTr("Сканирование...")
                                           : (library.songs.hasQuery ? qsTr("Ничего не найдено")
                                                                     : (library.statusText.length > 0 ? library.statusText
                                                                                                           : qsTr("Выберите папку с музыкой")))
                                }

                        }
                    }
                    }
                }

                Item {
                    // Второй раздел: плейлист SoundCloud (вставка ссылки + список треков).
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: soundCloudClient.playlistModel.totalCount > 0
                                  ? qsTr("SoundCloud плейлист (%1)").arg(soundCloudClient.playlistModel.totalCount)
                                  : qsTr("SoundCloud плейлист")
                            font.pixelSize: 16
                            font.bold: true
                            color: window.themeText
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            TextField {
                                id: soundcloudPlaylistUrlField
                                Layout.fillWidth: true
                                placeholderText: qsTr("Ссылка или ID плейлиста SoundCloud")
                                selectByMouse: true
                                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText
                            }

                            Button {
                                text: soundCloudClient.loading ? qsTr("Загрузка...") : qsTr("Загрузить")
                                enabled: !soundCloudClient.loading
                                         && soundcloudPlaylistUrlField.text.trim().length > 0
                                onClicked: soundCloudClient.loadPlaylist(soundcloudPlaylistUrlField.text.trim())
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: soundcloudPlaylistErrorLabel.text.length === 0
                            text: qsTr("Вставьте ссылку вида https://soundcloud.com/.../sets/... или ID плейлиста.")
                            color: window.themeMutedText
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }

                        Label {
                            id: soundcloudPlaylistErrorLabel
                            Layout.fillWidth: true
                            visible: text.length > 0
                            color: window.themeError
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }

                        Item {
                            Layout.fillWidth: true
                            Layout.fillHeight: true

                            ListView {
                                id: soundcloudPlaylistView
                                anchors.fill: parent
                                clip: true
                                boundsBehavior: Flickable.StopAtBounds
                                model: soundCloudClient.playlistModel
                                ScrollBar.vertical: ScrollBar { }

                                delegate: ItemDelegate {
                                    id: playlistDelegate
                                    required property int index
                                    required property string title
                                    required property string artist
                                    required property string source
                                    required property string refreshSource
                                    required property string downloadSource
                                    required property string downloadKey

                                    readonly property string trackKey:
                                        downloadKey.length > 0 ? downloadKey : source
                                    readonly property bool downloading:
                                        downloader.downloadingKeys.indexOf(trackKey) !== -1
                                    readonly property bool downloaded:
                                        downloader.indexVersion >= 0
                                        && downloader.isDownloaded(trackKey, title, artist)

                                    width: soundcloudPlaylistView.width
                                    highlighted: player.source === source

                                    MouseArea {
                                        anchors.fill: parent
                                        z: 2
                                        propagateComposedEvents: true
                                        property bool longPressHandled: false

                                        onPressed: longPressHandled = false
                                        onPressAndHold: {
                                            longPressHandled = true
                                            const p = mapToItem(window.contentItem, mouseX, mouseY)
                                            songContextMenu.openForTrack(
                                                p.x, p.y,
                                                playlistDelegate.title,
                                                playlistDelegate.artist,
                                                playlistDelegate.source,
                                                playlistDelegate.refreshSource,
                                                playlistDelegate.downloadSource,
                                                playlistDelegate.downloadKey)
                                        }
                                        onClicked: {
                                            if (longPressHandled) {
                                                longPressHandled = false
                                                mouse.accepted = true
                                                return
                                            }
                                            mouse.accepted = false
                                        }
                                    }

                                    onClicked: soundCloudClient.playPlaylistTrack(index)

                                    // Как и в локальной библиотеке: свой фон вместо
                                    // стандартного background ItemDelegate (белая рамка).
                                    background: Rectangle {
                                        color: playlistDelegate.highlighted ? window.themeAccent
                                                                            : "transparent"
                                    }

                                    contentItem: RowLayout {
                                        spacing: 4

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            spacing: 2

                                            Text {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: title
                                                color: playlistDelegate.highlighted ? window.themeOnAccent
                                                                                    : window.themeText
                                                font.bold: true
                                                elide: Text.ElideRight
                                            }

                                            Text {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: artist
                                                font.pixelSize: 12
                                                color: playlistDelegate.highlighted ? window.themeOnAccent
                                                                                    : window.themeMutedText
                                                elide: Text.ElideRight
                                            }
                                        }

                                        Loader {
                                            id: playlistDownloadLoader
                                            sourceComponent: downloadButtonComponent
                                            Layout.preferredWidth: 44
                                            Layout.preferredHeight: 44
                                            Layout.alignment: Qt.AlignVCenter
                                            property string trackTitle: playlistDelegate.title
                                            property string trackArtist: playlistDelegate.artist
                                            property string trackSource: playlistDelegate.source
                                            property string refreshSource: playlistDelegate.refreshSource
                                            property string downloadSource: playlistDelegate.downloadSource
                                            property string downloadKey: playlistDelegate.downloadKey
                                            property bool highlightedRow: playlistDelegate.highlighted

                                            onLoaded: {
                                                item.trackTitle = trackTitle
                                                item.trackArtist = trackArtist
                                                item.trackSource = trackSource
                                                item.refreshSource = refreshSource
                                                item.downloadSource = downloadSource
                                                item.downloadKey = downloadKey
                                            }

                                            Binding {
                                                target: playlistDownloadLoader.item
                                                property: "highlightedRow"
                                                value: playlistDelegate.highlighted
                                                when: playlistDownloadLoader.item !== null
                                            }
                                        }
                                        Button {
                                            text: qsTr("+")
                                            flat: true
                                            Layout.preferredWidth: 40
                                            Layout.preferredHeight: 40
                                            Layout.alignment: Qt.AlignVCenter
                                            onClicked: addToPlaylistMenu.openForTrack(
                                                           playlistDelegate.title,
                                                           playlistDelegate.artist,
                                                           playlistDelegate.source,
                                                           playlistDelegate.refreshSource,
                                                           playlistDelegate.downloadSource,
                                                           playlistDelegate.downloadKey)
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Добавить в плейлист")
                                        }
                                    }
                                }
                            }

                            Text {
                                anchors.centerIn: parent
                                width: parent.width - 24
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                color: window.themeMutedText
                                visible: soundcloudPlaylistView.count === 0
                                text: soundCloudClient.loading
                                      ? qsTr("Загрузка плейлиста...")
                                      : qsTr("Вставьте ссылку на плейлист SoundCloud выше, чтобы загрузить треки.")
                            }
                        }
                    }
                }
            
                Item {
                    id: playlistsPage
                    property string selectedPlaylistId: ""

                    StackLayout {
                        anchors.fill: parent
                        anchors.margins: 12
                        currentIndex: playlistsPage.selectedPlaylistId === "" ? 0 : 1

                        // Список плейлистов
                        ColumnLayout {
                            spacing: 10

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Плейлисты")
                                    font.pixelSize: 16
                                    font.bold: true
                                    color: window.themeText
                                }

                                Button {
                                    text: qsTr("Создать")
                                    onClicked: createPlaylistDialog.openFresh()
                                }
                            }

                            ListView {
                                id: playlistsView
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                clip: true
                                spacing: 6
                                boundsBehavior: Flickable.StopAtBounds
                                model: playlists ? playlists.model : null
                                ScrollBar.vertical: ScrollBar { }

                                delegate: ItemDelegate {
                                    id: playlistCard
                                    required property int index
                                    required property string playlistId
                                    required property string name
                                    required property int trackCount
                                    required property string preview

                                    width: playlistsView.width
                                    padding: 10

                                    onClicked: {
                                        playlists.openPlaylist(playlistId)
                                        playlistsPage.selectedPlaylistId = playlistId
                                    }

                                    background: Rectangle {
                                        radius: 8
                                        color: playlistCard.down
                                               ? Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.14)
                                               : (playlistCard.hovered ? window.themeSurface : window.themeCard)
                                        border.color: window.themeBorder
                                        border.width: 1
                                    }

                                    contentItem: RowLayout {
                                        spacing: 10

                                        Rectangle {
                                            Layout.preferredWidth: 40
                                            Layout.preferredHeight: 40
                                            radius: 8
                                            color: Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                                            border.color: window.themeBorder
                                            border.width: 1

                                            Label {
                                                anchors.centerIn: parent
                                                text: "♪"
                                                color: window.themeAccent
                                                font.pixelSize: 16
                                                font.bold: true
                                            }
                                        }

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            spacing: 2

                                            Label {
                                                Layout.fillWidth: true
                                                text: name
                                                color: window.themeText
                                                font.bold: true
                                                elide: Text.ElideRight
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                text: trackCount > 0
                                                      ? qsTr("%1 трек(ов)").arg(trackCount) + (preview.length > 0 ? " · " + preview : "")
                                                      : qsTr("Пустой плейлист")
                                                color: window.themeMutedText
                                                font.pixelSize: 12
                                                elide: Text.ElideRight
                                            }
                                        }

                                        Button {
                                            text: qsTr("▶")
                                            flat: true
                                            enabled: trackCount > 0
                                            onClicked: playlists.play(playlistId, 0)
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Играть")
                                        }

                                        Button {
                                            text: qsTr("⋯")
                                            flat: true
                                            onClicked: playlistMenu.openFor(playlistId, name)
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Действия")
                                        }
                                    }
                                }

                                Label {
                                    anchors.centerIn: parent
                                    width: parent.width - 24
                                    visible: playlistsView.count === 0
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    color: window.themeMutedText
                                    text: qsTr("Пока нет плейлистов.\nНажмите «Создать» или добавьте трек из библиотеки.")
                                }
                            }
                        }

                        // Детали плейлиста
                        ColumnLayout {
                            spacing: 10

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Button {
                                    text: qsTr("← Назад")
                                    flat: true
                                    onClicked: {
                                        playlists.closePlaylist()
                                        playlistsPage.selectedPlaylistId = ""
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: playlists.currentPlaylistName
                                    font.pixelSize: 16
                                    font.bold: true
                                    color: window.themeText
                                    elide: Text.ElideRight
                                }

                                Label {
                                    text: qsTr("%1 трек(ов)").arg(playlists.currentTrackCount)
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Button {
                                    text: qsTr("Играть всё")
                                    enabled: playlists.currentTrackCount > 0
                                    onClicked: playlists.playCurrent(0)
                                }

                                Button {
                                    text: qsTr("Удалить плейлист")
                                    flat: true
                                    onClicked: deletePlaylistDialog.openFor(playlists.currentPlaylistId, playlists.currentPlaylistName)
                                }

                                Item { Layout.fillWidth: true }
                            }

                            ListView {
                                id: playlistTracksView
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                clip: true
                                spacing: 2
                                boundsBehavior: Flickable.StopAtBounds
                                model: playlists.tracks
                                ScrollBar.vertical: ScrollBar { }

                                delegate: ItemDelegate {
                                    id: plTrackDelegate
                                    required property int index
                                    required property string title
                                    required property string artist
                                    required property string source
                                    required property string refreshSource
                                    required property string downloadSource
                                    required property string downloadKey

                                    width: playlistTracksView.width
                                    highlighted: player.source === source

                                    MouseArea {
                                        anchors.fill: parent
                                        z: 2
                                        propagateComposedEvents: true
                                        property bool longPressHandled: false

                                        onPressed: longPressHandled = false
                                        onPressAndHold: {
                                            longPressHandled = true
                                            const p = mapToItem(window.contentItem, mouseX, mouseY)
                                            songContextMenu.openForTrack(
                                                p.x, p.y,
                                                plTrackDelegate.title,
                                                plTrackDelegate.artist,
                                                plTrackDelegate.source,
                                                plTrackDelegate.refreshSource,
                                                plTrackDelegate.downloadSource,
                                                plTrackDelegate.downloadKey)
                                        }
                                        onClicked: {
                                            if (longPressHandled) {
                                                longPressHandled = false
                                                mouse.accepted = true
                                                return
                                            }
                                            mouse.accepted = false
                                        }
                                    }

                                    onClicked: playlists.playCurrent(index)

                                    background: Rectangle {
                                        color: plTrackDelegate.highlighted ? window.themeAccent : "transparent"
                                        radius: 4
                                    }

                                    contentItem: RowLayout {
                                        spacing: 8

                                        Label {
                                            Layout.preferredWidth: 28
                                            text: String(index + 1)
                                            color: plTrackDelegate.highlighted ? window.themeOnAccent : window.themeMutedText
                                            horizontalAlignment: Text.AlignRight
                                            font.pixelSize: 12
                                        }

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            spacing: 1

                                            Label {
                                                Layout.fillWidth: true
                                                text: title
                                                color: plTrackDelegate.highlighted ? window.themeOnAccent : window.themeText
                                                font.bold: true
                                                elide: Text.ElideRight
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                text: artist
                                                color: plTrackDelegate.highlighted ? window.themeOnAccent : window.themeMutedText
                                                font.pixelSize: 12
                                                elide: Text.ElideRight
                                            }
                                        }

                                        Button {
                                            text: qsTr("✕")
                                            flat: true
                                            onClicked: playlists.removeTrack(playlists.currentPlaylistId, index)
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Убрать из плейлиста")
                                        }
                                    }
                                }

                                Label {
                                    anchors.centerIn: parent
                                    width: parent.width - 24
                                    visible: playlistTracksView.count === 0
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    color: window.themeMutedText
                                    text: qsTr("В плейлисте пока нет треков.\nДобавьте их из библиотеки или поиска.")
                                }
                            }
                        }
                    }
                }

            }
            // --- Диалоги/меню плейлистов ---
            Dialog {
                id: createPlaylistDialog
                title: qsTr("Новый плейлист")
                modal: true
                standardButtons: Dialog.Ok | Dialog.Cancel
                anchors.centerIn: Overlay.overlay
                width: Math.min(420, window.width - 40)

                property string pendingTrackSource: ""
                property string pendingTrackTitle: ""
                property string pendingTrackArtist: ""
                property string pendingTrackRefresh: ""
                property string pendingTrackDownload: ""
                property string pendingTrackKey: ""

                function openFresh() {
                    pendingTrackSource = ""
                    pendingTrackTitle = ""
                    pendingTrackArtist = ""
                    pendingTrackRefresh = ""
                    pendingTrackDownload = ""
                    pendingTrackKey = ""
                    newPlaylistNameField.text = ""
                    open()
                    newPlaylistNameField.forceActiveFocus()
                }

                function openForTrack(title, artist, source, refreshSource, downloadSource, downloadKey) {
                    pendingTrackTitle = title || ""
                    pendingTrackArtist = artist || ""
                    pendingTrackSource = source || ""
                    pendingTrackRefresh = refreshSource || ""
                    pendingTrackDownload = downloadSource || ""
                    pendingTrackKey = downloadKey || ""
                    newPlaylistNameField.text = ""
                    open()
                    newPlaylistNameField.forceActiveFocus()
                }

                onAccepted: {
                    const id = playlists.createPlaylist(newPlaylistNameField.text)
                    if (pendingTrackSource.length > 0 || pendingTrackTitle.length > 0) {
                        playlists.addTrack(id, pendingTrackTitle, pendingTrackArtist,
                                           pendingTrackSource, pendingTrackRefresh,
                                           pendingTrackDownload, pendingTrackKey, "")
                    }
                }

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 8
                    Label {
                        text: qsTr("Название")
                        color: window.themeMutedText
                    }
                    TextField {
                        id: newPlaylistNameField
                        Layout.fillWidth: true
                        placeholderText: qsTr("Мой плейлист")
                        onAccepted: createPlaylistDialog.accept()
                    }
                }
            }

            Dialog {
                id: renamePlaylistDialog
                title: qsTr("Переименовать плейлист")
                modal: true
                standardButtons: Dialog.Ok | Dialog.Cancel
                anchors.centerIn: Overlay.overlay
                width: Math.min(420, window.width - 40)
                property string playlistId: ""

                function openFor(id, name) {
                    playlistId = id
                    renamePlaylistNameField.text = name || ""
                    open()
                    renamePlaylistNameField.forceActiveFocus()
                    renamePlaylistNameField.selectAll()
                }

                onAccepted: playlists.renamePlaylist(playlistId, renamePlaylistNameField.text)

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 8
                    Label { text: qsTr("Название"); color: window.themeMutedText }
                    TextField {
                        id: renamePlaylistNameField
                        Layout.fillWidth: true
                        onAccepted: renamePlaylistDialog.accept()
                    }
                }
            }

            Dialog {
                id: deletePlaylistDialog
                title: qsTr("Удалить плейлист")
                modal: true
                standardButtons: Dialog.Yes | Dialog.No
                anchors.centerIn: Overlay.overlay
                width: Math.min(420, window.width - 40)
                property string playlistId: ""
                property string playlistName: ""

                function openFor(id, name) {
                    playlistId = id
                    playlistName = name || ""
                    open()
                }

                onAccepted: {
                    playlists.removePlaylist(playlistId)
                    if (playlistsPage.selectedPlaylistId === playlistId) {
                        playlistsPage.selectedPlaylistId = ""
                    }
                }

                Label {
                    width: parent.width
                    wrapMode: Text.Wrap
                    text: qsTr("Удалить плейлист «%1»? Это действие нельзя отменить.").arg(deletePlaylistDialog.playlistName)
                }
            }

            Menu {
                id: playlistMenu
                property string playlistId: ""
                property string playlistName: ""

                function openFor(id, name) {
                    playlistId = id
                    playlistName = name || ""
                    popup()
                }

                MenuItem {
                    text: qsTr("Переименовать")
                    onTriggered: renamePlaylistDialog.openFor(playlistMenu.playlistId, playlistMenu.playlistName)
                }
                MenuItem {
                    text: qsTr("Удалить")
                    onTriggered: deletePlaylistDialog.openFor(playlistMenu.playlistId, playlistMenu.playlistName)
                }
            }

            // Контекстное меню трека: появляется при удержании пальца на песне.
            Popup {
                id: songContextMenu
                width: 230
                height: 56
                padding: 0
                modal: false
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                property string trackTitle: ""
                property string trackArtist: ""
                property string trackSource: ""
                property string trackRefreshSource: ""
                property string trackDownloadSource: ""
                property string trackDownloadKey: ""

                function openForTrack(posX, posY, title, artist, source,
                                      refreshSource, downloadSource, downloadKey) {
                    trackTitle = title || ""
                    trackArtist = artist || ""
                    trackSource = source || ""
                    trackRefreshSource = refreshSource || ""
                    trackDownloadSource = downloadSource || ""
                    trackDownloadKey = downloadKey || ""
                    x = Math.max(0, Math.min(posX, window.width - width))
                    y = Math.max(0, Math.min(posY, window.height - height))
                    open()
                }

                background: Rectangle {
                    color: window.themeCard
                    border.color: window.themeBorder
                    border.width: 1
                    radius: 8
                }

                Button {
                    anchors.fill: parent
                    anchors.margins: 4
                    flat: true
                    text: qsTr("Добавить в плейлист")
                    onClicked: {
                        songContextMenu.close()
                        choosePlaylistMenu.openForTrack(
                            songContextMenu.trackTitle,
                            songContextMenu.trackArtist,
                            songContextMenu.trackSource,
                            songContextMenu.trackRefreshSource,
                            songContextMenu.trackDownloadSource,
                            songContextMenu.trackDownloadKey)
                    }
                }
            }

            // Отдельное меню плейлистов: закрывает контекстное меню и накладывается
            // поверх остальных окон только своей панелью, не затемняя весь экран.
            Popup {
                id: choosePlaylistMenu
                width: Math.min(360, window.width - 24)
                height: Math.min(360, window.height - 24)
                padding: 0
                modal: false
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                anchors.centerIn: Overlay.overlay

                property string trackTitle: ""
                property string trackArtist: ""
                property string trackSource: ""
                property string trackRefreshSource: ""
                property string trackDownloadSource: ""
                property string trackDownloadKey: ""

                function openForTrack(title, artist, source, refreshSource, downloadSource, downloadKey) {
                    trackTitle = title || ""
                    trackArtist = artist || ""
                    trackSource = source || ""
                    trackRefreshSource = refreshSource || ""
                    trackDownloadSource = downloadSource || ""
                    trackDownloadKey = downloadKey || ""
                    open()
                }

                function addSelectedTrack(playlistId) {
                    playlists.addTrack(playlistId,
                                       trackTitle,
                                       trackArtist,
                                       trackSource,
                                       trackRefreshSource,
                                       trackDownloadSource,
                                       trackDownloadKey,
                                       "")
                    close()
                }

                background: Rectangle {
                    color: window.themeCard
                    border.color: window.themeBorder
                    border.width: 1
                    radius: 10
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Добавить в плейлист")
                        color: window.themeText
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    ListView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: playlists.model
                        ScrollBar.vertical: ScrollBar { }

                        delegate: ItemDelegate {
                            width: choosePlaylistMenu.width - 20
                            text: name
                            onClicked: choosePlaylistMenu.addSelectedTrack(playlistId)
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Button {
                            Layout.fillWidth: true
                            text: qsTr("Создать плейлист")
                            onClicked: {
                                choosePlaylistMenu.close()
                                createPlaylistDialog.openForTrack(
                                    choosePlaylistMenu.trackTitle,
                                    choosePlaylistMenu.trackArtist,
                                    choosePlaylistMenu.trackSource,
                                    choosePlaylistMenu.trackRefreshSource,
                                    choosePlaylistMenu.trackDownloadSource,
                                    choosePlaylistMenu.trackDownloadKey)
                            }
                        }

                        Button {
                            Layout.fillWidth: true
                            text: qsTr("Отмена")
                            onClicked: choosePlaylistMenu.close()
                        }
                    }
                }
            }

            // Старый вызов по кнопке «+» тоже открывает новое меню выбора.
            Menu {
                id: addToPlaylistMenu

                function openForTrack(title, artist, source, refreshSource, downloadSource, downloadKey) {
                    choosePlaylistMenu.openForTrack(title, artist, source,
                                                    refreshSource, downloadSource, downloadKey)
                }
            }
            // --- Плеер (растёт вверх при открытии очереди) ---
            Rectangle {
                id: playerContainer
                Layout.fillWidth: true
                Layout.preferredHeight: visible ? (playerLayout.implicitHeight + 20) : 0
                visible: player.hasTrack
                radius: 8
                color: window.themeCard
                border.color: window.themeBorder
                border.width: 1
                clip: true

                // Состояние выдвижной панели поиска.
                // под высоту окна — важно для телефонов в портретной ориентации.
                property bool playlistExpanded: false
                property real expandedPlaylistHeight: Math.min(260, window.height * 0.4)

                ColumnLayout {
                    id: playerLayout
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 6

                    Item {
                        id: playlistArea
                        Layout.fillWidth: true
                        Layout.preferredHeight: playerContainer.playlistExpanded
                                                 ? playerContainer.expandedPlaylistHeight
                                                 : 0
                        // делегаты ListView не создаются, экономим CPU/GPU.
                        visible: Layout.preferredHeight > 0.5
                        clip: true

                        Behavior on Layout.preferredHeight {
                            NumberAnimation {
                                duration: 250
                                easing.type: Easing.OutCubic
                            }
                        }

                        ListView {
                            id: playlistView
                            anchors.fill: parent
                            model: player.upcomingSongs
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            // Небольшой буфер снижает пересоздание делегатов
                            // при быстром скролле на Android.
                            cacheBuffer: 200

                            ScrollBar.vertical: ScrollBar { }

                            delegate: ItemDelegate {
                                required property var modelData
                                required property int index

                                width: playlistView.width
                                height: 42

                                onClicked: player.play(modelData.source,
                                                       modelData.title,
                                                       modelData.artist)

                                contentItem: ColumnLayout {
                                    spacing: 0

                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.title
                                        font.bold: true
                                        font.pixelSize: 13
                                        elide: Text.ElideRight
                                        color: window.themeText
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.artist
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                        color: window.themeMutedText
                                    }
                                }
                            }

                            Text {
                                anchors.centerIn: parent
                                text: qsTr("Нет следующих песен")
                                color: window.themeMutedText
                                visible: playlistView.count === 0
                            }
                        }

                        // --- Плеер (растёт вверх при открытии очереди) ---
                        Rectangle {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: 1
                            color: window.themeBorder
                            opacity: 0.4
                        }
                    }

                    // Состояние выдвижной панели поиска.
                    // >??'>?:? ???'": : ""'? ?"':? Android ??"???
                    // --- Шапка: поиск слева, статистика справа ---
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 0

                            Text {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: player.title
                                color: window.themeText
                                font.bold: true
                                elide: Text.ElideRight
                            }

                            Text {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: player.errorText.length > 0 ? player.errorText
                                      : (player.loadingTrack ? qsTr("Загрузка трека...")
                                                             : player.artist)
                                color: player.errorText.length > 0 ? window.themeError
                                                                   : window.themeMutedText
                                elide: Text.ElideRight
                            }
                        }

                        Text {
                            Layout.alignment: Qt.AlignVCenter
                            visible: player.duration > 0
                            text: window.formatTime(player.position) + " / "
                                  + window.formatTime(player.duration)
                            color: window.themeMutedText
                            font.pixelSize: 12
                        }

                        // Кнопка очереди — справа в плеере.
                        Item {
                            id: queueButton
                            Layout.preferredWidth: 44
                            Layout.preferredHeight: 44
                            implicitWidth: 44
                            implicitHeight: 44
                            Layout.alignment: Qt.AlignVCenter
                            Accessible.role: Accessible.Button
                            Accessible.name: playerContainer.playlistExpanded
                                             ? qsTr("Скрыть очередь")
                                             : qsTr("Показать очередь")

                            property bool selected: playerContainer.playlistExpanded
                            readonly property color iconColor: selected ? window.themeAccent : window.themeText

                            Rectangle {
                                anchors.centerIn: parent
                                width: 36; height: 36; radius: 18
                                color: {
                                    if (queueMouse.pressed)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                                    if (queueButton.selected)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                                    if (queueMouse.containsMouse)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                                    return window.themeCard
                                }
                                border.color: (queueMouse.pressed || queueButton.selected)
                                              ? window.themeAccent : window.themeBorder
                                border.width: 1
                                scale: queueMouse.pressed ? 0.96 : 1.0
                                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                                Canvas {
                                    id: queueIcon
                                    anchors.centerIn: parent
                                    width: 18; height: 18
                                    antialiasing: true
                                    onPaint: window.paintRoundIcon(getContext("2d"), "queue", queueButton.iconColor)
                                    Component.onCompleted: requestPaint()
                                }
                            }

                            MouseArea {
                                id: queueMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: playerContainer.playlistExpanded =
                                           !playerContainer.playlistExpanded
                            }

                            ToolTip.visible: queueMouse.containsMouse
                            ToolTip.delay: 500
                            ToolTip.text: playerContainer.playlistExpanded
                                          ? qsTr("Скрыть очередь")
                                          : qsTr("Показать очередь")

                            onIconColorChanged: queueIcon.requestPaint()
                        }
                    }

                    Slider {
                        id: seekSlider
                        Layout.fillWidth: true
                        from: 0
                        to: player.duration > 0 ? player.duration : 1
                        enabled: player.duration > 0

                        // Состояние выдвижной панели поиска.
                        // каждый seek сетевого потока — дорогая операция.
                        property real seekTarget: 0
                        onPressedChanged: {
                            if (pressed) {
                                seekTarget = value
                            } else {
                                // Жест завершён — перематываем один раз.
                                player.seek(seekTarget)
                            }
                        }
                        onMoved: {
                            seekTarget = value
                            // Одиночный тап по полосе может не выставлять
                            // pressed — тогда перематываем сразу (это один
                            // seek, а не десятки во время перетаскивания).
                            if (!pressed)
                                player.seek(value)
                        }

                        Binding {
                            target: seekSlider
                            property: "value"
                            value: player.position
                            when: !seekSlider.pressed
                        }
                    }

                    // Состояние выдвижной панели поиска.
                    // --- Шапка: поиск слева, статистика справа ---
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        // Custom round transport buttons (lightweight, no shaders/effects/continuous animations)
                        Item {
                            id: prevBtn
                            Layout.fillWidth: true
                            Layout.preferredHeight: 56
                            Layout.alignment: Qt.AlignVCenter
                            implicitWidth: 56
                            implicitHeight: 56
                            opacity: enabled ? 1.0 : 0.45
                            enabled: player.hasTrack
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Предыдущий трек")

                            Rectangle {
                                anchors.centerIn: parent
                                width: 48; height: 48; radius: 24
                                color: prevMouse.pressed ? Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                                                         : (prevMouse.containsMouse ? Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                                                                                    : window.themeCard)
                                border.color: prevMouse.pressed ? window.themeAccent : window.themeBorder
                                border.width: 1
                                scale: prevMouse.pressed ? 0.96 : 1.0
                                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                                Canvas {
                                    id: prevIcon
                                    anchors.centerIn: parent
                                    width: 18; height: 18
                                    antialiasing: true
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.reset()
                                        ctx.fillStyle = window.themeText
                                        ctx.fillRect(1, 2, 2, 14)
                                        ctx.beginPath(); ctx.moveTo(10, 2); ctx.lineTo(3, 9); ctx.lineTo(10, 16); ctx.closePath(); ctx.fill()
                                        ctx.beginPath(); ctx.moveTo(17, 2); ctx.lineTo(10, 9); ctx.lineTo(17, 16); ctx.closePath(); ctx.fill()
                                    }
                                    Component.onCompleted: requestPaint()
                                }
                            }

                            MouseArea {
                                id: prevMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                enabled: prevBtn.enabled
                                onClicked: player.playPrevious()
                            }

                            Connections { target: window; function onThemeTextChanged() { prevIcon.requestPaint() } }
                        }

                        Item {
                            id: playPauseBtn
                            Layout.fillWidth: true
                            Layout.preferredHeight: 64
                            Layout.alignment: Qt.AlignVCenter
                            implicitWidth: 64
                            implicitHeight: 64
                            Accessible.role: Accessible.Button
                            Accessible.name: player.playing ? qsTr("Пауза") : qsTr("Воспроизвести")

                            Rectangle {
                                anchors.centerIn: parent
                                width: 58; height: 58; radius: 29
                                color: playMouse.pressed ? Qt.darker(window.themeAccent, 1.15) : window.themeAccent
                                border.color: Qt.darker(window.themeAccent, 1.1)
                                border.width: 1
                                scale: playMouse.pressed ? 0.96 : 1.0
                                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                                Canvas {
                                    id: playPauseIcon
                                    anchors.centerIn: parent
                                    anchors.horizontalCenterOffset: player.playing ? 0 : 1
                                    width: 20; height: 20
                                    antialiasing: true
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.reset()
                                        ctx.fillStyle = window.themeOnAccent
                                        if (player.playing) {
                                            ctx.fillRect(3, 2, 4, 16)
                                            ctx.fillRect(13, 2, 4, 16)
                                        } else {
                                            ctx.beginPath()
                                            ctx.moveTo(4, 2); ctx.lineTo(18, 10); ctx.lineTo(4, 18)
                                            ctx.closePath()
                                            ctx.fill()
                                        }
                                    }
                                    Component.onCompleted: requestPaint()
                                }
                            }

                            MouseArea {
                                id: playMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: player.togglePlayPause()
                            }

                            Connections { target: player; function onPlayingChanged() { playPauseIcon.requestPaint() } }
                            Connections { target: window; function onThemeOnAccentChanged() { playPauseIcon.requestPaint() } }
                        }

                        Item {
                            id: nextBtn
                            Layout.fillWidth: true
                            Layout.preferredHeight: 56
                            Layout.alignment: Qt.AlignVCenter
                            implicitWidth: 56
                            implicitHeight: 56
                            opacity: enabled ? 1.0 : 0.45
                            enabled: player.hasTrack
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Следующий трек")

                            Rectangle {
                                anchors.centerIn: parent
                                width: 48; height: 48; radius: 24
                                color: nextMouse.pressed ? Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                                                         : (nextMouse.containsMouse ? Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                                                                                    : window.themeCard)
                                border.color: nextMouse.pressed ? window.themeAccent : window.themeBorder
                                border.width: 1
                                scale: nextMouse.pressed ? 0.96 : 1.0
                                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                                Canvas {
                                    id: nextIcon
                                    anchors.centerIn: parent
                                    width: 18; height: 18
                                    antialiasing: true
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.reset()
                                        ctx.fillStyle = window.themeText
                                        ctx.beginPath(); ctx.moveTo(1, 2); ctx.lineTo(8, 9); ctx.lineTo(1, 16); ctx.closePath(); ctx.fill()
                                        ctx.beginPath(); ctx.moveTo(8, 2); ctx.lineTo(15, 9); ctx.lineTo(8, 16); ctx.closePath(); ctx.fill()
                                        ctx.fillRect(15, 2, 2, 14)
                                    }
                                    Component.onCompleted: requestPaint()
                                }
                            }

                            MouseArea {
                                id: nextMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                enabled: nextBtn.enabled
                                onClicked: player.playNext()
                            }

                            Connections { target: window; function onThemeTextChanged() { nextIcon.requestPaint() } }
                        }
                        Item {
                            id: shuffleBtn
                            Layout.fillWidth: true
                            Layout.preferredHeight: 56
                            Layout.alignment: Qt.AlignVCenter
                            implicitWidth: 56
                            implicitHeight: 56
                            opacity: enabled ? 1.0 : 0.45
                            enabled: player.hasTrack
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Случайный порядок")

                            Rectangle {
                                anchors.centerIn: parent
                                width: 48; height: 48; radius: 24
                                color: {
                                    if (shuffleMouse.pressed)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.22)
                                    if (player.shuffleEnabled)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.16)
                                    if (shuffleMouse.containsMouse)
                                        return Qt.rgba(window.themeAccent.r, window.themeAccent.g, window.themeAccent.b, 0.10)
                                    return window.themeCard
                                }
                                border.color: (shuffleMouse.pressed || player.shuffleEnabled) ? window.themeAccent : window.themeBorder
                                border.width: 1
                                scale: shuffleMouse.pressed ? 0.96 : 1.0
                                Behavior on scale { NumberAnimation { duration: 70; easing.type: Easing.OutQuad } }

                                Canvas {
                                    id: shuffleIcon
                                    anchors.centerIn: parent
                                    width: 18; height: 18
                                    antialiasing: true
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.reset()
                                        ctx.strokeStyle = player.shuffleEnabled ? window.themeAccent : window.themeText
                                        ctx.fillStyle = ctx.strokeStyle
                                        ctx.lineWidth = 1.8
                                        ctx.lineCap = "round"
                                        ctx.lineJoin = "round"
                                        // top path: left to right with cross
                                        ctx.beginPath()
                                        ctx.moveTo(2, 5)
                                        ctx.lineTo(5, 5)
                                        ctx.lineTo(13, 13)
                                        ctx.lineTo(16, 13)
                                        ctx.stroke()
                                        // bottom path
                                        ctx.beginPath()
                                        ctx.moveTo(2, 13)
                                        ctx.lineTo(5, 13)
                                        ctx.lineTo(13, 5)
                                        ctx.lineTo(16, 5)
                                        ctx.stroke()
                                        // top arrow head
                                        ctx.beginPath()
                                        ctx.moveTo(13, 3)
                                        ctx.lineTo(16, 5)
                                        ctx.lineTo(13, 7)
                                        ctx.closePath()
                                        ctx.fill()
                                        // bottom arrow head
                                        ctx.beginPath()
                                        ctx.moveTo(13, 11)
                                        ctx.lineTo(16, 13)
                                        ctx.lineTo(13, 15)
                                        ctx.closePath()
                                        ctx.fill()
                                    }
                                    Component.onCompleted: requestPaint()
                                }
                            }

                            MouseArea {
                                id: shuffleMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                enabled: shuffleBtn.enabled
                                onClicked: player.toggleShuffle()
                            }

                            ToolTip.visible: shuffleMouse.containsMouse
                            ToolTip.delay: 800
                            ToolTip.text: player.shuffleEnabled
                                          ? qsTr("Выключить перемешивание")
                                          : qsTr("Перемешать плейлист")

                            Connections { target: window; function onThemeTextChanged() { shuffleIcon.requestPaint() } }
                            Connections { target: window; function onThemeAccentChanged() { shuffleIcon.requestPaint() } }
                            Connections { target: player; function onShuffleEnabledChanged() { shuffleIcon.requestPaint() } }
                        }
                    }
                }
            }
        }

        // --- Поиск (выезжает сверху вниз) ---
        Item {
            id: statsPage
            width: root.width
            height: root.height
            x: open ? 0 : width
            z: 100
            visible: open || x < width - 0.5

            property bool open: false
            property var stats: ({})
            property var listening: ({})

            // Состояние выдвижной панели поиска.
            // (в том числе для экранных дикторов и клавиатурной навигации).
            enabled: !yearStatsPage.open

            // Состояние выдвижной панели поиска.
            // layout и без тяжёлых эффектов — плавно и на слабых Android.
            Behavior on x {
                NumberAnimation {
                    duration: 280
                    easing.type: Easing.OutCubic
                }
            }

            readonly property bool fullyOpen: open && x <= 0.5

            function value(name) {
                const result = stats[name]
                return result === undefined ? 0 : result
            }

            function listeningValue(name) {
                const result = listening[name]
                return result === undefined ? 0 : result
            }

            function showStats() {
                // Скрываем экранную клавиатуру, если открыт поиск,
                // чтобы она не перекрывала статистику на Android.
                searchFocusTimer.stop()
                if (searchField.activeFocus)
                    searchField.focus = false

                yearStatsPage.closePage()
                stats = library.statistics()
                listening = listeningStats.overallStatistics()
                open = true
            }

            function closeStats() {
                yearStatsPage.closePage()
                open = false
            }

            Connections {
                target: library
                function onSongsChanged() {
                    if (statsPage.open)
                        statsPage.stats = library.statistics()
                }
            }

            Connections {
                target: listeningStats
                function onChanged() {
                    if (statsPage.open)
                        statsPage.listening = listeningStats.overallStatistics()
                    if (yearStatsPage.open && yearStatsPage.selectedYear >= 0)
                        yearStatsPage.stats =
                            listeningStats.yearStatistics(yearStatsPage.selectedYear)
                }
            }

            Connections {
                target: soundCloudClient
                function onErrorOccurred(message) {
                    soundcloudErrorLabel.text = message
                    soundcloudPlaylistErrorLabel.text = message
                }
                function onPlaylistReady(songs) {
                    soundcloudErrorLabel.text = ""
                    soundcloudPlaylistErrorLabel.text = ""
                    if (soundcloudPlaylistUrlField.text.trim().length > 0)
                        soundcloudPlaylistUrlField.text = ""
                    // Переходим на второй раздел, чтобы пользователь сразу увидел плейлист.
                    librarySectionsSwipe.currentIndex = 1
                }
            }

            Rectangle {
                anchors.fill: parent
                color: window.themeBackground
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                anchors.topMargin: 12 + root.SafeArea.margins.top
                anchors.bottomMargin: 12 + root.SafeArea.margins.bottom
                anchors.leftMargin: 12 + root.SafeArea.margins.left
                anchors.rightMargin: 12 + root.SafeArea.margins.right
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    ToolButton {
                        id: statsBackButton
                        text: "\u2190"
                        font.pixelSize: 18
                        onClicked: statsPage.closeStats()
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: qsTr("Назад")
                        Accessible.name: qsTr("Назад")
                    }

                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: qsTr("Статистика")
                        font.pixelSize: 18
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }

                    Item {
                        Layout.preferredWidth: statsBackButton.implicitWidth
                        Layout.preferredHeight: 1
                    }
                }

                Button {
                    Layout.fillWidth: true
                    text: qsTr("Выбрать год")
                    onClicked: yearStatsPage.showPage()
                    Accessible.name: qsTr("Выбрать год")
                }

                Flickable {
                    id: statsFlickable
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: width
                    contentHeight: statsColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true

                    ColumnLayout {
                        id: statsColumn
                        width: statsFlickable.width
                        spacing: 10

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            rowSpacing: 8
                            columnSpacing: 8

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 0

                                    Label {
                                        text: statsPage.value("tracks")
                                        font.pixelSize: 22
                                        font.bold: true
                                    }
                                    Label {
                                        text: qsTr("Треков")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 0

                                    Label {
                                        text: statsPage.value("artists")
                                        font.pixelSize: 22
                                        font.bold: true
                                    }
                                    Label {
                                        text: qsTr("Исполнителей")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 0

                                    Label {
                                        text: statsPage.value("mp3")
                                        font.pixelSize: 22
                                        font.bold: true
                                    }
                                    Label {
                                        text: qsTr("MP3")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 0

                                    Label {
                                        text: statsPage.value("flac")
                                        font.pixelSize: 22
                                        font.bold: true
                                    }
                                    Label {
                                        text: qsTr("FLAC")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: topArtistLayout.implicitHeight + 20
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: topArtistLayout
                                anchors.fill: parent
                                anchors.margins: 10
                                spacing: 2

                                Label {
                                    text: qsTr("Больше всего треков у")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: statsPage.value("topArtist") === ""
                                          ? qsTr("—")
                                          : statsPage.value("topArtist")
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    visible: statsPage.value("topArtistTracks") > 0
                                    text: qsTr("Треков: %1").arg(statsPage.value("topArtistTracks"))
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: allTimeLayout.implicitHeight + 20
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: allTimeLayout
                                anchors.fill: parent
                                anchors.margins: 10
                                spacing: 2

                                Label {
                                    text: qsTr("Всего прослушиваний")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }
                                Label {
                                    text: qsTr("Прослушиваний: %1")
                                          .arg(statsPage.listeningValue("plays"))
                                    font.pixelSize: 22
                                    font.bold: true
                                }
                                Label {
                                    text: window.formatDuration(
                                              statsPage.listeningValue("milliseconds"))
                                    color: window.themeMutedText
                                    font.pixelSize: 13
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    visible: statsPage.listeningValue("plays") > 0
                                     text: qsTr("Треков: %1, Исполнителей: %2")
                                          .arg(statsPage.listeningValue("uniqueSongs"))
                                          .arg(statsPage.listeningValue("uniqueArtists"))
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            rowSpacing: 8
                            columnSpacing: 8

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 96
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("SoundCloud")
                                        font.bold: true
                                        font.pixelSize: 13
                                    }
                                    Label {
                                        text: qsTr("Прослушиваний: %1")
                                              .arg(statsPage.listeningValue("soundcloudPlays"))
                                        font.pixelSize: 16
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: window.formatDuration(
                                                  statsPage.listeningValue("soundcloudMilliseconds"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: qsTr("Песен: %1")
                                              .arg(statsPage.listeningValue("soundcloudSongs"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 96
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("VK")
                                        font.bold: true
                                        font.pixelSize: 13
                                    }
                                    Label {
                                        text: qsTr("Прослушиваний: %1")
                                              .arg(statsPage.listeningValue("vkPlays"))
                                        font.pixelSize: 16
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: window.formatDuration(
                                                  statsPage.listeningValue("vkMilliseconds"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: qsTr("Песен: %1")
                                              .arg(statsPage.listeningValue("vkSongs"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 96
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Spotify")
                                        font.bold: true
                                        font.pixelSize: 13
                                    }
                                    Label {
                                        text: qsTr("Прослушиваний: %1")
                                              .arg(statsPage.listeningValue("spotifyPlays"))
                                        font.pixelSize: 16
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: window.formatDuration(
                                                  statsPage.listeningValue("spotifyMilliseconds"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: qsTr("Песен: %1")
                                              .arg(statsPage.listeningValue("spotifySongs"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 96
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Локальная библиотека")
                                        font.bold: true
                                        font.pixelSize: 13
                                    }
                                    Label {
                                        text: qsTr("Прослушиваний: %1")
                                              .arg(statsPage.listeningValue("localPlays"))
                                        font.pixelSize: 16
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: window.formatDuration(
                                                  statsPage.listeningValue("localMilliseconds"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: qsTr("Песен: %1")
                                              .arg(statsPage.listeningValue("localSongs"))
                                        color: window.themeMutedText
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: allTimeTopArtistLayout.implicitHeight + 20
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: allTimeTopArtistLayout
                                anchors.fill: parent
                                anchors.margins: 10
                                spacing: 2

                                Label {
                                    text: qsTr("Любимый исполнитель")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: statsPage.listeningValue("topArtist") === ""
                                          ? qsTr("—")
                                          : statsPage.listeningValue("topArtist")
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: statsPage.listeningValue("topArtistPlays") > 0
                                    text: qsTr("Прослушиваний: %1")
                                          .arg(statsPage.listeningValue("topArtistPlays"))
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: allTimeTopSongLayout.implicitHeight + 20
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: allTimeTopSongLayout
                                anchors.fill: parent
                                anchors.margins: 10
                                spacing: 2

                                Label {
                                    text: qsTr("Любимая песня")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: statsPage.listeningValue("topSong") === ""
                                          ? qsTr("—")
                                          : statsPage.listeningValue("topSong")
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    visible: statsPage.listeningValue("topSongArtist") !== ""
                                    text: statsPage.listeningValue("topSongArtist")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: statsPage.listeningValue("topSongPlays") > 0
                                     text: qsTr("Прослушиваний: %1 за %2")
                                          .arg(statsPage.listeningValue("topSongPlays"))
                                          .arg(window.formatDuration(
                                                   statsPage.listeningValue("topSongMilliseconds")))
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: statsPage.value("tracks") === 0
                            text: qsTr("Библиотека пуста. Выберите папку и откройте её на экране библиотеки.")
                            wrapMode: Text.Wrap
                            color: window.themeMutedText
                        }

                        Item {
                            Layout.fillHeight: true
                        }
                    }
                }
            }
        }

        // --- Поиск (выезжает сверху вниз) ---
        Item {
            id: settingsPage
            width: root.width
            height: root.height
            x: open ? 0 : width
            z: 100
            visible: open || x < width - 0.5

            property bool open: false
            readonly property bool fullyOpen: open && x <= 0.5

            Behavior on x {
                NumberAnimation {
                    duration: 280
                    easing.type: Easing.OutCubic
                }
            }

            function showSettings() {
                searchFocusTimer.stop()
                if (searchField.activeFocus)
                    searchField.focus = false
                open = true
            }

            function closeSettings() {
                open = false
            }

            Rectangle {
                anchors.fill: parent
                color: window.themeBackground
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                anchors.topMargin: 12 + root.SafeArea.margins.top
                anchors.bottomMargin: 12 + root.SafeArea.margins.bottom
                anchors.leftMargin: 12 + root.SafeArea.margins.left
                anchors.rightMargin: 12 + root.SafeArea.margins.right
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    ToolButton {
                        id: settingsBackButton
                        text: "\u2190"
                        font.pixelSize: 18
                        onClicked: settingsPage.closeSettings()
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: qsTr("Назад")
                    Accessible.name: qsTr("Назад")
                }

                Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: qsTr("Настройки")
                        font.pixelSize: 18
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }

                    Item {
                        Layout.preferredWidth: settingsBackButton.implicitWidth
                        Layout.preferredHeight: 1
                    }
                }

                Flickable {
                    id: settingsFlickable
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: width
                    contentHeight: settingsColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true

                    ColumnLayout {
                        id: settingsColumn
                        width: settingsFlickable.width
                        spacing: 10


                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: libraryFolderLayout.implicitHeight + 24
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: libraryFolderLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("Папка с музыкой")
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: library.statusText
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                Button {
                                    Layout.fillWidth: true
                                    text: library.scanning ? qsTr("Сканирование…") : qsTr("Выбрать папку")
                                    enabled: !library.scanning
                                    onClicked: library.chooseFolder()
                                }

                                Button {
                                    Layout.fillWidth: true
                                    text: library.scanning
                                          ? qsTr("Сканирование...")
                                          : qsTr("Пересканировать папку")
                                    enabled: !library.scanning
                                    onClicked: library.rescan()
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: statsSettingsLayout.implicitHeight + 24
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: statsSettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("Статистика прослушивания")
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("История прослушивания хранится локально на этом устройстве.")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                Button {
                                    Layout.fillWidth: true
                                    text: qsTr("Сбросить статистику")
                                    onClicked: resetStatsDialog.open()
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: soundcloudSettingsLayout.implicitHeight + 24
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: soundcloudSettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("SoundCloud")
                                    font.bold: true
                                }


                                Label {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 6
                                    text: qsTr("SoundCloud client_id (если загрузка не работает)")
                                    font.pixelSize: 12
                                    color: window.themeText
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    TextField {
                                        id: soundcloudClientIdField
                                        Layout.fillWidth: true
                                        placeholderText: qsTr("Вставьте client_id")
                                        selectByMouse: true
                                        echoMode: TextInput.PasswordEchoOnEdit
                                        text: soundCloudClient.clientId
                                    }

                                    Button {
                                        text: qsTr("Применить")
                                        enabled: soundcloudClientIdField.text.trim().length > 0
                                        onClicked: {
                                            soundCloudClient.clientId = soundcloudClientIdField.text.trim()
                                            soundcloudErrorLabel.text = qsTr("client_id сохранён.")
                                        }
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Если треки не грузятся, возьмите client_id из запросов api-v2.soundcloud.com в браузере.")

                                    color: window.themeMutedText
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }


                                Button {
                                    Layout.fillWidth: true
                                    visible: soundCloudClient.active
                                    text: qsTr("Вернуться к локальной библиотеке")
                                    onClicked: {
                                        soundCloudClient.deactivate()
                                        soundcloudErrorLabel.text = ""
                                    }
                                }

                                Label {
                                    id: soundcloudErrorLabel
                                    Layout.fillWidth: true
                                    visible: text.length > 0
                                    color: window.themeError
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                        }


                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: spotifySettingsLayout.implicitHeight + 24
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: spotifySettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("Spotify")
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    visible: yearStatsPage.years.length === 0
                                text: qsTr("Пока нет данных для статистики по годам.")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 6
                                    text: qsTr("Spotify access token (необязательно, если клиент уже настроен)")
                                    font.pixelSize: 12
                                    color: window.themeText
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    TextField {
                                        id: spotifyTokenField
                                        Layout.fillWidth: true
                                        placeholderText: qsTr("Вставьте access token")
                                        selectByMouse: true
                                        echoMode: TextInput.PasswordEchoOnEdit
                                        text: spotifyClient.accessToken
                                    }

                                    Button {
                                        text: qsTr("Применить")
                                        onClicked: {
                                            spotifyClient.accessToken = spotifyTokenField.text.trim()
                                        }
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Можно вставить Bearer-токен или строку с access_token=... после авторизации вручную.")
                                    color: window.themeMutedText
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }

                                Button {
                                    Layout.fillWidth: true
                                    visible: spotifyClient.active
                                    text: qsTr("Отключить и очистить библиотеку")
                                    onClicked: {
                                        spotifyClient.deactivate()
                                        spotifyErrorLabel.text = ""
                                    }
                                }

                                Label {
                                    id: spotifyErrorLabel
                                    Layout.fillWidth: true
                                    visible: text.length > 0
                                    text: spotifyClient.searchError
                                    color: window.themeError
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: vkSettingsLayout.implicitHeight + 24
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: vkSettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("VK")
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("На desktop вход в VK через браузер не работает. Можно вручную взять web-token из localStorage на vk.ru в Firefox/Zen. " +
                                               "Откройте vk.ru, F12 -> Console и выполните команду ниже. " +
                                               "Если Cookies не помогли, проверьте access_token и повторите попытку.")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                TextEdit {
                                    id: vkDesktopCopyCommand
                                    Layout.fillWidth: true
                                    readOnly: true
                                    selectByMouse: true
                                    text: "copy(localStorage['6287487:web_token:login:auth'])"
                                    color: window.themeAccent
                                    font.pixelSize: 12
                                    font.family: "Consolas"
                                    wrapMode: Text.Wrap
                                    selectionColor: window.themeAccent
                                    selectedTextColor: "#ffffff"

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            vkDesktopCopyCommand.selectAll()
                                            vkDesktopCopyCommand.copy()
                                            vkDesktopCopyCommand.deselect()
                                            vkDesktopCopyHint.visible = true
                                            vkDesktopCopyHintTimer.restart()
                                        }
                                    }
                                }

                                Label {
                                    id: vkDesktopCopyHint
                                    Layout.fillWidth: true
                                    visible: false
                                    text: qsTr("Скопировано")
                                    color: window.themeMutedText
                                    font.pixelSize: 11
                                }

                                Timer {
                                    id: vkDesktopCopyHintTimer
                                    interval: 1500
                                    repeat: false
                                    onTriggered: vkDesktopCopyHint.visible = false
                                }

                                TextField {
                                    id: vkCookiePField
                                    Layout.fillWidth: true
                                    placeholderText: qsTr("Cookie p")
                                    selectByMouse: true
                                    echoMode: TextInput.PasswordEchoOnEdit
                                    inputMethodHints: Qt.ImhNoPredictiveText
                                    text: vkClient.webCookieP
                                }

                                TextField {
                                    id: vkCookieRemixsidField
                                    Layout.fillWidth: true
                                    placeholderText: qsTr("remixsid cookie (необязательно)")
                                    selectByMouse: true
                                    echoMode: TextInput.PasswordEchoOnEdit
                                    inputMethodHints: Qt.ImhNoPredictiveText
                                    text: vkClient.webCookieRemixsid
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Берётся из браузера (Firefox/Zen): vk.ru -> F12 -> Network -> запрос к api.vk.ru -> Request Headers -> Cookie. Нужны поля p и remixsid.")
                                    color: window.themeMutedText
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap

                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr ("На Android вход в VK через браузер может не работать. Используйте ручной ввод web-token. " +
                                                 "Можно взять token из localStorage на vk.ru/music -> Console и выполнить команду ниже.")
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                TextEdit {
                                    id: vkAndroidCopyCommand
                                    Layout.fillWidth: true
                                    readOnly: true
                                    selectByMouse: true
                                    text: "copy(localStorage['6287487:web_token:login:auth'])"
                                    color: window.themeAccent
                                    font.pixelSize: 12
                                    font.family: "Consolas"
                                    wrapMode: Text.Wrap
                                    selectionColor: window.themeAccent
                                    selectedTextColor: "#ffffff"

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            vkAndroidCopyCommand.selectAll()
                                            vkAndroidCopyCommand.copy()
                                            vkAndroidCopyCommand.deselect()
                                            vkAndroidCopyHint.visible = true
                                            vkAndroidCopyHintTimer.restart()
                                        }
                                    }
                                }

                                Label {
                                    id: vkAndroidCopyHint
                                    Layout.fillWidth: true
                                    visible: false
                                    text: qsTr("Скопировано")
                                    color: window.themeMutedText
                                    font.pixelSize: 11
                                }

                                Timer {
                                    id: vkAndroidCopyHintTimer
                                    interval: 1500
                                    repeat: false
                                    onTriggered: vkAndroidCopyHint.visible = false
                                }
                                TextField {
                                    id: vkWebTokenField
                                    Layout.fillWidth: true
                                    placeholderText: qsTr("Web-token (vk1.a...)")
                                    selectByMouse: true
                                    echoMode: TextInput.PasswordEchoOnEdit
                                    inputMethodHints: Qt.ImhNoPredictiveText
                                    text: vkClient.webToken
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Web-token используется для поиска и воспроизведения. Если он есть, cookies/access_token не обязательны.")

                                    color: window.themeMutedText
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }

                                TextField {
                                    id: vkAccessTokenField
                                    Layout.fillWidth: true
                                    placeholderText: qsTr("VK access token (необязательно)")
                                    selectByMouse: true
                                    echoMode: TextInput.PasswordEchoOnEdit
                                    inputMethodHints: Qt.ImhNoPredictiveText
                                    text: vkClient.accessToken
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    Button {
                                        Layout.fillWidth: true
                                        text: qsTr("Сохранить")
                                        enabled: vkCookieRemixsidField.text.trim().length > 0
                                                 || vkWebTokenField.text.trim().length > 0
                                                 || vkAccessTokenField.text.trim().length > 0
                                        onClicked: {
                                            vkClient.webCookieP =
                                                vkCookiePField.text.trim()
                                            vkClient.webCookieRemixsid =
                                                vkCookieRemixsidField.text.trim()
                                            vkClient.webToken =
                                                vkWebTokenField.text.trim()
                                            vkClient.accessToken =
                                                vkAccessTokenField.text.trim()
                                            if (vkClient.webToken.toLowerCase()
                                                    .startsWith("anonym.")) {
                                                vkErrorLabel.text =
                                                    qsTr("Внимание, токен начинается с anonym.: VK вернул гостевой токен. " +
                                                         "Возьмите web-token из localStorage['6287487:web_token:login:auth'].")
                                            } else {
                                                vkErrorLabel.text = qsTr("Данные сохранены.")
                                            }
                                            if (window.vkSearchEnabled)
                                                window.applySearch()
                                        }
                                    }

                                    Button {
                                        visible: vkClient.webCookieP.length > 0
                                                 || vkClient.webCookieRemixsid.length > 0
                                                 || vkClient.webToken.length > 0
                                                 || vkClient.accessToken.length > 0
                                        text: qsTr("Очистить")
                                        onClicked: {
                                            vkClient.webCookieP = ""
                                            vkClient.webCookieRemixsid = ""
                                            vkClient.webToken = ""
                                            vkClient.accessToken = ""
                                            vkCookiePField.text = ""
                                            vkCookieRemixsidField.text = ""
                                            vkWebTokenField.text = ""
                                            vkAccessTokenField.text = ""
                                            vkErrorLabel.text = ""
                                            if (window.vkSearchEnabled)
                                                window.applySearch()
                                        }
                                    }
                                }

                                Button {
                                    Layout.fillWidth: true
                                    visible: vkClient.loginSupported
                                    enabled: !vkClient.loginInProgress
                                    text: vkClient.loginInProgress
                                          ? qsTr("Вход в VK...")
                                          : qsTr("Войти в VK (браузер)")
                                    onClicked: vkClient.loginInBrowser()
                                }

                                Button {
                                    Layout.fillWidth: true
                                    visible: !vkClient.loginSupported
                                    text: qsTr("Взять web-token из браузера")
                                    onClicked: {
                                        if (vkClient.importBrowserToken()) {
                                            vkWebTokenField.text = vkClient.webToken
                                            vkErrorLabel.text =
                                                qsTr("Ок: импортирован web-token.")
                                            if (window.vkSearchEnabled)
                                                window.applySearch()
                                        } else {
                                            vkErrorLabel.text =
                                                qsTr("Токен не найден в браузере. "
                                                     + "Войдите в vk.ru в Firefox или Zen и "
                                                     + "попробуйте снова.")
                                        }
                                    }
                                }

                                Button {
                                    Layout.fillWidth: true
                                    visible: vkClient.active
                                    text: qsTr("Вернуться к локальной библиотеке")
                                    onClicked: {
                                        vkClient.deactivate()
                                        vkErrorLabel.text = ""
                                    }
                                }

                                Connections {
                                    target: vkClient
                                    function onWebTokenChanged() {
                                        if (vkClient.webToken.length > 0)
                                            vkWebTokenField.text = vkClient.webToken
                                    }
                                    function onLoginInProgressChanged() {
                                        if (!vkClient.loginInProgress
                                                && vkClient.webToken.length > 0) {
                                            vkWebTokenField.text = vkClient.webToken
                                            vkErrorLabel.text = qsTr("Ок: импортирован web-token.")
                                            if (window.vkSearchEnabled)
                                                window.applySearch()
                                        }
                                    }
                                    function onSearchErrorChanged() {
                                        if (vkClient.searchError.length > 0)
                                            vkErrorLabel.text = vkClient.searchError
                                    }
                                }
                                Label {
                                    id: vkErrorLabel
                                    Layout.fillWidth: true
                                    visible: text.length > 0
                                    color: text === qsTr("—")
                                                   || text === qsTr("Ок: импортирован web-token.")
                                           ? window.themeMutedText : window.themeError
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: downloadSettingsLayout.implicitHeight + 24
                            radius: 8
                            color: window.themeCard
                            border.color: window.themeBorder
                            border.width: 1

                            ColumnLayout {
                                id: downloadSettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("Загрузки")
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Папка для скачанных треков.")
                                    color: downloader.hasFolder ? window.themeMutedText
                                                                : window.themeError
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                Button {
                                    Layout.fillWidth: true
                                    text: qsTr("Выбрать папку для загрузок")
                                    onClicked: downloader.chooseDownloadFolder()
                                }

                                Button {
                                    Layout.fillWidth: true
                                    visible: downloader.hasFolder
                                    enabled: !downloader.indexScanning
                                    text: downloader.indexScanning
                                          ? qsTr("Проверка папки загрузок...")
                                          : qsTr("Проверить папку загрузок")
                                    onClicked: downloader.refreshDownloadIndex()
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Скачано треков: %1").arg(downloader.downloadedCount)
                                    color: window.themeMutedText
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                // Состояние выдвижной панели поиска.
                                // '>?:? ??"->?  --" -'"" -''><??
                                // Кнопка очереди — справа в плеере.
                                Button {
                                    Layout.fillWidth: true
                                    visible: downloader.downloadedKeys.length > 0
                                    text: qsTr("Очистить список загрузок")
                                    onClicked: downloader.clearDownloadedHistory()
                                }

                                Label {
                                    Layout.fillWidth: true
                                    visible: text.length > 0
                                    text: downloader.errorText.length > 0
                                          ? downloader.errorText
                                          : downloader.statusText
                                    color: downloader.errorText.length > 0
                                           ? window.themeError
                                           : window.themeMutedText
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            text: qsTr("SomeSic 0.1\nМузыкальный каталог и плеер.")
                            color: window.themeMutedText
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                        }

                        Item {
                            Layout.fillHeight: true
                        }
                    }
                }
            }

            Dialog {
                id: resetStatsDialog
                parent: Overlay.overlay
                // implicitHeight (-''"-'':' QML -'' -"?"), -????"
                x: Math.round((parent.width - width) / 2)
                y: Math.round((parent.height - height) / 2)
                width: Math.min(360, window.width - 48)
                modal: true
                title: qsTr("Сбросить статистику?")
                standardButtons: Dialog.Yes | Dialog.No

                onAccepted: listeningStats.reset()

                contentItem: Label {
                    text: qsTr("Будут удалены все данные о прослушиваниях за все годы. "
                               + "Это действие нельзя отменить.")
                    wrapMode: Text.Wrap
                    width: resetStatsDialog.availableWidth
                }
            }
        }

        }
        // --- Поиск (выезжает сверху вниз) ---
        Item {
            id: yearStatsPage
            width: root.width
            height: root.height
            x: open ? 0 : width
            z: 110
            visible: open || x < width - 0.5

            property bool open: false
            property var years: []
            property int selectedYear: -1
            property var stats: ({})

            Behavior on x {
                NumberAnimation {
                    duration: 280
                    easing.type: Easing.OutCubic
                }
            }

            function showPage() {
                years = listeningStats.availableYears()
                selectedYear = -1
                stats = ({})
                open = true
            }

            function closePage() {
                open = false
            }

            function selectYear(year) {
                selectedYear = year
                stats = listeningStats.yearStatistics(year)
            }

            function value(name) {
                const result = stats[name]
                return result === undefined ? 0 : result
            }

            Rectangle {
                anchors.fill: parent
                color: window.themeBackground
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                anchors.topMargin: 12 + root.SafeArea.margins.top
                anchors.bottomMargin: 12 + root.SafeArea.margins.bottom
                anchors.leftMargin: 12 + root.SafeArea.margins.left
                anchors.rightMargin: 12 + root.SafeArea.margins.right
                spacing: 12

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    ToolButton {
                        id: yearStatsBackButton
                        text: "\u2190"
                        font.pixelSize: 18
                        onClicked: yearStatsPage.closePage()
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: yearStatsPage.selectedYear >= 0
                                      ? qsTr("К поиску лет")
                                      : qsTr("Назад к статистике")
                    }

                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: yearStatsPage.selectedYear >= 0
                              ? qsTr("Статистика за %1").arg(yearStatsPage.selectedYear)
                              : qsTr("Статистика за год")
                        font.pixelSize: 18
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Item {
                        Layout.preferredWidth: yearStatsBackButton.implicitWidth
                        Layout.preferredHeight: 1
                    }
                }

                Flickable {
                    id: yearStatsFlickable
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: width
                    contentHeight: yearStatsColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true

                    ColumnLayout {
                        id: yearStatsColumn
                        width: yearStatsFlickable.width
                        spacing: 10

                        // --- Выбор года ---
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: yearStatsPage.selectedYear < 0
                            Layout.preferredHeight: visible ? implicitHeight : 0
                            spacing: 8

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Выберите год")
                                font.bold: true
                                font.pixelSize: 16
                            }

                            Repeater {
                                model: yearStatsPage.years

                                delegate: Button {
                                    Layout.fillWidth: true
                                    text: modelData
                                    onClicked: yearStatsPage.selectYear(modelData)
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: yearStatsPage.years.length === 0
                                text: qsTr("Пока нет данных для статистики по годам.")
                                color: window.themeMutedText
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }

                        // --- Статистика за выбранный год ---
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: yearStatsPage.selectedYear >= 0
                            Layout.preferredHeight: visible ? implicitHeight : 0
                            spacing: 10

                            Button {
                                Layout.fillWidth: true
                                text: qsTr("Выбрать другой год")
                                onClicked: yearStatsPage.selectedYear = -1
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: !yearStatsPage.value("hasData")
                                text: qsTr("За этот год пока нет прослушиваний.")
                                color: window.themeMutedText
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: yearTotalLayout.implicitHeight + 20
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    id: yearTotalLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Всего прослушиваний")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                    Label {
                                        text: yearStatsPage.value("plays")
                                        font.pixelSize: 22
                                        font.bold: true
                                    }
                                    Label {
                                        text: window.formatDuration(yearStatsPage.value("milliseconds"))
                                        color: window.themeMutedText
                                        font.pixelSize: 13
                                    }
                                }
                            }

                            // Состояние выдвижной панели поиска.
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                rowSpacing: 8
                                columnSpacing: 8

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 92
                                    radius: 8
                                    color: window.themeCard
                                    border.color: window.themeBorder
                                    border.width: 1

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 2

                                        Label {
                                            text: qsTr("SoundCloud")
                                            font.bold: true
                                            font.pixelSize: 13
                                        }
                                        Label {
                                            text: qsTr("Прослушиваний: %1")
                                                  .arg(yearStatsPage.value("soundcloudPlays"))
                                            font.pixelSize: 16
                                            font.bold: true
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            text: window.formatDuration(
                                                      yearStatsPage.value("soundcloudMilliseconds"))
                                            color: window.themeMutedText
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 92
                                    radius: 8
                                    color: window.themeCard
                                    border.color: window.themeBorder
                                    border.width: 1

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 2

                                        Label {
                                            text: qsTr("VK")
                                            font.bold: true
                                            font.pixelSize: 13
                                        }
                                        Label {
                                            text: qsTr("Прослушиваний: %1")
                                                  .arg(yearStatsPage.value("vkPlays"))
                                            font.pixelSize: 16
                                            font.bold: true
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            text: window.formatDuration(
                                                      yearStatsPage.value("vkMilliseconds"))
                                            color: window.themeMutedText
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 92
                                    radius: 8
                                    color: window.themeCard
                                    border.color: window.themeBorder
                                    border.width: 1

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 2

                                        Label {
                                            text: qsTr("Spotify")
                                            font.bold: true
                                            font.pixelSize: 13
                                        }
                                        Label {
                                            text: qsTr("Прослушиваний: %1")
                                                  .arg(yearStatsPage.value("spotifyPlays"))
                                            font.pixelSize: 16
                                            font.bold: true
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            text: window.formatDuration(
                                                      yearStatsPage.value("spotifyMilliseconds"))
                                            color: window.themeMutedText
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 92
                                    radius: 8
                                    color: window.themeCard
                                    border.color: window.themeBorder
                                    border.width: 1

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 2

                                        Label {
                                            text: qsTr("Локальная библиотека")
                                            font.bold: true
                                            font.pixelSize: 13
                                        }
                                        Label {
                                            text: qsTr("Прослушиваний: %1")
                                                  .arg(yearStatsPage.value("localPlays"))
                                            font.pixelSize: 16
                                            font.bold: true
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            text: window.formatDuration(
                                                      yearStatsPage.value("localMilliseconds"))
                                            color: window.themeMutedText
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: favoriteArtistLayout.implicitHeight + 20
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    id: favoriteArtistLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Любимый исполнитель")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: yearStatsPage.value("topArtist") === ""
                                              ? "—"
                                              : yearStatsPage.value("topArtist")
                                        font.pixelSize: 18
                                        font.bold: true
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        visible: yearStatsPage.value("topArtistPlays") > 0
                                        text: qsTr("Прослушиваний: %1")
                                              .arg(yearStatsPage.value("topArtistPlays"))
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: favoriteSongLayout.implicitHeight + 20
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    id: favoriteSongLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Любимая песня")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: yearStatsPage.value("topSong") === ""
                                              ? "—"
                                              : yearStatsPage.value("topSong")
                                        font.pixelSize: 18
                                        font.bold: true
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        visible: yearStatsPage.value("topSongArtist") !== ""
                                        text: yearStatsPage.value("topSongArtist")
                                        color: window.themeMutedText
                                        font.pixelSize: 13
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        visible: yearStatsPage.value("topSongPlays") > 0
                                        text: qsTr("Прослушиваний: %1 за %2")
                                              .arg(yearStatsPage.value("topSongPlays"))
                                              .arg(window.formatDuration(
                                                       yearStatsPage.value("topSongMilliseconds")))
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                rowSpacing: 8
                                columnSpacing: 8

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 72
                                    radius: 8
                                    color: window.themeCard
                                    border.color: window.themeBorder
                                    border.width: 1

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 0

                                        Label {
                                            text: yearStatsPage.value("uniqueSongs")
                                            font.pixelSize: 20
                                            font.bold: true
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Уникальных треков")
                                            color: window.themeMutedText
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 72
                                    radius: 8
                                    color: window.themeCard
                                    border.color: window.themeBorder
                                    border.width: 1

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 0

                                        Label {
                                            text: yearStatsPage.value("uniqueArtists")
                                            font.pixelSize: 20
                                            font.bold: true
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Уникальных исполнителей")
                                            color: window.themeMutedText
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: topSoundCloudLayout.implicitHeight + 20
                                visible: topSoundCloudRepeater.count > 0
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    id: topSoundCloudLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 6

                                    Label {
                                        text: qsTr("Топ SoundCloud песен")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }

                                    Repeater {
                                        id: topSoundCloudRepeater
                                        model: yearStatsPage.value("topSoundCloudSongs")

                                        delegate: RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Label {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: modelData.title + " — " + modelData.artist
                                                font.pixelSize: 13
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                text: qsTr("%1  %2")
                                                      .arg(modelData.plays)
                                                      .arg(window.formatDuration(modelData.milliseconds))
                                                color: window.themeMutedText
                                                font.pixelSize: 12
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: topVkLayout.implicitHeight + 20
                                visible: topVkRepeater.count > 0
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    id: topVkLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 6

                                    Label {
                                        text: qsTr("Топ VK песен")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }

                                    Repeater {
                                        id: topVkRepeater
                                        model: yearStatsPage.value("topVkSongs")

                                        delegate: RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Label {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: modelData.title + " — " + modelData.artist
                                                font.pixelSize: 13
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                text: qsTr("%1  %2")
                                                      .arg(modelData.plays)
                                                      .arg(window.formatDuration(modelData.milliseconds))
                                                color: window.themeMutedText
                                                font.pixelSize: 12
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: topSpotifyLayout.implicitHeight + 20
                                visible: topSpotifyRepeater.count > 0
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    id: topSpotifyLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 6

                                    Label {
                                        text: qsTr("Топ Spotify песен")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }

                                    Repeater {
                                        id: topSpotifyRepeater
                                        model: yearStatsPage.value("topSpotifySongs")

                                        delegate: RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Label {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: modelData.title + " — " + modelData.artist
                                                font.pixelSize: 13
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                text: qsTr("%1  %2")
                                                      .arg(modelData.plays)
                                                      .arg(window.formatDuration(modelData.milliseconds))
                                                color: window.themeMutedText
                                                font.pixelSize: 12
                                            }
                                        }
                                    }
                                }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: topSongsLayout.implicitHeight + 20
                                radius: 8
                                color: window.themeCard
                                border.color: window.themeBorder
                                border.width: 1

                                ColumnLayout {
                                    id: topSongsLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 6

                                    Label {
                                        text: qsTr("Топ песен")
                                        color: window.themeMutedText
                                    }

                                    Repeater {
                                        id: topSongsRepeater
                                        model: yearStatsPage.value("topSongs")

                                        delegate: RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Label {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: modelData.title + " — " + modelData.artist
                                                font.pixelSize: 13
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                text: qsTr("%1 %2")
                                                      .arg(modelData.plays)
                                                      .arg(window.formatDuration(modelData.milliseconds))
                                                color: window.themeMutedText
                                                font.pixelSize: 12
                                            }
                                        }
                                    }

                                    Label {
                                        visible: topSongsRepeater.count === 0
                                        text: qsTr("Пока нет данных")
                                        color: window.themeMutedText
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Item {
                                Layout.fillHeight: true
                            }
                        }
                    }
                }
            }
        }

        // Startup loading overlay: circular progress, no text.
        Rectangle {
            id: startupOverlay
            anchors.fill: parent
            visible: opacity > 0.01
            opacity: window.startupDone ? 0 : 1
            color: window.themeBackground
            z: 999
            enabled: !window.startupDone

            Behavior on opacity { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
            MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; hoverEnabled: true }

            Item {
                id: startupRing
                anchors.centerIn: parent
                width: 132
                height: 132
                property real progress: Math.min(1, Math.max(0, window.startupProgress))

                Canvas {
                    id: startupCanvas
                    anchors.fill: parent
                    antialiasing: true
                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.reset()
                        var cx = width / 2
                        var cy = height / 2
                        var r = Math.min(width, height) / 2 - 8
                        var start = -Math.PI / 2
                        var end = start + (Math.PI * 2 * startupRing.progress)
                        ctx.beginPath()
                        ctx.arc(cx, cy, r, 0, Math.PI * 2, false)
                        ctx.lineWidth = 6
                        ctx.strokeStyle = window.darkTheme ? "#2d333d" : "#d9dde3"
                        ctx.lineCap = "round"
                        ctx.stroke()
                        if (startupRing.progress > 0.001) {
                            ctx.beginPath()
                            ctx.arc(cx, cy, r, start, end, false)
                            ctx.lineWidth = 6
                            ctx.strokeStyle = window.themeAccent
                            ctx.lineCap = "round"
                            ctx.stroke()
                        }
                    }
                    Connections {
                        target: window
                        function onStartupProgressChanged() { startupCanvas.requestPaint() }
                        function onDarkThemeChanged() { startupCanvas.requestPaint() }
                    }
                    Component.onCompleted: requestPaint()
                }

                Rectangle {
                    anchors.centerIn: parent
                    width: 84; height: 84; radius: 42
                    color: window.themeCard
                    border.color: window.themeBorder
                    border.width: 1
                    Label { anchors.centerIn: parent; text: "\u266A"; font.pixelSize: 34; color: window.themeAccent }
                }
            }
        }
}
