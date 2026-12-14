import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {

    focus: true
    id: dlg
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent ? parent.width - 60 : 760, 760)
    height: Math.min(parent ? parent.height - 60 : 640, 640)
    modal: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property bool joinPending: false
    function begin() {
        if (app.startStream(dlg.selectedId, dlg.resolution, dlg.fps, dlg.bitrate, dlg.withAudio)) dlg.close()
    }
    onClosed: joinPending = false
    property var sources: []
    property string selectedId: ""
    property int tab: 0            // 0 ekranlar, 1 pencereler
    property int resolution: appSettings.get(appSettings.revision, "stream/resolution")
    property int fps: appSettings.get(appSettings.revision, "stream/fps")
    property int bitrate: appSettings.get(appSettings.revision, "stream/bitrate")
    property bool withAudio: appSettings.get(appSettings.revision, "stream/audio")

    readonly property var filtered: sources.filter(s => tab === 0 ? s.kind === "monitor" : s.kind === "window")

    onOpened: refresh()
    // keep previews live while open (built in the background)
    Timer {
        interval: 2000
        repeat: true
        running: dlg.visible && !frame.moving
        onTriggered: app.refreshCaptureThumbnails()
    }
    function refresh() {
        sources = app.captureSources()
        app.refreshCaptureThumbnails()
        if (!sources.some(s => s.id === selectedId)) {
            const prim = sources.find(s => s.kind === "monitor" && s.primary) || sources.find(s => s.kind === "monitor")
            selectedId = prim ? prim.id : ""
        }
    }
    function qualityLabel(kbps) {
        if (kbps < 3000) return qsTr("Düşük bant genişliği")
        if (kbps < 6000) return qsTr("Dengeli")
        if (kbps < 10000) return qsTr("Yüksek kalite (1080p60 için önerilen)")
        if (kbps < 20000) return qsTr("Çok yüksek")
        return qsTr("En yüksek (hızlı fiber / yerel ağ; izleyicilerin de hızlı bağlantısı olmalı)")
    }

    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: 16; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 160 }
            NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: 200; easing.type: Easing.OutCubic }
        }
    }

    contentItem: ColumnLayout {
        spacing: 0

        // title
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 22
            Layout.bottomMargin: 10
            Icon { name: "screenShare"; size: 24; color: Theme.accentText }
            ColumnLayout {
                spacing: 0
                Layout.fillWidth: true
                Text { text: qsTr("Ekran Paylaş"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
                Text {
                    text: app.voiceChannelId !== 0 ? qsTr("%1 odasındaki herkes yayınını izleyebilir").arg(app.voiceChannelName)
                                                   : qsTr("Yayın yapmak için önce bir ses odasına katıl")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
            }
            Item { Layout.fillWidth: true }
            IconButton { icon: "x"; tooltip: qsTr("Kapat (Esc)"); onClicked: dlg.close() }
        }

        // sekmeler
        RowLayout {
            Layout.leftMargin: 22
            spacing: 6
            Repeater {
                model: [qsTr("Ekranlar"), qsTr("Pencereler")]
                delegate: Rectangle {
                    implicitWidth: tabTxt.implicitWidth + 28
                    implicitHeight: 32
                    radius: 8
                    color: dlg.tab === index ? Theme.accentSoft : tabMa.containsMouse ? Theme.bg3 : "transparent"
                    Text {
                        id: tabTxt
                        anchors.centerIn: parent
                        text: modelData
                        color: dlg.tab === index ? Theme.accentText : Theme.textDim
                        font.pixelSize: Theme.fontBody
                        font.weight: Font.DemiBold
                    }
                    MouseArea { id: tabMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: dlg.tab = index }
                }
            }
            Item { Layout.fillWidth: true }
            IconButton { icon: "activity"; tooltip: qsTr("Listeyi yenile"); onClicked: dlg.refresh(); Layout.rightMargin: 22 }
        }

        // kaynaklar
        GridView {
            id: grid
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 16
            Layout.topMargin: 10
            clip: true
            cellWidth: Math.floor(width / Math.max(1, Math.floor(width / 230)))
            cellHeight: Math.round((cellWidth - 36) * 9 / 16) + 70
            model: dlg.filtered
            ScrollBar.vertical: ThinScrollBar {}

            delegate: Item {
                width: grid.cellWidth
                height: grid.cellHeight
                Rectangle {
                    id: srcCard
                    anchors.fill: parent
                    anchors.margins: 6
                    radius: 12
                    readonly property bool sel: dlg.selectedId === modelData.id
                    color: sel ? Theme.accentSoft : srcMa.containsMouse ? Theme.bg4 : Theme.bg3
                    border.width: sel ? 2 : 1
                    border.color: sel ? Theme.accent : Theme.border
                    Behavior on color { ColorAnimation { duration: Theme.animFast } }

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 6
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            radius: 8
                            color: Theme.bg0
                            clip: true
                            Icon {
                                anchors.centerIn: parent
                                visible: thumb.status !== Image.Ready || thumb.implicitWidth <= 16
                                name: modelData.kind === "monitor" ? "monitor" : "window"
                                size: 30
                                color: srcCard.sel ? Theme.accentText : Theme.textMuted
                            }
                            // live preview
                            Image {
                                id: thumb
                                anchors.fill: parent
                                anchors.margins: 1
                                fillMode: Image.PreserveAspectFit
                                source: "image://capthumb/" + encodeURIComponent(modelData.id) + "?r=" + app.thumbsRevision
                                cache: false
                                asynchronous: false   // comes from memory at once; synchronous = no flicker
                                smooth: true
                                mipmap: true
                                visible: status === Image.Ready && implicitWidth > 16
                            }
                            Rectangle {
                                visible: modelData.primary === true
                                anchors.top: parent.top
                                anchors.right: parent.right
                                anchors.margins: 6
                                radius: 4
                                color: Theme.accent
                                implicitWidth: pTxt.implicitWidth + 8
                                implicitHeight: 16
                                Text { id: pTxt; anchors.centerIn: parent; text: qsTr("BİRİNCİL"); color: Theme.textOnColor; font.pixelSize: Theme.fontBadge; font.weight: Font.Black }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.name
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }
                        Text {
                            text: modelData.width + " × " + modelData.height
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontSmall
                        }
                    }
                    MouseArea {
                        id: srcMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: dlg.selectedId = modelData.id
                        onDoubleClicked: { dlg.selectedId = modelData.id; startBtn.clicked() }
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: grid.count === 0
                width: parent.width - 40
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: dlg.tab === 0 ? qsTr("Yakalanabilir ekran bulunamadı. (Linux'ta X11 oturumu gerekir.)")
                                    : qsTr("Paylaşılabilir pencere bulunamadı.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
            }
        }

        // kalite
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: qual.implicitHeight + 32
            color: Theme.bg1
            radius: 16
            // keep only the bottom corners rounded
            Rectangle { width: parent.width; height: 16; color: Theme.bg1 }
            Rectangle { width: parent.width; height: 1; color: Theme.border }
            ColumnLayout {
                id: qual
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 16
                anchors.leftMargin: 22
                anchors.rightMargin: 22
                spacing: 14

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 24
                    ColumnLayout {
                        spacing: 6
                        Text { text: qsTr("ÇÖZÜNÜRLÜK"); color: Theme.textDim; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold; font.letterSpacing: 0.6 }
                        Segmented {
                            options: [{ t: "720p", v: 720 }, { t: "1080p", v: 1080 }, { t: "1440p", v: 1440 }, { t: qsTr("Kaynak"), v: 0 }]
                            value: dlg.resolution
                            onPicked: (v) => dlg.resolution = v
                        }
                    }
                    ColumnLayout {
                        spacing: 6
                        Text { text: qsTr("KARE HIZI"); color: Theme.textDim; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold; font.letterSpacing: 0.6 }
                        Segmented {
                            options: [{ t: "30 FPS", v: 30 }, { t: "60 FPS", v: 60 }]
                            value: dlg.fps
                            onPicked: (v) => dlg.fps = v
                        }
                    }
                    Item { Layout.fillWidth: true }
                }

                SliderRow {
                    Layout.fillWidth: true
                    title: qsTr("Bit hızı — ") + dlg.qualityLabel(dlg.bitrate)
                    valueText: Theme.formatBitrate(Math.round(value))
                    from: 1500
                    to: 40000
                    stepSize: 500
                    value: dlg.bitrate
                    onMoved: (v) => dlg.bitrate = Math.round(v)
                }

                ToggleSwitch {
                    Layout.fillWidth: true
                    enabled: app.loopbackSupported
                    title: qsTr("Sistem sesini de paylaş")
                    description: app.loopbackSupported ? qsTr("Bilgisayarının sesi yayına eklenir (Sona'nın kendi sesi hariç, yankı olmaz)")
                                                       : qsTr("Bu platformda desteklenmiyor (yalnızca Windows)")
                    checked: dlg.withAudio && app.loopbackSupported
                    onToggled: (v) => dlg.withAudio = v
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: app.voiceChannelId === 0 ? qsTr("Seste değilsin: \"%1\" ses odasına katılıp paylaşılacak").arg(app.currentChannelName) : ""
                        color: Theme.warning
                        font.pixelSize: Theme.fontCaption
                    }
                    PrimaryButton { variant: "ghost"; text: qsTr("İptal"); onClicked: dlg.close() }
                    PrimaryButton {
                        id: startBtn
                        // when not in voice: join the open room, start streaming once joined (A7)
                        text: app.voiceChannelId !== 0 ? qsTr("Yayını Başlat") : qsTr("Katıl ve paylaş")
                        icon: "screenShare"
                        enabled: dlg.selectedId !== "" && !dlg.joinPending
                                 && (app.voiceChannelId !== 0 || (app.currentDm === "" && app.currentChannelId !== 0))
                        onClicked: {
                            if (!enabled) return
                            if (app.voiceChannelId === 0) {
                                dlg.joinPending = true
                                app.joinVoice(app.currentChannelId)
                                return
                            }
                            dlg.begin()
                        }
                    }
                    Connections {
                        target: app
                        enabled: dlg.joinPending
                        function onVoiceChannelChanged() {
                            if (app.voiceChannelId !== 0) { dlg.joinPending = false; Qt.callLater(dlg.begin) }
                        }
                    }
                }
            }
        }
    }

    component Segmented: Rectangle {
        id: seg
        property var options: []
        property var value
        signal picked(var v)
        implicitWidth: segRow.implicitWidth + 6
        implicitHeight: 36
        radius: 9
        color: Theme.bg0
        border.width: 1
        border.color: Theme.border
        Row {
            id: segRow
            anchors.centerIn: parent
            spacing: 2
            Repeater {
                model: seg.options
                delegate: Rectangle {
                    width: optTxt.implicitWidth + 24
                    height: 30
                    radius: 7
                    color: seg.value === modelData.v ? Theme.accent : optMa.containsMouse ? Theme.bg3 : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.animFast } }
                    Text {
                        id: optTxt
                        anchors.centerIn: parent
                        text: modelData.t
                        color: seg.value === modelData.v ? Theme.textOnColor : Theme.textDim
                        font.pixelSize: Theme.fontBody
                        font.weight: Font.DemiBold
                    }
                    MouseArea { id: optMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: seg.picked(modelData.v) }
                }
            }
        }
    }
}
