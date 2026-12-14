import QtQuick

// Room icon: "" → #, "preset:<name>" → line icon, "emoji:<emoji>" → emoji
Item {
    id: ri
    property string icon
    property real size: 17
    property color color: Theme.textMuted
    readonly property bool isEmoji: icon.indexOf("emoji:") === 0
    readonly property string iconName: icon.indexOf("preset:") === 0 ? icon.substring(7) : "hash"
    implicitWidth: size
    implicitHeight: size

    Icon {
        anchors.centerIn: parent
        visible: !ri.isEmoji
        name: ri.iconName
        size: ri.size
        color: ri.color
    }
    Text {
        anchors.centerIn: parent
        visible: ri.isEmoji
        text: ri.isEmoji ? ri.icon.substring(6) : ""
        font.family: Theme.emojiFont
        font.pixelSize: Math.round(ri.size * 0.92)
        color: Theme.text
    }
}
