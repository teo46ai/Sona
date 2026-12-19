import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    property bool stageFullscreen: false
    property bool chatCollapsed: false
    property bool preferStage: true        // stage or people cards while streaming
    property int sidebarWidth: appSettings.value("ui/sidebarWidth")
    property int chatWidth: appSettings.value("ui/chatWidth")
    property int membersWidth: appSettings.value("ui/membersWidth") || 340
    readonly property int membersMin: 240
    readonly property int membersMax: Math.max(membersMin, Math.min(620, body.width - 380))
    readonly property bool hasStreams: app.streams.count > 0 || app.activities.joined   // there is something to show on the stage
    readonly property bool stageVisible: hasStreams && preferStage
    readonly property bool inDm: app.currentDm !== ""

    onHasStreamsChanged: if (hasStreams) preferStage = true
    // Resource management: when the stage is invisible (people cards view) receivers can pause presentation (decoding continues)
    onStageVisibleChanged: {
        app.setStageVisible(stageVisible)
        // the last stream ended in full screen: the title bar and the exit button must come back
        if (!stageVisible && stageFullscreen) window.toggleStageFullscreen()
    }
    Connections {
        target: app
        function onWatchRequested() { root.preferStage = true }
    }
    Component.onCompleted: app.setStageVisible(stageVisible)
    function openActivities() { actPanel.open() }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        ChannelSidebar {
            Layout.preferredWidth: root.sidebarWidth
            Layout.fillHeight: true
            visible: !root.stageFullscreen
        }

        Splitter {
            visible: !root.stageFullscreen
            onDragged: (dx) => root.sidebarWidth = Math.max(240, Math.min(440, root.sidebarWidth + dx))
            onReleased: appSettings.setValue("ui/sidebarWidth", root.sidebarWidth)
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // permanent warning on an unencrypted (old server) connection; visible in full screen too
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 28
                visible: app.insecureConnection
                color: Theme.danger
                Text {
                    anchors.centerIn: parent
                    width: parent.width - 16
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    text: qsTr("Şifresiz bağlantı: mesajlar, ses ve görüntü ağda okunabilir")
                    color: Theme.textOnColor
                    font.pixelSize: Theme.fontCaption
                    font.weight: Font.Bold
                }
            }

            // --------------------------------------------------- header
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 52
                visible: !root.stageFullscreen
                color: Theme.bg2
                z: 2
                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 10
                    spacing: 10

                    Icon { visible: root.inDm; name: "at"; size: 20; color: Theme.textMuted }
                    RoomIcon {
                        visible: !root.inDm
                        icon: app.currentChannelIcon
                        size: 20
                        color: app.currentChannelColor !== "" ? Theme.readable(app.currentChannelColor) : Theme.textMuted
                    }
                    Text {
                        text: root.inDm ? app.currentDm : app.currentChannelName
                        color: !root.inDm && app.currentChannelColor !== "" ? Theme.readable(app.currentChannelColor) : Theme.text
                        font.pixelSize: Theme.fontHeading
                        font.weight: Font.Bold
                    }
                    Text {
                        visible: root.inDm
                        text: app.dmPeerInfo.online ? qsTr("çevrimiçi") : qsTr("çevrimdışı")
                        color: app.dmPeerInfo.online ? Theme.success : Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                    Rectangle {
                        width: 1; height: 22; color: Theme.border
                        visible: !root.inDm && app.voiceChannelId === app.currentChannelId && app.voiceChannelId !== 0
                    }
                    Row {
                        visible: !root.inDm && app.voiceChannelId === app.currentChannelId && app.voiceChannelId !== 0
                        spacing: 6
                        Icon { name: "volume"; size: 15; color: Theme.success; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: qsTr("Bu odadasın"); color: Theme.success; font.pixelSize: Theme.fontCaption; anchors.verticalCenter: parent.verticalCenter }
                    }
                    PrimaryButton {
                        visible: !root.inDm && app.voiceChannelId !== app.currentChannelId
                        implicitHeight: 30
                        icon: "volume"
                        text: qsTr("Sese katıl")
                        onClicked: app.joinVoice(app.currentChannelId)
                    }

                    Item { Layout.fillWidth: true }

                    // activities: live badge if a session is active, else an icon button
                    Rectangle {
                        id: actBtn
                        visible: app.connectionState === 2
                        implicitWidth: app.activities.active ? actRow.implicitWidth + 20 : 34
                        implicitHeight: 30
                        radius: 15
                        color: actPanel.visible ? Theme.bg4
                             : app.activities.active ? (actMa.containsMouse ? Qt.lighter(Theme.accentSoft, 1.15) : Theme.accentSoft)
                             : actMa.containsMouse ? Theme.bg3 : "transparent"
                        border.width: app.activities.active ? 1 : 0
                        border.color: Theme.accent
                        Behavior on color { ColorAnimation { duration: Theme.animFast } }
                        Behavior on implicitWidth { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
                        clip: true
                        Row {
                            id: actRow
                            anchors.centerIn: parent
                            spacing: 7
                            Icon {
                                name: "gamepad"
                                size: 17
                                color: app.activities.active ? Theme.accentText : actMa.containsMouse ? Theme.text : Theme.textDim
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Rectangle {
                                visible: app.activities.active
                                width: 7; height: 7; radius: 4
                                color: Theme.live
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                visible: app.activities.active
                                text: app.activities.testMode ? qsTr("TEST: %1").arg(app.activities.name)
                                      : app.activities.joined ? app.activities.name
                                      : qsTr("Aktif etkinlik: %1").arg(app.activities.name)
                                color: Theme.text
                                font.pixelSize: Theme.fontCaption
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                width: Math.min(implicitWidth, 200)
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                visible: app.activities.active
                                text: app.activities.testMode ? "" : app.activities.joined ? qsTr("katıldın") : qsTr("Katıl")
                                color: Theme.accentText
                                font.pixelSize: Theme.fontCaption
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                        MouseArea {
                            id: actMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: actPanel.visible ? actPanel.close() : actPanel.open()
                        }
                        ToolTip.visible: actMa.containsMouse && !actPanel.visible && !app.activities.active
                        ToolTip.text: qsTr("Etkinlikler")
                        ToolTip.delay: Theme.tooltipDelay

                        ActivityPanel {
                            id: actPanel
                            x: Math.min(0, actBtn.width - width)
                            y: actBtn.height + 8
                            onShowStage: root.preferStage = true
                        }
                    }

                    // live streams
                    Repeater {
                        model: app.activeStreams
                        delegate: Rectangle {
                            visible: !modelData.isSelf
                            implicitWidth: liveRow.implicitWidth + 18
                            implicitHeight: 30
                            radius: 15
                            color: modelData.watching ? Theme.accentSoft : liveMa.containsMouse ? Theme.bg4 : Theme.bg3
                            border.width: 1
                            border.color: modelData.watching ? Theme.accent : Theme.border
                            Row {
                                id: liveRow
                                anchors.centerIn: parent
                                spacing: 7
                                Rectangle {
                                    width: 8; height: 8; radius: 4
                                    color: modelData.degraded ? Theme.warning : Theme.live
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text { text: modelData.name; color: Theme.text; font.pixelSize: Theme.fontCaption; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
                                Text {
                                    text: modelData.watching ? qsTr("izleniyor") : qsTr("İzle")
                                    color: modelData.watching ? Theme.accentText : Theme.textDim
                                    font.pixelSize: Theme.fontCaption
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                            MouseArea {
                                id: liveMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (modelData.watching) app.unwatchStream(modelData.userId)
                                    else { app.watchStream(modelData.userId); root.preferStage = true }
                                }
                            }
                        }
                    }

                    IconButton {
                        visible: root.hasStreams
                        icon: root.preferStage ? "users" : "monitor"
                        tooltip: root.preferStage ? qsTr("Kişi kartlarını göster")
                                 : app.activities.joined ? qsTr("Sahneyi göster") : qsTr("Yayınları göster")
                        onClicked: root.preferStage = !root.preferStage
                    }
                    IconButton {
                        visible: root.stageVisible
                        icon: root.chatCollapsed ? "message" : "panelRight"
                        tooltip: root.chatCollapsed ? qsTr("Sohbeti göster") : qsTr("Sohbeti gizle")
                        onClicked: root.chatCollapsed = !root.chatCollapsed
                    }
                    // quick switcher (Ctrl+K)
                    Rectangle {
                        Layout.leftMargin: 4
                        implicitWidth: searchRow.implicitWidth + 20
                        implicitHeight: 30
                        radius: 8
                        color: searchMa.containsMouse ? Theme.bg3 : Theme.bg1
                        border.width: 1
                        border.color: searchMa.containsMouse ? Theme.borderStrong : Theme.border
                        Behavior on color { ColorAnimation { duration: Theme.animFast } }
                        Row {
                            id: searchRow
                            anchors.centerIn: parent
                            spacing: 8
                            Icon { name: "search"; size: 14; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
                            Text { text: qsTr("Ara"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; anchors.verticalCenter: parent.verticalCenter; visible: root.width > 900 }
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                implicitWidth: kTxt.implicitWidth + 10
                                implicitHeight: 18
                                radius: 4
                                color: Theme.bg3
                                Text { id: kTxt; anchors.centerIn: parent; text: "Ctrl K"; color: Theme.textMuted; font.pixelSize: Theme.fontTiny; font.weight: Font.DemiBold }
                            }
                        }
                        MouseArea { id: searchMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: window.openSwitcher() }
                    }
                }
            }

            // reconnect strip
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: app.connectionState === 3 ? 40 : 0
                visible: Layout.preferredHeight > 0
                clip: true
                color: Theme.warningSoft
                Behavior on Layout.preferredHeight { NumberAnimation { duration: Theme.animNormal } }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 10
                    spacing: 10
                    BusyIndicator { running: app.connectionState === 3; Layout.preferredWidth: 22; Layout.preferredHeight: 22 }
                    Text { text: app.statusText; color: Theme.warning; font.pixelSize: Theme.fontBody; font.weight: Font.Medium; Layout.fillWidth: true; elide: Text.ElideRight }
                    PrimaryButton { implicitHeight: 28; variant: "ghost"; text: qsTr("Vazgeç"); onClicked: app.disconnectFromServer() }
                }
            }

            // ----------------------------------------------- body
            Item {
                id: body
                Layout.fillWidth: true
                Layout.fillHeight: true

                RowLayout {
                    anchors.fill: parent
                    spacing: 0

                    // left: cards of people in the room (or the DM person's profile) — width adjustable by dragging
                    MemberCards {
                        visible: !root.stageVisible
                        Layout.fillHeight: true
                        Layout.preferredWidth: Math.max(root.membersMin, Math.min(root.membersMax, root.membersWidth))
                    }
                    Splitter {
                        visible: !root.stageVisible
                        onDragged: (dx) => root.membersWidth = Math.max(root.membersMin, Math.min(root.membersMax, root.membersWidth + dx))
                        onReleased: appSettings.setValue("ui/membersWidth", root.membersWidth)
                        onReset: { root.membersWidth = 340; appSettings.setValue("ui/membersWidth", 340) }
                    }

                    StreamStage {
                        visible: root.stageVisible
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        fullscreen: root.stageFullscreen
                    }
                    Splitter {
                        visible: root.stageVisible && !root.chatCollapsed && !root.stageFullscreen
                        onDragged: (dx) => root.chatWidth = Math.max(300, Math.min(700, root.chatWidth - dx))
                        onReleased: appSettings.setValue("ui/chatWidth", root.chatWidth)
                    }

                    // right 70%: chat
                    ChatView {
                        visible: !root.stageVisible || (!root.chatCollapsed && !root.stageFullscreen)
                        Layout.fillHeight: true
                        Layout.fillWidth: !root.stageVisible
                        Layout.minimumWidth: 340
                        Layout.preferredWidth: root.stageVisible ? root.chatWidth : -1
                    }
                }
            }
        }
    }

    component Splitter: Rectangle {
        id: sp
        signal dragged(real dx)
        signal released()
        signal reset()
        Layout.fillHeight: true
        Layout.preferredWidth: 1
        z: 5
        color: spMa.pressed ? Theme.accent : spMa.containsMouse ? Theme.borderStrong : Theme.border
        Behavior on color { ColorAnimation { duration: Theme.animFast } }
        // grip: visible on hover
        Rectangle {
            anchors.centerIn: parent
            width: 4
            height: 36
            radius: 2
            color: spMa.pressed ? Theme.accent : Theme.textMuted
            opacity: spMa.containsMouse || spMa.pressed ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.animFast } }
        }
        MouseArea {
            id: spMa
            anchors.fill: parent
            anchors.leftMargin: -5
            anchors.rightMargin: -5
            hoverEnabled: true
            cursorShape: Qt.SplitHCursor
            onDoubleClicked: sp.reset()
            property real lastX: 0
            onPressed: (m) => lastX = mapToItem(null, m.x, 0).x
            onPositionChanged: (m) => {
                if (!pressed) return
                const gx = mapToItem(null, m.x, 0).x
                sp.dragged(gx - lastX)
                lastX = gx
            }
            onReleased: sp.released()
        }
    }
}
