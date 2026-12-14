import QtQuick
import QtQuick.Controls

Rectangle {
    id: root
    property string icon
    property real iconSize: 20
    property color iconColor: hovered ? Theme.text : Theme.textDim
    property bool active: false              // e.g. muted -> red
    property color activeColor: Theme.danger
    property bool highlighted: false         // e.g. stream on -> highlighted background
    property string tooltip
    readonly property bool hovered: ma.containsMouse
    signal clicked()
    signal rightClicked()

    implicitWidth: 34
    implicitHeight: 34
    radius: 8
    color: highlighted ? (ma.pressed ? Theme.accentPressed : Theme.accent)
                       : ma.pressed ? Theme.bg4 : hovered ? Theme.bg3 : "transparent"
    opacity: enabled ? 1 : 0.4
    Behavior on color { ColorAnimation { duration: Theme.animFast } }
    // Keyboard: focus with Tab, Enter/Space triggers; the focus ring is the root's own border (no extra object).
    // A mouse click takes no focus, so the ring shows only in keyboard navigation.
    activeFocusOnTab: visible && enabled
    border.width: activeFocus ? 2 : 0
    border.color: Theme.focusRing
    Keys.onReturnPressed: root.clicked()
    Keys.onEnterPressed: root.clicked()
    Keys.onSpacePressed: root.clicked()
    Keys.onMenuPressed: root.rightClicked()

    Icon {
        anchors.centerIn: parent
        name: root.icon
        size: root.iconSize
        color: root.highlighted ? Theme.textOnColor : root.active ? root.activeColor : root.iconColor
        scale: ma.pressed ? 0.9 : 1
        Behavior on scale { NumberAnimation { duration: 90 } }
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: (m) => m.button === Qt.RightButton ? root.rightClicked() : root.clicked()
    }

    ToolTip.visible: tooltip !== "" && (hovered || activeFocus)
    ToolTip.text: tooltip
    ToolTip.delay: Theme.tooltipDelay
}
