import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Activity tile on the stage: placed like a screen share. The activity's own interface
// (QML downloaded from the server) runs in a separate engine and window, embedded in "host" with WindowContainer;
// it keeps running while the tile is hidden.
Rectangle {
    id: tile
    property bool focused: false
    property bool compact: height < 260
    readonly property var act: app.activities
    // The embedded window draws above the main stage: it is hidden so popups/dialogs over it can be seen
    readonly property bool covered: {
        const o = Overlay.overlay
        if (!o) return false
        const deps = [tile.x, tile.y, host.width, host.height, tile.Window.width, tile.Window.height]
        const p = host.mapToItem(o, 0, 0)
        const kids = o.visibleChildren
        for (let i = 0; i < kids.length; ++i) {
            const c = kids[i]
            if (c && c.width > 0 &&c.height > 0 && c.x < p.x + host.width && c.x + c.width > p.x
                    && c.y < p.y + host.height && c.y + c.height > p.y)
                return true
        }
        return false
    }
    // The area is shrunk from the bottom for notices (toast); the activity is not hidden
    readonly property real toastInset: {
        const t = window.toastItem
        if (!t || t.height <= 0) return 0
        const deps = [tile.x, tile.y, tile.height, t.y]
        const tp = t.mapToItem(null, 0, 0)
        const hp = host.mapToItem(null, 0, 0)
        if (tp.x >= hp.x + host.width || tp.x + t.width <= hp.x) return 0
        return Math.max(0, Math.min(host.height, hp.y + host.height - tp.y + 4))
    }
    signal focusRequested()
    signal fullscreenRequested()

    radius: 10
    color: Theme.bg1
    clip: true
    border.width: 1
    border.color: focused ? Theme.accent : Theme.border
    Behavior on border.color { ColorAnimation { duration: Theme.animFast } }

    // ------------------------------------------------------------ header
    Rectangle {
        id: bar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 1
        height: 36
        radius: 9
        color: Theme.bg2
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 10; color: parent.color }   // bottom corners square
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 4
            spacing: 8
            RoomIcon { icon: tile.act.icon; size: 16; color: Theme.accentText }
            Text {
                text: tile.act.name
                color: Theme.text
                font.pixelSize: Theme.fontBody
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                Layout.maximumWidth: tile.width * 0.4
            }
            Rectangle {
                visible: tile.act.testMode
                implicitWidth: testTxt.implicitWidth + 12
                implicitHeight: 20
                radius: 10
                color: Qt.rgba(Theme.warning.r, Theme.warning.g, Theme.warning.b, 0.18)
                Text {
                    id: testTxt
                    anchors.centerIn: parent
                    text: qsTr("TEST · klasörden")
                    color: Theme.warning
                    font.pixelSize: Theme.fontSmall
                    font.weight: Font.DemiBold
                }
                ToolTip.visible: testMa.containsMouse
                ToolTip.text: tile.act.testFolder + "\n" + qsTr("Dosyaları kaydedince kendiliğinden yenilenir. Yalnızca sende çalışır.")
                ToolTip.delay: Theme.tooltipDelay
                MouseArea { id: testMa; anchors.fill: parent; hoverEnabled: true }
            }
            Rectangle {
                visible: tile.act.host !== "" && !tile.act.testMode
                implicitWidth: hostTxt.implicitWidth + 12
                implicitHeight: 20
                radius: 10
                color: Theme.accentSoft
                Text {
                    id: hostTxt
                    anchors.centerIn: parent
                    text: tile.act.isMe(tile.act.host) ? qsTr("ev sahibi sensin") : qsTr("ev sahibi: %1").arg(tile.act.host)
                    color: Theme.accentText
                    font.pixelSize: Theme.fontSmall
                }
            }
            Item { Layout.fillWidth: true }
            // participants
            Row {
                spacing: -5
                visible: tile.width > 420
                Repeater {
                    model: tile.act.participants.slice(0, 6)
                    delegate: Rectangle {
                        required property string modelData
                        width: 22; height: 22; radius: 11
                        color: Theme.bg2
                        Avatar {
                            anchors.centerIn: parent
                            size: 20
                            name: parent.modelData
                            desc: app.avatarFor(parent.modelData, app.usersRevision, app.dmRevision)
                            showRing: false
                        }
                    }
                }
            }
            Text {
                text: tile.act.participants.length + "/" + tile.act.maxPlayers
                color: Theme.textMuted
                font.pixelSize: Theme.fontSmall
                ToolTip.visible: partMa.containsMouse
                ToolTip.text: tile.act.participants.join(", ")
                ToolTip.delay: Theme.tooltipDelay
                MouseArea { id: partMa; anchors.fill: parent; hoverEnabled: true }
            }
            // console: error and log lines of the activity
            Item {
                visible: tile.act.consoleLines.length > 0 || tile.act.testMode
                implicitWidth: 28; implicitHeight: 28
                IconButton {
                    anchors.fill: parent
                    icon: tile.act.errorCount > 0 ? "alert" : "code"
                    iconSize: 16
                    iconColor: tile.act.errorCount > 0 ? Theme.danger : hovered ? Theme.text : Theme.textDim
                    highlighted: consolePop.visible
                    tooltip: qsTr("Etkinlik konsolu (hatalar ve günlük)")
                    onClicked: consolePop.visible ? consolePop.close() : consolePop.open()
                }
                Rectangle {
                    visible: tile.act.errorCount > 0
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: -2
                    width: Math.max(14, errTxt.implicitWidth + 6); height: 14; radius: 7
                    color: Theme.danger
                    Text { id: errTxt; anchors.centerIn: parent; text: tile.act.errorCount > 99 ? "99+" : tile.act.errorCount; color: Theme.textOnColor; font.pixelSize: Theme.fontBadge; font.weight: Font.Bold }
                }
                Popup {
                    id: consolePop
                    y: parent.height + 6
                    x: Math.min(0, parent.width - width)
                    width: Math.min(560, tile.width - 20)
                    height: Math.min(360, tile.height - 60)
                    padding: 0
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                    background: Rectangle { radius: 10; color: Theme.popupBg; border.width: 1; border.color: Theme.borderStrong }
                    contentItem: ColumnLayout {
                        spacing: 0
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.margins: 8
                            Layout.leftMargin: 12
                            spacing: 6
                            Text { text: qsTr("Konsol"); color: Theme.text; font.pixelSize: Theme.fontBody; font.weight: Font.Bold; Layout.fillWidth: true }
                            PrimaryButton {
                                implicitHeight: 26; implicitWidth: 90
                                variant: "secondary"
                                icon: "copy"
                                text: qsTr("Kopyala")
                                onClicked: { app.copyText(tile.act.consoleText()); app.toast(qsTr("Konsol kopyalandı — yapay zekâya yapıştırabilirsin"), false) }
                            }
                            PrimaryButton {
                                implicitHeight: 26; implicitWidth: 80
                                variant: "ghost"
                                text: qsTr("Temizle")
                                onClicked: tile.act.clearConsole()
                            }
                        }
                        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                        ListView {
                            id: consoleList
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: tile.act.consoleLines
                            onCountChanged: Qt.callLater(positionViewAtEnd)
                            ScrollBar.vertical: ThinScrollBar {}
                            delegate: Text {
                                required property var modelData
                                width: consoleList.width - 20
                                x: 10
                                topPadding: 3
                                bottomPadding: 3
                                wrapMode: Text.WrapAnywhere
                                textFormat: Text.PlainText
                                font.family: "Consolas, monospace"
                                font.pixelSize: Theme.fontSmall
                                color: modelData.level === 0 ? Theme.textDim : modelData.level === 1 ? Theme.warning : Theme.danger
                                text: modelData.time + "  " + modelData.text
                            }
                            Text {
                                anchors.centerIn: parent
                                visible: consoleList.count === 0
                                text: qsTr("Henüz bir şey yok. activity.log() ve hatalar burada görünür.")
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                    }
                }
            }
            IconButton {
                icon: "refresh"
                iconSize: 16
                implicitWidth: 28; implicitHeight: 28
                tooltip: tile.act.testMode ? qsTr("Klasörden yeniden yükle") : qsTr("Etkinliği yeniden yükle (sunucuda güncellendiyse yeni sürümü indirir)")
                onClicked: tile.act.reload()
            }
            IconButton {
                icon: "focus"
                iconSize: 16
                implicitWidth: 28; implicitHeight: 28
                highlighted: tile.focused
                tooltip: qsTr("Odakla")
                onClicked: tile.focusRequested()
            }
            IconButton {
                icon: "maximize"
                iconSize: 16
                implicitWidth: 28; implicitHeight: 28
                tooltip: qsTr("Tam ekran (Esc ile çık)")
                onClicked: tile.fullscreenRequested()
            }
            IconButton {
                icon: "logout"
                iconSize: 16
                implicitWidth: 28; implicitHeight: 28
                tooltip: qsTr("Etkinlikten ayrıl")
                onClicked: tile.act.leave()
            }
            IconButton {
                visible: tile.act.canStop
                icon: "x"
                iconSize: 16
                implicitWidth: 28; implicitHeight: 28
                iconColor: hovered ? Theme.danger : Theme.textDim
                tooltip: qsTr("Etkinliği herkes için bitir")
                onClicked: tile.act.stop()
            }
        }
    }

    // ------------------------------------------------------------ activity view
    Item {
        id: host
        anchors.top: bar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 1
        clip: true
        Component.onCompleted: tile.act.setHost(host)
        Component.onDestruction: tile.act.setHost(null)

        WindowContainer {
            id: container
            anchors.fill: parent
            anchors.bottomMargin: tile.toastInset
            window: tile.act.viewWindow
            visible: tile.act.phase === 2 && tile.visible && !tile.covered
            Component.onDestruction: { visible = false; window = null }
        }
    }

    // ------------------------------------------------------------ indiriliyor / hata
    Column {
        anchors.centerIn: host
        width: Math.min(host.width - 40, 340)
        spacing: 12
        visible: tile.act.phase !== 2

        RoomIcon {
            anchors.horizontalCenter: parent.horizontalCenter
            icon: tile.act.icon
            size: tile.compact ? 28 : 44
            color: tile.act.phase === 3 ? Theme.danger : Theme.accentText
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: tile.act.phase === 3 ? qsTr("Etkinlik açılamadı")
                : tile.act.phase === 4 ? qsTr("%1 çalıştırılsın mı?").arg(tile.act.name)
                : qsTr("%1 hazırlanıyor").arg(tile.act.name)
            textFormat: Text.PlainText
            color: Theme.text
            font.pixelSize: Theme.fontTitle
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }
        // progress bar
        Rectangle {
            visible: tile.act.phase === 1
            width: parent.width
            height: 6
            radius: 3
            color: Theme.bg3
            Rectangle {
                width: Math.max(6, parent.width * tile.act.progress)
                height: parent.height
                radius: 3
                color: Theme.accent
                Behavior on width { NumberAnimation { duration: 120 } }
            }
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: tile.act.phase === 3 ? tile.act.errorText : tile.act.phase === 4 ? tile.act.consentText : tile.act.progressText
            textFormat: Text.PlainText
            color: tile.act.phase === 3 ? Theme.danger : Theme.textMuted
            font.pixelSize: Theme.fontCaption
            maximumLineCount: tile.act.phase === 4 ? 14 : 8
            elide: Text.ElideRight
        }
        Row {
            visible: tile.act.phase === 4
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            PrimaryButton { implicitHeight: 30; text: qsTr("Çalıştır"); onClicked: tile.act.approve() }
            PrimaryButton { implicitHeight: 30; variant: "ghost"; text: qsTr("Ayrıl"); onClicked: tile.act.leave() }
        }
        Row {
            visible: tile.act.phase === 3
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            PrimaryButton { implicitHeight: 30; icon: "refresh"; text: qsTr("Tekrar dene"); onClicked: tile.act.retry() }
            PrimaryButton { implicitHeight: 30; variant: "ghost"; text: qsTr("Ayrıl"); onClicked: tile.act.leave() }
        }
    }

}
