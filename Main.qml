import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window
    width: 640
    height: 480
    minimumWidth: 320
    minimumHeight: 240
    visible: true
    title: qsTr("SomeSic")

    // Состояние выдвижной панели поиска.
    property bool searchOpen: false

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
            library.songs.searchText = ""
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

            // Когда экран статистики или настроек полностью открыт, главный
            // экран не рисуется: экономия GPU/батареи на Android.
            visible: !statsPage.fullyOpen && !settingsPage.fullyOpen

            // --- Шапка: поиск слева, статистика справа ---
            RowLayout {
                Layout.fillWidth: true
                spacing: 4

                ToolButton {
                    id: searchButton
                    text: "🔍"
                    font.pixelSize: 18
                    highlighted: window.searchOpen
                    onClicked: window.setSearchOpen(!window.searchOpen)
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: window.searchOpen
                                  ? qsTr("Скрыть поиск")
                                  : qsTr("Показать поиск")
                    Accessible.name: qsTr("Поиск")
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

                ToolButton {
                    id: settingsButton
                    text: "⚙"
                    font.pixelSize: 18
                    enabled: !statsPage.open && !settingsPage.open
                    onClicked: settingsPage.showSettings()
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Настройки")
                    Accessible.name: qsTr("Настройки")
                }

                ToolButton {
                    id: statsButton
                    text: "📊"
                    font.pixelSize: 18
                    enabled: !statsPage.open && !settingsPage.open
                    onClicked: statsPage.showStats()
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: qsTr("Статистика")
                    Accessible.name: qsTr("Статистика")
                }
            }

            // --- Поиск (выезжает сверху вниз) ---
            Item {
                id: searchPanel
                Layout.fillWidth: true
                Layout.preferredHeight: window.searchOpen ? searchRow.implicitHeight : 0
                // Пока панель «схлопнута», её содержимое не рисуется
                // и не создаёт лишнюю нагрузку.
                visible: Layout.preferredHeight > 0.5
                clip: true

                // Анимируем только высоту небольшой панели.
                // Список треков при этом не пересоздаётся.
                Behavior on Layout.preferredHeight {
                    NumberAnimation {
                        duration: 220
                        easing.type: Easing.OutCubic
                    }
                }

                RowLayout {
                    id: searchRow
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    spacing: 4

                    TextField {
                        id: searchField
                        Layout.fillWidth: true
                        placeholderText: qsTr("Поиск по названию или исполнителю")
                        selectByMouse: true

                        Timer {
                            id: searchDebounce
                            interval: 100
                            repeat: false
                            onTriggered: library.songs.searchText = searchField.text
                        }

                        onTextChanged: searchDebounce.restart()
                        onAccepted: {
                            searchDebounce.stop()
                            library.songs.searchText = searchField.text
                        }
                    }

                    ToolButton {
                        visible: searchField.text.length > 0
                        text: "✕"
                        font.pixelSize: 14
                        onClicked: {
                            searchField.text = ""
                            searchDebounce.stop()
                            library.songs.searchText = ""
                        }
                        Accessible.name: qsTr("Очистить поиск")
                    }
                }
            }

            Label {
                visible: window.searchOpen && library.songs.hasQuery && songsView.count > 0
                Layout.fillWidth: true
                text: qsTr("Совпадений: %1 из %2")
                        .arg(library.songs.matchCount)
                        .arg(songsView.count)
                color: window.palette.mid
                font.pixelSize: 12
                horizontalAlignment: Text.AlignRight
            }

            Button {
                Layout.fillWidth: true
                text: library.scanning ? qsTr("Сканирование…") : qsTr("Выбрать папку")
                enabled: !library.scanning
                onClicked: library.chooseFolder()
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    id: songsView
                    anchors.fill: parent
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: library.songs

                    ScrollBar.vertical: ScrollBar { }

                    delegate: ItemDelegate {
                        id: songDelegate
                        required property string title
                        required property string artist
                        required property string source
                        required property bool matched

                        width: songsView.width
                        highlighted: player.source === source
                        onClicked: {
                            // Локальная песня должна вернуть локальный
                            // плейлист, даже если сейчас активен SoundCloud.
                            if (soundCloudClient.active || soundCloudClient.loading)
                                soundCloudClient.deactivate()
                            player.play(source, title, artist)
                        }

                        background: Rectangle {
                            color: {
                                if (songDelegate.highlighted)
                                    return window.palette.highlight
                                if (library.songs.hasQuery && songDelegate.matched)
                                    return Qt.rgba(window.palette.highlight.r,
                                                   window.palette.highlight.g,
                                                   window.palette.highlight.b,
                                                   0.20)
                                return "transparent"
                            }
                        }

                        contentItem: Column {
                            spacing: 2

                            Text {
                                width: parent.width
                                text: songDelegate.title
                                color: songDelegate.highlighted ? window.palette.highlightedText
                                                                : window.palette.text
                                font.bold: true
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                text: songDelegate.artist
                                color: songDelegate.highlighted ? window.palette.highlightedText
                                                                : window.palette.mid
                                elide: Text.ElideRight
                            }
                        }
                    }
                }

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 24
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: window.palette.mid
                    visible: songsView.count === 0
                    text: library.scanning ? qsTr("Сканирование…") : library.statusText
                }
            }

            // --- Плеер (растёт вверх при открытии очереди) ---
            Rectangle {
                id: playerContainer
                Layout.fillWidth: true
                Layout.preferredHeight: visible ? (playerLayout.implicitHeight + 20) : 0
                visible: player.hasTrack
                radius: 8
                color: window.palette.button
                border.color: window.palette.mid
                border.width: 1
                clip: true

                // Размер раскрытой панели очереди. Ограничен и адаптивен
                // под высоту окна — важно для телефонов в портретной ориентации.
                property bool playlistExpanded: false
                property real expandedPlaylistHeight: Math.min(260, window.height * 0.4)

                ColumnLayout {
                    id: playerLayout
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 6

                    // --- Панель очереди (сверху, растёт при раскрытии) ---
                    Item {
                        id: playlistArea
                        Layout.fillWidth: true
                        Layout.preferredHeight: playerContainer.playlistExpanded
                                                 ? playerContainer.expandedPlaylistHeight
                                                 : 0
                        // Скрываем, когда анимация «схлопнула» панель —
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
                                        color: window.palette.text
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.artist
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                        color: window.palette.mid
                                    }
                                }
                            }

                            Text {
                                anchors.centerIn: parent
                                text: qsTr("Нет следующих песен")
                                color: window.palette.mid
                                visible: playlistView.count === 0
                            }
                        }

                        // Тонкий разделитель между очередью и управлением.
                        Rectangle {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: 1
                            color: window.palette.mid
                            opacity: 0.4
                        }
                    }

                    // --- Название, автор, время и кнопка очереди ---
                    // Отдельная строка: на узких экранах Android текст
                    // сжимается с многоточием, а время и кнопка всегда видны.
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
                                font.bold: true
                                elide: Text.ElideRight
                            }

                            Text {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: player.errorText.length > 0 ? player.errorText
                                      : (player.loadingTrack ? qsTr("Загрузка трека…")
                                                             : player.artist)
                                color: player.errorText.length > 0 ? "#c0392b" : window.palette.mid
                                elide: Text.ElideRight
                            }
                        }

                        Text {
                            Layout.alignment: Qt.AlignVCenter
                            visible: player.duration > 0
                            text: window.formatTime(player.position) + " / "
                                  + window.formatTime(player.duration)
                            color: window.palette.mid
                            font.pixelSize: 12
                        }

                        // Кнопка очереди — справа в плеере.
                        Button {
                            text: "☰"
                            highlighted: playerContainer.playlistExpanded
                            onClicked: playerContainer.playlistExpanded =
                                       !playerContainer.playlistExpanded
                            ToolTip.visible: hovered
                            ToolTip.delay: 500
                            ToolTip.text: playerContainer.playlistExpanded
                                          ? qsTr("Скрыть очередь")
                                          : qsTr("Показать очередь")
                        }
                    }

                    Slider {
                        id: seekSlider
                        Layout.fillWidth: true
                        from: 0
                        to: player.duration > 0 ? player.duration : 1
                        enabled: player.duration > 0

                        // Перематываем только по завершении жеста. При
                        // перетаскивании onMoved приходит десятки раз, и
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

                    // --- Кнопки управления (иконки, без длинных подписей,
                    // чтобы строка помещалась на любой ширине экрана) ---
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Button {
                            Layout.fillWidth: true
                            text: "⏮"
                            enabled: player.hasTrack
                            onClicked: player.playPrevious()
                            Accessible.name: qsTr("Предыдущая песня")
                        }

                        Button {
                            Layout.fillWidth: true
                            text: player.playing ? "⏸" : "▶"
                            font.pixelSize: 18
                            onClicked: player.togglePlayPause()
                            Accessible.name: player.playing ? qsTr("Пауза")
                                                            : qsTr("Продолжить")
                        }

                        Button {
                            Layout.fillWidth: true
                            text: "⏭"
                            enabled: player.hasTrack
                            onClicked: player.playNext()
                            Accessible.name: qsTr("Следующая песня")
                        }

                        Button {
                            Layout.fillWidth: true
                            text: "🔀"
                            enabled: player.hasTrack
                            highlighted: player.shuffleEnabled
                            onClicked: player.toggleShuffle()
                            ToolTip.visible: hovered
                            ToolTip.delay: 800
                            ToolTip.text: player.shuffleEnabled
                                          ? qsTr("Случайный порядок включён")
                                          : qsTr("Случайный порядок выключен")
                            Accessible.name: qsTr("Случайный порядок")
                        }
                    }
                }
            }
        }

        // --- Экран статистики (въезжает справа налево) ---
        Item {
            id: statsPage
            width: root.width
            height: root.height
            x: open ? 0 : width
            z: 100
            visible: x < width - 0.5

            property bool open: false
            property var stats: ({})

            // Пока открыта годовая статистика, элементы под ней недоступны
            // (в том числе для экранных дикторов и клавиатурной навигации).
            enabled: !yearStatsPage.open

            // Анимируется только позиция x (трансформация), без пересчёта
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

            function showStats() {
                // Скрываем экранную клавиатуру, если открыт поиск,
                // чтобы она не перекрывала статистику на Android.
                searchFocusTimer.stop()
                if (searchField.activeFocus)
                    searchField.focus = false

                yearStatsPage.closePage()
                stats = library.statistics()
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
                    if (yearStatsPage.open && yearStatsPage.selectedYear >= 0)
                        yearStatsPage.stats =
                            listeningStats.yearStatistics(yearStatsPage.selectedYear)
                }
            }

            Connections {
                target: soundCloudClient
                function onErrorOccurred(message) {
                    soundcloudErrorLabel.text = message
                }
                function onPlaylistReady(songs) {
                    soundcloudErrorLabel.text = ""
                    soundcloudUrlField.text = ""
                    // Плейлист и автозапуск уже применены в C++.
                    settingsPage.closeSettings()
                }
            }

            Rectangle {
                anchors.fill: parent
                color: window.palette.window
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
                        text: "←"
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

                    // Симметричный отступ под кнопку «назад».
                    Item {
                        Layout.preferredWidth: statsBackButton.implicitWidth
                        Layout.preferredHeight: 1
                    }
                }

                Button {
                    Layout.fillWidth: true
                    text: qsTr("Статистика за год")
                    onClicked: yearStatsPage.showPage()
                    Accessible.name: qsTr("Статистика за год")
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
                                color: window.palette.button
                                border.color: window.palette.mid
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
                                        color: window.palette.mid
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: 8
                                color: window.palette.button
                                border.color: window.palette.mid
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
                                        color: window.palette.mid
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: 8
                                color: window.palette.button
                                border.color: window.palette.mid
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
                                        color: window.palette.mid
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: 8
                                color: window.palette.button
                                border.color: window.palette.mid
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
                                        color: window.palette.mid
                                        font.pixelSize: 12
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: topArtistLayout.implicitHeight + 20
                            radius: 8
                            color: window.palette.button
                            border.color: window.palette.mid
                            border.width: 1

                            ColumnLayout {
                                id: topArtistLayout
                                anchors.fill: parent
                                anchors.margins: 10
                                spacing: 2

                                Label {
                                    text: qsTr("Больше всего треков")
                                    color: window.palette.mid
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
                                    color: window.palette.mid
                                    font.pixelSize: 12
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: statsPage.value("tracks") === 0
                            text: qsTr("Библиотека пуста. Выберите папку с музыкой на главном экране.")
                            wrapMode: Text.Wrap
                            color: window.palette.mid
                        }

                        Item {
                            Layout.fillHeight: true
                        }
                    }
                }
            }
        }

        // --- Экран настроек (въезжает справа налево, как статистика) ---
        Item {
            id: settingsPage
            width: root.width
            height: root.height
            x: open ? 0 : width
            z: 100
            visible: x < width - 0.5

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
                color: window.palette.window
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
                        text: "←"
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
                            Layout.preferredHeight: shuffleSettingsLayout.implicitHeight + 24
                            radius: 8
                            color: window.palette.button
                            border.color: window.palette.mid
                            border.width: 1

                            ColumnLayout {
                                id: shuffleSettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("Воспроизведение")
                                    font.bold: true
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 0

                                        Label {
                                            text: qsTr("Случайный порядок")
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Перемешивать очередь при воспроизведении")
                                            color: window.palette.mid
                                            font.pixelSize: 12
                                            wrapMode: Text.Wrap
                                        }
                                    }

                                    Switch {
                                        checked: player.shuffleEnabled
                                        onToggled: player.shuffleEnabled = checked
                                        Accessible.name: qsTr("Случайный порядок")
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: librarySettingsLayout.implicitHeight + 24
                            radius: 8
                            color: window.palette.button
                            border.color: window.palette.mid
                            border.width: 1

                            ColumnLayout {
                                id: librarySettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("Библиотека")
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: library.statusText
                                    color: window.palette.mid
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                Button {
                                    Layout.fillWidth: true
                                    text: library.scanning
                                          ? qsTr("Сканирование…")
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
                            color: window.palette.button
                            border.color: window.palette.mid
                            border.width: 1

                            ColumnLayout {
                                id: statsSettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("Статистика прослушиваний")
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Данные о прослушиваниях хранятся только на этом устройстве.")
                                    color: window.palette.mid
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
                            color: window.palette.button
                            border.color: window.palette.mid
                            border.width: 1

                            ColumnLayout {
                                id: soundcloudSettingsLayout
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 8

                                Label {
                                    text: qsTr("SoundCloud плейлист")
                                    font.bold: true
                                }

                                TextField {
                                    id: soundcloudUrlField
                                    Layout.fillWidth: true
                                    placeholderText: qsTr("Вставьте ссылку на плейлист SoundCloud")
                                    selectByMouse: true
                                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText
                                }

                                Button {
                                    Layout.fillWidth: true
                                    text: soundCloudClient.loading ? qsTr("Загрузка…")
                                                                   : qsTr("Загрузить плейлист")
                                    enabled: !soundCloudClient.loading
                                             && soundcloudUrlField.text.trim().length > 0
                                    onClicked: soundCloudClient.loadPlaylist(soundcloudUrlField.text.trim())
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("При загрузке плейлиста локальная библиотека будет заменена. "
                                               + "Поддерживаются полные и сокращённые ссылки.")
                                    color: window.palette.mid
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 6
                                Label {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 6
                                    text: qsTr("SoundCloud client_id (если загрузка не работает)")
                                    font.pixelSize: 12
                                    color: window.palette.text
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
                                        text: qsTr("Сохранить")
                                        enabled: soundcloudClientIdField.text.trim().length > 0
                                        onClicked: {
                                            soundCloudClient.clientId = soundcloudClientIdField.text.trim()
                                            soundcloudErrorLabel.text = qsTr("client_id сохранён.")
                                        }
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Можно вставить сам client_id или строку/JSON, где он встречается. "
                                               + "Ключ хранится локально на устройстве.")
                                    color: window.palette.mid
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
                                    color: "#c0392b"
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            text: qsTr("SomeSic 0.1\nМузыкальный каталог и плеер.")
                            color: window.palette.mid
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
                anchors.centerIn: Overlay.overlay
                width: Math.min(360, settingsPage.width - 48)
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

        // --- Статистика за год (въезжает справа налево) ---
        Item {
            id: yearStatsPage
            width: root.width
            height: root.height
            x: open ? 0 : width
            z: 110
            visible: x < width - 0.5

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
                color: window.palette.window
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
                        text: "←"
                        font.pixelSize: 18
                        onClicked: yearStatsPage.closePage()
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: qsTr("Назад к статистике")
                        Accessible.name: qsTr("Назад к статистике")
                    }

                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: yearStatsPage.selectedYear >= 0
                              ? qsTr("Статистика за %1").arg(yearStatsPage.selectedYear)
                              : qsTr("Статистика за год")
                        font.pixelSize: 18
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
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
                                text: qsTr("Доступны годы с момента установки приложения.")
                                color: window.palette.mid
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }

                        // --- Результаты за выбранный год ---
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: yearStatsPage.selectedYear >= 0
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
                                color: window.palette.mid
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: yearTotalLayout.implicitHeight + 20
                                radius: 8
                                color: window.palette.button
                                border.color: window.palette.mid
                                border.width: 1

                                ColumnLayout {
                                    id: yearTotalLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Прослушано за год")
                                        color: window.palette.mid
                                        font.pixelSize: 12
                                    }
                                    Label {
                                        text: qsTr("Треков: %1").arg(yearStatsPage.value("plays"))
                                        font.pixelSize: 22
                                        font.bold: true
                                    }
                                    Label {
                                        text: window.formatDuration(yearStatsPage.value("milliseconds"))
                                        color: window.palette.mid
                                        font.pixelSize: 13
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: favoriteArtistLayout.implicitHeight + 20
                                radius: 8
                                color: window.palette.button
                                border.color: window.palette.mid
                                border.width: 1

                                ColumnLayout {
                                    id: favoriteArtistLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Любимый исполнитель")
                                        color: window.palette.mid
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
                                        color: window.palette.mid
                                        font.pixelSize: 12
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: favoriteSongLayout.implicitHeight + 20
                                radius: 8
                                color: window.palette.button
                                border.color: window.palette.mid
                                border.width: 1

                                ColumnLayout {
                                    id: favoriteSongLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 2

                                    Label {
                                        text: qsTr("Любимая песня")
                                        color: window.palette.mid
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
                                        color: window.palette.mid
                                        font.pixelSize: 13
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        visible: yearStatsPage.value("topSongPlays") > 0
                                        text: qsTr("Прослушиваний: %1 · %2")
                                              .arg(yearStatsPage.value("topSongPlays"))
                                              .arg(window.formatDuration(
                                                       yearStatsPage.value("topSongMilliseconds")))
                                        color: window.palette.mid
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
                                    color: window.palette.button
                                    border.color: window.palette.mid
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
                                            color: window.palette.mid
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 72
                                    radius: 8
                                    color: window.palette.button
                                    border.color: window.palette.mid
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
                                            text: qsTr("Исполнителей")
                                            color: window.palette.mid
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: topSongsLayout.implicitHeight + 20
                                radius: 8
                                color: window.palette.button
                                border.color: window.palette.mid
                                border.width: 1

                                ColumnLayout {
                                    id: topSongsLayout
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 6

                                    Label {
                                        text: qsTr("Топ прослушиваний")
                                        color: window.palette.mid
                                        font.pixelSize: 12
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
                                                text: qsTr("%1 · %2")
                                                      .arg(modelData.plays)
                                                      .arg(window.formatDuration(modelData.milliseconds))
                                                color: window.palette.mid
                                                font.pixelSize: 12
                                            }
                                        }
                                    }

                                    Label {
                                        visible: topSongsRepeater.count === 0
                                        text: qsTr("Нет данных")
                                        color: window.palette.mid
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
    }
}
}