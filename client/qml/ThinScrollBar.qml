import QtQuick
import QtQuick.Controls

// Thin scrollbar visible only while scrolling / on hover
ScrollBar {
    id: sb
    padding: 2
    minimumSize: 0.06
    policy: ScrollBar.AsNeeded
    implicitWidth: orientation === Qt.Vertical ? 10 : 100
    implicitHeight: orientation === Qt.Horizontal ? 10 : 100

    contentItem: Rectangle {
        implicitWidth: 6
        implicitHeight: 6
        radius: 3
        color: sb.pressed ? Theme.scrollThumbPressed : sb.hovered ? Theme.scrollThumbHover : Theme.scrollThumb
        opacity: sb.size < 1.0 && (sb.active || sb.hovered) ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 260 } }
    }
    background: Item {}
}
