import QtQuick
import QtQuick.Controls

Rectangle {
    id: root
    property string text
    property string icon
    property string variant: "primary"   // primary | secondary | danger | ghost
    property bool busy: false
    readonly property bool hovered: ma.containsMouse
    signal clicked()

    implicitWidth: Math.max(110, row.implicitWidth + 32)
    implicitHeight: 42
    radius: 8
    opacity: enabled ? 1 : 0.45

    readonly property color base: variant === "primary" ? Theme.accent
                                : variant === "danger" ? Theme.danger
                                : variant === "secondary" ? Theme.bg4 : "transparent"
    color: ma.pressed ? Qt.darker(base, 1.15) : hovered ? Qt.lighter(base, variant === "ghost" ? 1 : 1.12) : base
    // Keyboard: focus with Tab, Enter/Space triggers; 2 px accent ring when focused
    activeFocusOnTab: visible && enabled
    border.width: activeFocus ? 2 : variant === "ghost" ? 1 : 0
    border.color: activeFocus ? Theme.focusRing : hovered ? Theme.borderStrong : Theme.border
    function _activate() { if (enabled && !busy) clicked() }
    Keys.onReturnPressed: _activate()
    Keys.onEnterPressed: _activate()
    Keys.onSpacePressed: _activate()
    Behavior on color { ColorAnimation { duration: Theme.animFast } }
    scale: ma.pressed ? 0.98 : 1
    Behavior on scale { NumberAnimation { duration: 90 } }

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 8
        BusyIndicator {
            visible: root.busy
            running: root.busy
            width: 20
            height: 20
            anchors.verticalCenter: parent.verticalCenter
            contentItem: Item {
                RotationAnimator on rotation { from: 0; to: 360; duration: 900; loops: Animation.Infinite; running: root.busy }
                Rectangle {
                    anchors.fill: parent
                    radius: width / 2
                    color: "transparent"
                    border.width: 2
                    border.color: Qt.rgba(1, 1, 1, 0.25)
                }
                Rectangle {
                    width: 6; height: 6; radius: 3
                    color: Theme.textOnColor
                    x: parent.width / 2 - 3
                    y: -1
                }
            }
        }
        Icon {
            visible: root.icon !== "" && !root.busy
            name: root.icon
            size: 18
            color: root.variant === "ghost" || root.variant === "secondary" ? Theme.text : Theme.textOnColor
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: root.text
            color: root.variant === "ghost" || root.variant === "secondary" ? Theme.text : Theme.textOnColor
            font.pixelSize: Theme.fontBodyLg
            font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        enabled: root.enabled && !root.busy
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
