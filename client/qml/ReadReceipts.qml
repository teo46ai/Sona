import QtQuick
import QtQuick.Controls

// "Seen" indicator under a message: ✓ + small avatars of those whose read position is at this message.
// On hover, names and avatars of everyone who read this message are listed in a small window.
Item {
    id: rr
    property var readers: []          // those whose read position is at this message (names)
    property real messageId: 0
    property string author
    readonly property int maxShown: 6
    implicitWidth: row.implicitWidth
    implicitHeight: 18
    width: implicitWidth
    height: implicitHeight

    Row {
        id: row
        anchors.verticalCenter: parent.verticalCenter
        spacing: 4
        Icon {
            anchors.verticalCenter: parent.verticalCenter
            name: "checkCheck"
            size: 13
            strokeWidth: 2.4
            color: hover.hovered ? Theme.accentText : Theme.textMuted
        }
        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: -5   // overlapping small avatars
            Repeater {
                model: rr.readers.slice(0, rr.maxShown)
                delegate: Rectangle {
                    required property string modelData
                    width: 18; height: 18; radius: 9
                    color: Theme.bg2   // thin separator ring between avatars
                    Avatar {
                        anchors.centerIn: parent
                        size: 16
                        name: parent.modelData
                        desc: app.avatarFor(parent.modelData, app.usersRevision, app.dmRevision)
                        showRing: false
                    }
                }
            }
        }
        Text {
            visible: rr.readers.length > rr.maxShown
            anchors.verticalCenter: parent.verticalCenter
            text: "+" + (rr.readers.length - rr.maxShown)
            color: Theme.textMuted
            font.pixelSize: Theme.fontSmall
            font.weight: Font.DemiBold
        }
    }

    HoverHandler { id: hover }
    Timer { id: showDelay; interval: 250; running: hover.hovered; onTriggered: if (hover.hovered) pop.open() }
    Connections { target: hover; function onHoveredChanged() { if (!hover.hovered) pop.close() } }

    Popup {
        id: pop
        y: -height - 6
        x: Math.min(0, rr.width - width)
        padding: 10
        closePolicy: Popup.CloseOnEscape
        // take the current list on opening (read positions may have changed)
        property var list: []
        onAboutToShow: list = app.readersOf(rr.messageId, rr.author)
        background: Rectangle {
            radius: 10
            color: Theme.popupBg
            border.width: 1
            border.color: Theme.borderStrong
        }
        enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 } }
        exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }
        contentItem: Column {
            spacing: 6
            Row {
                spacing: 6
                Icon { name: "checkCheck"; size: 13; strokeWidth: 2.4; color: Theme.accentText; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: qsTr("%n kişi gördü", "", pop.list.length)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSmall
                    font.weight: Font.DemiBold
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            Repeater {
                model: pop.list.slice(0, 30)
                delegate: Row {
                    required property var modelData
                    spacing: 8
                    Avatar { size: 22; name: modelData.name; desc: modelData.avatar; showRing: false; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        text: modelData.name
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }
            Text {
                visible: pop.list.length > 30
                text: qsTr("ve %n kişi daha", "", pop.list.length - 30)
                color: Theme.textMuted
                font.pixelSize: Theme.fontSmall
            }
        }
    }
}
