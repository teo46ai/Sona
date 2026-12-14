import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia

Rectangle {
    id: tile
    property int userId: 0
    property string userName
    property bool hasAudio: false
    property bool focused: false
    property bool showStats: false
    property var stats: ({})
    property int volume: 100
    property int volumeBeforeMute: 100
    // Volume per stream is stored locally (streamVolume/<name>) and the value before muting is restored
    function setVolume(v) {
        tile.volume = Math.round(v)
        app.setStreamVolume(tile.userId, tile.volume)
        if (tile.userName !== "") appSettings.setValue("streamVolume/" + tile.userName, tile.volume)
    }
    function toggleMute() {
        if (tile.volume === 0) setVolume(tile.volumeBeforeMute > 0 ? tile.volumeBeforeMute : 100)
        else { tile.volumeBeforeMute = tile.volume; setVolume(0) }
    }
    Component.onCompleted: {
        app.attachStreamSink(userId, video.videoSink)
        const v = tile.userName !== "" ? appSettings.value("streamVolume/" + tile.userName) : undefined
        if (v !== undefined && v !== null && v !== "") {
            tile.volume = Number(v)
            if (tile.volume !== 100) app.setStreamVolume(tile.userId, tile.volume)
        }
    }
    property bool degraded: false          // the broadcaster lowered quality (from the server)
    property int streamKbps: 0
    readonly property real lossPct: stats.recentLossPct || 0
    readonly property bool badLink: hasFrame && lossPct > 5     // our connection is bad
    readonly property bool speaking: app.speakingUsers.indexOf(userId) >= 0
    readonly property bool hasFrame: stats.hasFrame === true
    signal focusRequested()
    signal fullscreenRequested()

    radius: 10
    color: Theme.mediaBg
    clip: true
    border.width: speaking ? 2 : 1
    border.color: speaking ? Theme.speaking : focused ? Theme.accent : Theme.mediaTileBorder
    Behavior on border.color { ColorAnimation { duration: Theme.animFast } }

    // ------------------------------------------------ zoom (Ctrl + wheel, drag, Esc)
    property real zoom: 1
    property real panX: 0
    property real panY: 0
    readonly property bool zoomed: zoom > 1.001
    function clampPan() {
        panX = Math.min(0, Math.max(viewport.width * (1 - zoom), panX))
        panY = Math.min(0, Math.max(viewport.height * (1 - zoom), panY))
    }
    function zoomAt(px, py, nz) {
        nz = Math.max(1, Math.min(8, nz))
        panX = px - (px - panX) * (nz / zoom)
        panY = py - (py - panY) * (nz / zoom)
        zoom = nz
        clampPan()
        if (zoomed) window.zoomedTile = tile
        else if (window.zoomedTile === tile) window.zoomedTile = null
    }
    function resetZoom() {
        zoom = 1
        panX = 0
        panY = 0
        if (window.zoomedTile === tile) window.zoomedTile = null
    }
    Component.onDestruction: if (window.zoomedTile === tile) window.zoomedTile = null

    Item {
        id: viewport
        anchors.fill: parent
        anchors.margins: 1
        clip: true
        onWidthChanged: tile.clampPan()
        onHeightChanged: tile.clampPan()
        VideoOutput {
            id: video
            x: tile.panX
            y: tile.panY
            width: viewport.width * tile.zoom
            height: viewport.height * tile.zoom
            fillMode: VideoOutput.PreserveAspectFit
        }
        WheelHandler {
            acceptedModifiers: Qt.ControlModifier
            onWheel: (e) => {
                const d = e.angleDelta.y !== 0 ? e.angleDelta.y : e.pixelDelta.y * 3
                tile.zoomAt(e.x, e.y, tile.zoom * Math.pow(1.0016, d))
            }
        }
        DragHandler {
            id: panDrag
            enabled: tile.zoomed
            target: null
            property real sx: 0
            property real sy: 0
            cursorShape: active ? Qt.ClosedHandCursor : Qt.OpenHandCursor
            onActiveChanged: if (active) { sx = tile.panX; sy = tile.panY }
            onTranslationChanged: {
                if (!active) return
                tile.panX = sx + translation.x
                tile.panY = sy + translation.y
                tile.clampPan()
            }
        }
    }

    // zoom indicator
    Rectangle {
        visible: tile.zoomed
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 10
        z: 6
        radius: 6
        color: Qt.rgba(0, 0, 0, 0.65)
        implicitWidth: zRow.implicitWidth + 16
        implicitHeight: 26
        Row {
            id: zRow
            anchors.centerIn: parent
            spacing: 8
            Text { text: Math.round(tile.zoom * 100) + "%"; color: Theme.textOnColor; font.pixelSize: Theme.fontCaption; font.weight: Font.Bold; anchors.verticalCenter: parent.verticalCenter }
            Text { text: qsTr("Esc: sıfırla"); color: Theme.mediaTextDim; font.pixelSize: Theme.fontSmall; anchors.verticalCenter: parent.verticalCenter }
        }
        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: tile.resetZoom() }
    }


    Timer {
        interval: 1000
        running: true
        repeat: true
        triggeredOnStart: true
        onTriggered: tile.stats = app.streamStats(tile.userId)
    }

    // ------------------------------------------------ connecting overlay
    Column {
        anchors.centerIn: parent
        spacing: 12
        visible: !tile.hasFrame
        BusyIndicator { anchors.horizontalCenter: parent.horizontalCenter; running: !tile.hasFrame; width: 36; height: 36 }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("%1 yayınına bağlanılıyor...").arg(tile.userName)
            color: Theme.textDim
            font.pixelSize: Theme.fontBody
        }
    }

    // ------------------------------------------------------ istatistikler
    Rectangle {
        visible: tile.showStats && tile.hasFrame
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 10
        radius: 6
        color: Qt.rgba(0, 0, 0, 0.7)
        implicitWidth: statsCol.implicitWidth + 16
        implicitHeight: statsCol.implicitHeight + 12
        Column {
            id: statsCol
            anchors.centerIn: parent
            spacing: 2
            Repeater {
                model: [
                    tile.stats.width + "×" + tile.stats.height + " @ " + tile.stats.fps + " fps",
                    qsTr("Bit hızı: ") + Theme.formatBitrate(tile.stats.kbps || 0),
                    qsTr("Çözücü: ") + (tile.stats.decoder || "-"),
                    qsTr("Kayıp kare: ") + (tile.stats.lost || 0) + "  ·  " + qsTr("Anahtar kare isteği: ") + (tile.stats.keyRequests || 0),
                    qsTr("Paket kaybı: %") + tile.lossPct.toFixed(1) + (tile.streamKbps ? "  ·  " + qsTr("Hedef: ") + Theme.formatBitrate(tile.streamKbps) : ""),
                    qsTr("Kurtarılan: FEC ") + (tile.stats.fecRecovered || 0) + "  ·  " + qsTr("yeniden gönderim ") + (tile.stats.retransmitted || 0)
                        + "  ·  " + qsTr("kuyruk ") + (tile.stats.queueDelayMs || 0) + " ms"
                ]
                delegate: Text { text: modelData; color: Theme.mediaText; font.pixelSize: Theme.fontSmall; font.family: "monospace" }
            }
        }
    }

    // --------------------------------------------- connection quality warning
    // A small box at bottom right just above the statistics button; the button is painted the same color.
    readonly property bool qualityWarn: tile.hasFrame && (tile.badLink || tile.degraded)
    readonly property color warnColor: tile.badLink ? Theme.danger : Theme.warning
    Rectangle {
        id: qualityBar
        readonly property real anchorX: {
            tile.width; controls.width; statsBtn.x;   // recompute when the layout changes
            return statsBtn.mapToItem(tile, statsBtn.width / 2, 0).x
        }
        x: Math.max(8, Math.min(tile.width - width - 8, anchorX + statsBtn.width / 2 - width + 4))
        y: tile.height - 56 - height - 2
        opacity: tile.qualityWarn ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.animNormal } }
        width: Math.min(tile.width - 16, qRow.implicitWidth + 16)
        height: 24
        radius: 6
        z: 5
        color: Qt.rgba(tile.warnColor.r, tile.warnColor.g, tile.warnColor.b, 0.9)
        Row {
            id: qRow
            anchors.centerIn: parent
            spacing: 6
            Icon { name: "signal"; size: 12; color: tile.badLink ? Theme.textOnColor : Theme.textOnWarning; anchors.verticalCenter: parent.verticalCenter }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                color: tile.badLink ? Theme.textOnColor : Theme.textOnWarning
                font.pixelSize: Theme.fontSmall
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                width: Math.min(implicitWidth, tile.width - 50)
                text: tile.badLink
                      ? qsTr("Zayıf bağlantı · kayıp %%1").arg(tile.lossPct.toFixed(1))
                      : qsTr("Kalite düşürüldü · %1").arg(Theme.formatBitrate(tile.streamKbps))
            }
        }
        // small arrow: points at the statistics button
        Rectangle {
            width: 8; height: 8
            rotation: 45
            color: parent.color
            anchors.top: parent.bottom
            anchors.topMargin: -4
            x: Math.max(6, Math.min(parent.width - 14, qualityBar.anchorX - qualityBar.x - 4))
            z: -1
        }
    }

    // ------------------------------------------------------ alt bilgi
    Rectangle {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 10
        radius: 6
        color: Qt.rgba(0, 0, 0, 0.6)
        implicitWidth: nameRow.implicitWidth + 14
        implicitHeight: 26
        opacity: hover.hovered || !tile.hasFrame ? 0 : 1
        Behavior on opacity { NumberAnimation { duration: Theme.animFast } }
        Row {
            id: nameRow
            anchors.centerIn: parent
            spacing: 6
            Rectangle {
                width: lv.implicitWidth + 8; height: 16; radius: 3
                color: Theme.live
                anchors.verticalCenter: parent.verticalCenter
                Text { id: lv; anchors.centerIn: parent; text: qsTr("CANLI"); color: Theme.textOnColor; font.pixelSize: Theme.fontBadge; font.weight: Font.Black }
            }
            Text { text: tile.userName; color: Theme.textOnColor; font.pixelSize: Theme.fontCaption; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
        }
    }

    // ------------------------------------------- controls on hover
    // In full screen, after 2.5 s without movement the controls and cursor hide (A8). The timer runs only in full screen and
    // while the cursor is over the tile.
    property bool idle: false
    HoverHandler {
        id: hover
        cursorShape: tile.idle ? Qt.BlankCursor : Qt.ArrowCursor
        onPointChanged: { tile.idle = false; if (idleTimer.running) idleTimer.restart() }
        onHoveredChanged: tile.idle = false
    }
    Timer {
        id: idleTimer
        interval: 2500
        running: window.stageFullscreen && hover.hovered && !tile.idle
        onTriggered: tile.idle = true
    }

    Rectangle {
        id: controls
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 56
        // compute the layout even when invisible (the warning box aligns to the statistics button)
        opacity: hover.hovered && !tile.idle ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.animFast } }
        gradient: Gradient {
            GradientStop { position: 0; color: "transparent" }
            GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.85) }
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 8
            anchors.topMargin: 14
            spacing: 4

            Text {
                text: tile.userName
                color: Theme.textOnColor
                font.pixelSize: Theme.fontBody
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                Layout.maximumWidth: 160
            }
            Text {
                visible: tile.hasFrame && tile.width > 360
                text: tile.stats.height ? (tile.stats.height + "p" + tile.stats.fps) : ""
                color: Theme.mediaTextDim
                font.pixelSize: Theme.fontSmall
            }
            Item { Layout.fillWidth: true }

            Row {
                visible: tile.hasAudio && tile.width > 300
                spacing: 2
                IconButton {
                    icon: tile.volume === 0 ? "volumeOff" : "volume"
                    iconColor: Theme.textOnColor
                    tooltip: qsTr("Yayın sesi (M)")
                    onClicked: tile.toggleMute()
                }
                Slider {
                    id: vol
                    width: 90
                    from: 0; to: 200; stepSize: 5
                    value: tile.volume
                    anchors.verticalCenter: parent.verticalCenter
                    onMoved: tile.setVolume(value)
                    background: Rectangle {
                        x: vol.leftPadding; y: vol.topPadding + vol.availableHeight / 2 - 2
                        width: vol.availableWidth; height: 4; radius: 2
                        color: Qt.rgba(1, 1, 1, 0.25)
                        Rectangle { width: vol.visualPosition * parent.width; height: 4; radius: 2; color: Theme.textOnColor }
                    }
                    handle: Rectangle {
                        x: vol.leftPadding + vol.visualPosition * (vol.availableWidth - width)
                        y: vol.topPadding + vol.availableHeight / 2 - 6
                        width: 12; height: 12; radius: 6; color: Theme.textOnColor
                    }
                }
            }
            IconButton {
                id: statsBtn
                icon: "activity"
                iconColor: tile.qualityWarn ? tile.warnColor : tile.showStats ? Theme.accentText : Theme.textOnColor
                tooltip: tile.qualityWarn ? qsTr("Yayın istatistikleri — bağlantı uyarısı") : qsTr("Yayın istatistikleri")
                onClicked: tile.showStats = !tile.showStats
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 3
                    radius: 8
                    z: -1
                    color: Qt.rgba(tile.warnColor.r, tile.warnColor.g, tile.warnColor.b, 0.22)
                    border.width: 1
                    border.color: tile.warnColor
                    visible: tile.qualityWarn
                }
            }
            IconButton {
                icon: tile.focused ? "grid" : "focus"
                iconColor: Theme.textOnColor
                tooltip: tile.focused ? qsTr("Izgaraya dön") : qsTr("Odakla")
                onClicked: tile.focusRequested()
            }
            IconButton {
                icon: window.stageFullscreen ? "minimize" : "maximize"
                iconColor: Theme.textOnColor
                tooltip: window.stageFullscreen ? qsTr("Tam ekrandan çık (Esc)") : qsTr("Tam ekran (F)")
                onClicked: tile.fullscreenRequested()
            }
            IconButton {
                icon: "x"
                iconColor: Theme.textOnColor
                tooltip: qsTr("Yayını kapat")
                onClicked: app.unwatchStream(tile.userId)
            }
        }
    }

    TapHandler {
        onDoubleTapped: tile.fullscreenRequested()
    }
}
