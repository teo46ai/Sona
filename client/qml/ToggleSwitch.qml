import QtQuick
import QtQuick.Layouts

// Title + description + switch row
Item {
    id: root
    property string title
    property string description
    property bool checked: false
    signal toggled(bool value)

    implicitHeight: Math.max(44, col.implicitHeight + 12)
    implicitWidth: 300
    opacity: enabled ? 1 : 0.45
    // Keyboard: focus with Tab, Space/Enter toggles; ring around the switch when focused
    activeFocusOnTab: visible && enabled
    function toggle() {
        root.checked = !root.checked
        root.toggled(root.checked)
    }
    Keys.onSpacePressed: toggle()
    Keys.onReturnPressed: toggle()
    Keys.onEnterPressed: toggle()

    ColumnLayout {
        id: col
        anchors.left: parent.left
        anchors.right: track.left
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2
        Text {
            text: root.title
            color: Theme.text
            font.pixelSize: Theme.fontBodyLg
            font.weight: Font.Medium
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
        Text {
            visible: root.description !== ""
            text: root.description
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
    }

    Rectangle {
        id: track
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        width: 42
        height: 24
        radius: 12
        color: root.checked ? Theme.accent : Theme.switchOff
        border.width: root.activeFocus ? 2 : 0
        border.color: Theme.focusRing
        Behavior on color { ColorAnimation { duration: Theme.animNormal } }
        Rectangle {
            width: 18
            height: 18
            radius: 9
            y: 3
            x: root.checked ? parent.width - width - 3 : 3
            color: Theme.textOnColor
            Behavior on x { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: root.toggle()
    }
}
