import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Left panel: cards of the people in the room.
// With few people a single column of wide cards with fixed (automatic) height; if too crowded to fit
// it switches to two columns of square cards. The person's banner behind, avatar in the middle. Click opens a private chat.
Rectangle {
    id: root
    color: Theme.bg1
    signal watchRequested(int userId)

    readonly property bool inDm: app.currentDm !== ""
    readonly property var members: inDm ? (app.dmPeerInfo.name ? [app.dmPeerInfo] : []) : app.roomMembers
    readonly property int pad: 12
    readonly property int gap: 10
    readonly property real innerW: Math.max(0, width - pad * 2)
    readonly property real innerH: Math.max(0, height - pad * 2)
    // single column: automatic by width, limited height
    readonly property real wideH: Math.round(Math.max(140, Math.min(innerW * 0.58, 220)))
    readonly property bool twoCols: !inDm && members.length > 1 && innerW >= 280
                                    && members.length * (wideH + gap) - gap > innerH
    readonly property int cols: twoCols ? 2 : 1
    readonly property real cellW: Math.floor((innerW + gap) / cols)
    readonly property real cardW: cellW - gap
    readonly property real cardH: twoCols ? Math.round(cardW * 1.0) : (inDm ? Math.max(wideH, Math.min(innerH, 340)) : wideH)

    GridView {
        id: grid
        anchors.fill: parent
        anchors.margins: root.pad
        anchors.rightMargin: root.pad - root.gap
        clip: true
        model: root.members
        cellWidth: root.cellW
        cellHeight: root.cardH + root.gap
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ThinScrollBar {}

        add: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 180 }
                NumberAnimation { property: "scale"; from: 0.94; to: 1; duration: 200; easing.type: Easing.OutCubic }
            }
        }
        displaced: Transition { NumberAnimation { properties: "x,y"; duration: 200; easing.type: Easing.OutCubic } }

        delegate: Item {
            id: card
            width: root.cardW
            height: root.cardH
            readonly property var u: modelData
            readonly property bool speaking: app.speakingUsers.indexOf(u.userId) >= 0
            readonly property bool isSelf: u.isSelf === true
            readonly property bool live: u.streaming === true && !isSelf
            readonly property bool watching: {
                const a = app.activeStreams
                for (let i = 0; i < a.length; ++i) if (a[i].userId === u.userId) return a[i].watching === true
                return false
            }
            readonly property bool square: root.twoCols
            readonly property real avatarSize: square ? Math.max(44, Math.min(width * 0.46, 104))
                                                      : Math.max(56, Math.min(height * 0.46, 112))

            Banner {
                anchors.fill: parent
                name: card.u.name || ""
                desc: card.u.banner || ""
                radius: 14
            }

            Rectangle {
                anchors.fill: parent
                radius: 14
                color: cardMa.containsMouse && !root.inDm ? Theme.cardHover : "transparent"
                border.width: 1
                border.color: cardMa.containsMouse && !root.inDm ? Theme.cardBorderHover : Theme.cardBorder
            }
            // speaking frame: drawn INSIDE the card (so list clipping does not cut the edges), outer glow + inner line
            Rectangle {
                anchors.fill: parent
                radius: 14
                color: "transparent"
                border.width: 3
                border.color: Theme.speaking
                opacity: card.speaking ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 3
                    radius: 11
                    color: "transparent"
                    border.width: 2
                    border.color: Qt.rgba(Theme.speaking.r, Theme.speaking.g, Theme.speaking.b, 0.35)
                }
            }

            ColumnLayout {
                anchors.centerIn: parent
                anchors.verticalCenterOffset: card.square ? 2 : 0
                width: parent.width - 20
                spacing: card.square ? 6 : 10

                Item {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: card.avatarSize
                    implicitHeight: card.avatarSize
                    Avatar {
                        anchors.fill: parent
                        name: card.u.name || ""
                        desc: card.u.avatar || ""
                        size: card.avatarSize
                        speaking: card.speaking
                    }
                    // semi transparent WATCH button over the avatar if streaming
                    Rectangle {
                        visible: card.live
                        anchors.centerIn: parent
                        width: watchRow.implicitWidth + 22
                        height: Math.max(30, Math.min(38, card.avatarSize * 0.34))
                        radius: height / 2
                        color: cardMa.containsMouse ? Qt.rgba(0.93, 0.26, 0.33, 0.92) : Qt.rgba(0.05, 0.05, 0.08, 0.62)
                        border.width: 1
                        border.color: Qt.rgba(1, 1, 1, cardMa.containsMouse ? 0.5 : 0.25)
                        Behavior on color { ColorAnimation { duration: Theme.animFast } }
                        Row {
                            id: watchRow
                            anchors.centerIn: parent
                            spacing: 6
                            Icon { name: card.watching ? "monitor" : "play"; size: 14; color: Theme.textOnColor; anchors.verticalCenter: parent.verticalCenter }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: card.watching ? qsTr("İZLENİYOR") : qsTr("İZLE")
                                color: Theme.textOnColor
                                font.pixelSize: Theme.fontCaption
                                font.weight: Font.Black
                                font.letterSpacing: 0.6
                            }
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: card.u.name || ""
                    color: Theme.textOnColor
                    font.pixelSize: card.square ? Math.max(14, Math.min(18, card.width * 0.1)) : Math.max(17, Math.min(24, card.height * 0.12))
                    font.weight: Font.Bold
                    elide: Text.ElideRight
                    style: Text.Raised
                    styleColor: Qt.rgba(0, 0, 0, 0.4)
                }
                Row {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 6
                    visible: card.u.streaming === true || card.u.muted === true || card.u.deafened === true || root.inDm
                    Rectangle {
                        visible: card.u.streaming === true
                        width: liveTxt.implicitWidth + 12; height: 20; radius: 5
                        color: Theme.live
                        Text { id: liveTxt; anchors.centerIn: parent; text: qsTr("CANLI"); color: Theme.textOnColor; font.pixelSize: Theme.fontTiny; font.weight: Font.Black }
                    }
                    StatusChip { visible: card.u.muted === true && card.u.deafened !== true; icon: "micOff" }
                    StatusChip { visible: card.u.deafened === true; icon: "headphonesOff" }
                    Rectangle {
                        visible: root.inDm
                        height: 24
                        width: dmState.implicitWidth + 18
                        radius: 12
                        color: Qt.rgba(0, 0, 0, 0.45)
                        Row {
                            id: dmState
                            anchors.centerIn: parent
                            spacing: 6
                            Rectangle { width: 8; height: 8; radius: 4; anchors.verticalCenter: parent.verticalCenter; color: card.u.online ? Theme.success : Theme.textMuted }
                            Text {
                                text: card.u.online ? (card.u.channelName ? qsTr("%1 odasında").arg(card.u.channelName) : qsTr("Çevrimiçi")) : qsTr("Çevrimdışı")
                                color: Theme.textOnColor
                                font.pixelSize: Theme.fontCaption
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }
                }
            }

            // ipucu
            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                visible: cardMa.containsMouse && !root.inDm
                radius: 7
                color: Qt.rgba(0, 0, 0, 0.6)
                width: card.square ? 26 : hint.implicitWidth + 16
                height: 26
                Row {
                    id: hint
                    anchors.centerIn: parent
                    spacing: 6
                    Icon { name: card.isSelf ? "edit" : card.live ? "monitor" : "message"; size: 13; color: Theme.textOnColor; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        visible: !card.square
                        text: card.isSelf ? qsTr("Profili düzenle") : card.live ? qsTr("Yayını aç") : qsTr("Mesaj gönder")
                        color: Theme.textOnColor
                        font.pixelSize: Theme.fontSmall
                        font.weight: Font.DemiBold
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }

            MouseArea {
                id: cardMa
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: root.inDm ? Qt.ArrowCursor : Qt.PointingHandCursor
                onClicked: {
                    if (root.inDm) return
                    if (card.isSelf) window.openSettings(0)
                    else if (card.live) {
                        if (!card.watching) app.watchStream(card.u.userId)
                        root.watchRequested(card.u.userId)
                    } else window.showProfile(card.u.name, cardMa, cardMa.mouseX + 12, cardMa.mouseY)
                }
                onDoubleClicked: if (!root.inDm && !card.isSelf) app.openDm(card.u.name)
            }
        }
    }

    FadeEdges { anchors.fill: grid; target: grid; color: Theme.bg1; size: 18 }

    // empty room
    Column {
        anchors.centerIn: parent
        width: parent.width - 48
        spacing: 14
        visible: root.members.length === 0
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 72; height: 72; radius: 36
            color: Theme.bg3
            Icon { anchors.centerIn: parent; name: root.inDm ? "user" : "volume"; size: 32; color: Theme.textMuted }
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: root.inDm ? "" : qsTr("Bu ses odasında kimse yok")
            color: Theme.text
            font.pixelSize: Theme.fontTitle
            font.weight: Font.Bold
            wrapMode: Text.WordWrap
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("Katılanlar burada kart olarak görünür. Bir karta tıklayarak o kişiyle özel mesajlaşabilirsin.")
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            lineHeight: 1.15
            wrapMode: Text.WordWrap
            visible: !root.inDm
        }
        PrimaryButton {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: !root.inDm && app.voiceChannelId !== app.currentChannelId
            icon: "volume"
            text: qsTr("Odaya katıl")
            onClicked: app.joinVoice(app.currentChannelId)
        }
    }

    component StatusChip: Rectangle {
        property string icon
        width: 26; height: 22; radius: 6
        color: Qt.rgba(0, 0, 0, 0.5)
        Icon { anchors.centerIn: parent; name: parent.icon; size: 14; color: Theme.dangerText }
    }
}
