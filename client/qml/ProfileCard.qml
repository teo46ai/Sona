import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Profile card (popover). Single instance in Main.qml, created only when opened with LazyPopup:
//   window.showProfile(name, sourceItem, x, y)
// Chat, sidebar and member cards open the same card. Person data is read once on opening (app.userInfo);
// refreshed on usersChanged while the card is open.
Popup {
    id: card
    property string userName
    property var info: ({})
    readonly property bool online: info.online === true
    readonly property bool isSelf: info.isSelf === true
    readonly property int uid: info.userId || 0
    property int volume: 100

    function show(name, src, px, py) {
        userName = name
        refresh()
        volume = uid ? app.userVolume(uid) : 100
        const p = src ? src.mapToItem(Overlay.overlay, px || 0, py || 0) : Qt.point(px || 0, py || 0)
        const W = Overlay.overlay ? Overlay.overlay.width : 1000
        const H = Overlay.overlay ? Overlay.overlay.height : 800
        x = Math.max(8, Math.min(p.x, W - width - 8))
        y = Math.max(8, Math.min(p.y, H - implicitHeight - 8))
        open()
        forceActiveFocus()
    }
    function refresh() { info = app.userInfo(userName) }
    function toggleWatch() {
        app.isWatching(uid) ? app.unwatchStream(uid) : app.watchStream(uid)
        close()
    }

    parent: Overlay.overlay
    width: 300
    padding: 0
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { radius: Theme.radiusLg; color: Theme.popupBg; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.animFast } }

    Connections {
        target: app
        enabled: card.visible
        function onUsersChanged() { card.refresh() }
    }

    contentItem: ColumnLayout {
        spacing: 0
        Item {
            Layout.fillWidth: true
            implicitHeight: 96
            Banner {
                anchors.fill: parent
                anchors.margins: 1
                name: card.userName
                desc: card.info.banner || ""
                radius: Theme.radiusLg - 1
                dim: false
            }
            Avatar {
                x: Theme.sp4
                y: 52
                name: card.userName
                desc: card.info.avatar || ""
                size: 64
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.sp4
            Layout.topMargin: 26
            spacing: Theme.sp2
            Text {
                text: card.userName
                color: Theme.text
                font.pixelSize: Theme.fontHeading
                font.weight: Font.Bold
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            // state: in voice / streaming / muted / offline
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.textDim
                font.pixelSize: Theme.fontCaption
                text: {
                    if (!card.online) return qsTr("Çevrimdışı")
                    let parts = []
                    parts.push(card.info.channelName ? qsTr("Seste: %1").arg(card.info.channelName) : qsTr("Çevrimiçi"))
                    if (card.info.streaming) parts.push(qsTr("yayında"))
                    if (card.info.deafened) parts.push(qsTr("sağırlaştırılmış"))
                    else if (card.info.muted) parts.push(qsTr("mikrofonu kapalı"))
                    return parts.join(" · ")
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Theme.sp1
                spacing: Theme.sp2
                visible: !card.isSelf
                PrimaryButton {
                    Layout.fillWidth: true
                    implicitHeight: 34
                    icon: "message"
                    text: qsTr("Mesaj gönder")
                    onClicked: { const n = card.userName; card.close(); app.openDm(n) }
                }
                PrimaryButton {
                    visible: card.info.streaming === true
                    implicitHeight: 34
                    variant: "secondary"
                    icon: "eye"
                    text: app.isWatching(card.uid) ? qsTr("Kapat") : qsTr("İzle")
                    onClicked: card.toggleWatch()
                }
            }
            PrimaryButton {
                visible: card.isSelf
                Layout.fillWidth: true
                implicitHeight: 34
                variant: "secondary"
                icon: "settings"
                text: qsTr("Profili düzenle")
                onClicked: { card.close(); window.openSettings(0) }
            }
            SliderRow {
                visible: card.online && !card.isSelf && card.uid > 0
                Layout.fillWidth: true
                title: qsTr("Kullanıcı ses seviyesi")
                suffix: "%"
                from: 0
                to: 200
                stepSize: 5
                value: card.volume
                onMoved: (v) => app.setUserVolume(card.uid, Math.round(v))
            }
        }
    }
}
