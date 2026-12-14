import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

// Activities window: active session (join / leave / end) and the activity catalog of the server
Popup {
    id: panel
    readonly property var act: app.activities
    // `activities/developer`: activity test from a local folder (off by default)
    readonly property bool devMode: appSettings.get(appSettings.revision, "activities/developer") === true
                                    || appSettings.get(appSettings.revision, "activities/developer") === "true"
    signal showStage()

    width: 380
    padding: 0
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
    onAboutToShow: act.refreshCatalog()

    background: Rectangle {
        radius: 12
        color: Theme.popupBg
        border.width: 1
        border.color: Theme.borderStrong
    }
    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 }
        NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: 140; easing.type: Easing.OutCubic }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90 } }

    function ago(ms) {
        const m = Math.max(0, Math.floor((Date.now() - ms) / 60000))
        if (m < 1) return qsTr("az önce")
        if (m < 60) return qsTr("%1 dk önce").arg(m)
        return qsTr("%1 sa önce").arg(Math.floor(m / 60))
    }

    contentItem: ColumnLayout {
        spacing: 0

        // ---------------------------------------------------- header
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 8
            Layout.topMargin: 10
            Layout.bottomMargin: 6
            spacing: 8
            Icon { name: "gamepad"; size: 18; color: Theme.accentText }
            Text { text: qsTr("Etkinlikler"); color: Theme.text; font.pixelSize: Theme.fontTitle; font.weight: Font.Bold; Layout.fillWidth: true }
            IconButton {
                icon: "refresh"
                iconSize: 15
                implicitWidth: 28; implicitHeight: 28
                tooltip: qsTr("Listeyi yenile")
                onClicked: panel.act.refreshCatalog()
            }
        }

        // ---------------------------------------------------- aktif oturum
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.bottomMargin: 6
            implicitHeight: activeCol.implicitHeight + 24
            radius: 10
            color: panel.act.active ? Theme.accentSoft : Theme.bg2
            border.width: 1
            border.color: panel.act.active ? Theme.accent : Theme.border

            ColumnLayout {
                id: activeCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 12
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        width: 8; height: 8; radius: 4
                        color: panel.act.active ? Theme.live : Theme.textMuted
                        SequentialAnimation on opacity {
                            running: panel.act.active && panel.visible
                            loops: Animation.Infinite
                            NumberAnimation { to: 0.35; duration: 700 }
                            NumberAnimation { to: 1; duration: 700 }
                        }
                    }
                    Text {
                        text: panel.act.testMode ? qsTr("Test kipi (yalnızca sende)")
                              : panel.act.active ? qsTr("Aktif etkinlik var") : qsTr("Şu an aktif etkinlik yok")
                        color: panel.act.active ? Theme.accentText : Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                        font.weight: Font.DemiBold
                        Layout.fillWidth: true
                    }
                    Text {
                        visible: panel.act.active
                        text: panel.ago(panel.act.startedMs)
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSmall
                    }
                }

                RowLayout {
                    visible: panel.act.active
                    Layout.fillWidth: true
                    spacing: 10
                    Rectangle {
                        width: 40; height: 40; radius: 10
                        color: Theme.bg3
                        RoomIcon { anchors.centerIn: parent; icon: panel.act.icon; size: 22; color: Theme.accentText }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: panel.act.name; color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.DemiBold; elide: Text.ElideRight; Layout.fillWidth: true }
                        Text {
                            text: panel.act.testMode ? panel.act.testFolder
                                  : qsTr("%1 başlattı · %2/%3 kişi").arg(panel.act.starter).arg(panel.act.participants.length).arg(panel.act.maxPlayers)
                            color: Theme.textDim
                            font.pixelSize: Theme.fontCaption
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                }

                // participants
                Flow {
                    visible: panel.act.active && panel.act.participants.length > 0
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: panel.act.participants
                        delegate: Rectangle {
                            required property string modelData
                            implicitWidth: pRow.implicitWidth + 12
                            implicitHeight: 24
                            radius: 12
                            color: Theme.bg2
                            Row {
                                id: pRow
                                anchors.centerIn: parent
                                spacing: 5
                                Avatar {
                                    size: 16
                                    name: modelData
                                    desc: app.avatarFor(modelData, app.usersRevision, app.dmRevision)
                                    showRing: false
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text { text: modelData; color: Theme.text; font.pixelSize: Theme.fontSmall; anchors.verticalCenter: parent.verticalCenter }
                            }
                        }
                    }
                }

                RowLayout {
                    visible: panel.act.active
                    Layout.fillWidth: true
                    spacing: 8
                    PrimaryButton {
                        visible: !panel.act.joined
                        enabled: !panel.act.full
                        implicitHeight: 32
                        Layout.fillWidth: true
                        icon: "play"
                        text: panel.act.full ? qsTr("Etkinlik dolu") : qsTr("Katıl")
                        onClicked: { panel.act.join(); panel.showStage(); panel.close() }
                    }
                    PrimaryButton {
                        visible: panel.act.joined
                        implicitHeight: 32
                        Layout.fillWidth: true
                        icon: "monitor"
                        text: qsTr("Göster")
                        onClicked: { panel.showStage(); panel.close() }
                    }
                    PrimaryButton {
                        visible: panel.act.joined
                        implicitHeight: 32
                        variant: "secondary"
                        icon: "logout"
                        text: qsTr("Ayrıl")
                        onClicked: panel.act.leave()
                    }
                    PrimaryButton {
                        visible: panel.act.canStop
                        implicitHeight: 32
                        variant: "danger"
                        text: panel.act.testMode ? qsTr("Testi kapat") : qsTr("Bitir")
                        onClicked: {
                            if (panel.act.testMode) { panel.act.stop(); return }
                            const act = panel.act
                            window.confirm({ title: qsTr("Etkinliği bitir"), confirmText: qsTr("Bitir"),
                                             text: qsTr("Etkinlik herkes için kapanacak.") }, () => act.stop())
                        }
                    }
                }
            }
        }

        // ---------------------------------------------------- katalog
        Text {
            Layout.leftMargin: 16
            Layout.topMargin: 6
            Layout.bottomMargin: 4
            text: qsTr("SUNUCUDAKİ ETKİNLİKLER")
            color: Theme.textMuted
            font.pixelSize: Theme.fontSmall
            font.weight: Font.Bold
            font.letterSpacing: 0.6
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 330)
            Layout.bottomMargin: 8
            clip: true
            model: panel.act.catalog
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ThinScrollBar {}
            delegate: Rectangle {
                id: row
                required property var modelData
                readonly property bool running: panel.act.active && panel.act.activityId === modelData.id
                width: list.width
                height: 70
                color: rowMa.containsMouse ? Theme.hoverTint : "transparent"
                MouseArea { id: rowMa; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 12
                    spacing: 10
                    Rectangle {
                        width: 38; height: 38; radius: 10
                        color: Theme.bg3
                        RoomIcon { anchors.centerIn: parent; icon: row.modelData.icon; size: 20; color: Theme.accentText }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text { text: row.modelData.name; color: Theme.text; font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold; elide: Text.ElideRight; Layout.fillWidth: true }
                        Text {
                            text: row.modelData.description !== "" ? row.modelData.description : row.modelData.id
                            color: Theme.textDim
                            font.pixelSize: Theme.fontSmall
                            elide: Text.ElideRight
                            maximumLineCount: 2
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        Text {
                            text: row.modelData.minPlayers === row.modelData.maxPlayers
                                  ? qsTr("%n kişi", "", row.modelData.maxPlayers)
                                  : qsTr("%1–%2 kişi").arg(row.modelData.minPlayers).arg(row.modelData.maxPlayers)
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontTiny
                        }
                    }
                    PrimaryButton {
                        implicitHeight: 28
                        implicitWidth: 76
                        variant: row.running ? "secondary" : "primary"
                        enabled: !panel.act.active || row.running
                        text: row.running ? (panel.act.joined ? qsTr("Açık") : qsTr("Katıl")) : qsTr("Başlat")
                        onClicked: {
                            if (row.running) { if (!panel.act.joined) panel.act.join() }
                            else panel.act.start(row.modelData.id)
                            panel.showStage()
                            panel.close()
                        }
                    }
                }
            }
        }

        // developer: try on your own computer before uploading to the server (only while `activities/developer` is on;
        // off by default: an ordinary user is not offered running activities from a local folder)
        Rectangle { visible: panel.devMode; Layout.fillWidth: true; height: 1; color: Theme.border }
        RowLayout {
            visible: panel.devMode
            Layout.fillWidth: true
            Layout.margins: 10
            Layout.leftMargin: 16
            spacing: 8
            Icon { name: "code"; size: 15; color: Theme.textMuted }
            Text {
                Layout.fillWidth: true
                text: qsTr("Etkinlik geliştiriyorsan: klasörden test et")
                color: Theme.textDim
                font.pixelSize: Theme.fontCaption
                elide: Text.ElideRight
            }
            PrimaryButton {
                implicitHeight: 28
                implicitWidth: 96
                variant: "secondary"
                enabled: !panel.act.joined || panel.act.testMode
                text: qsTr("Klasör seç")
                onClicked: folderDlg.open()
            }
        }
        FolderDialog {
            id: folderDlg
            title: qsTr("Etkinlik klasörü (activity.conf ve main.qml içeren)")
            onAccepted: {
                if (panel.act.startLocal(selectedFolder.toString())) { panel.showStage(); panel.close() }
            }
        }

        Text {
            visible: list.count === 0
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            Layout.bottomMargin: 14
            wrapMode: Text.Wrap
            text: panel.act.catalogLoading ? qsTr("Yükleniyor…")
                  : qsTr("Sunucuda henüz etkinlik yok. Yönetici, sunucudaki etkinlik klasörüne paket ekleyebilir (sona-admin etkinlikler).")
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }
    }
}
