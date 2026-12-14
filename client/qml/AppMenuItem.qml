import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

MenuItem {
    id: it
    property string iconName
    property bool danger: false
    implicitHeight: visible ? 34 : 0
    implicitWidth: 218
    padding: 0
    leftPadding: 10
    rightPadding: 10

    contentItem: RowLayout {
        spacing: 10
        Icon {
            visible: it.iconName !== ""
            name: it.iconName
            size: 16
            color: it.highlighted ? Theme.textOnColor : it.danger ? Theme.danger : Theme.textDim
        }
        Text {
            Layout.fillWidth: true
            text: it.text
            color: !it.enabled ? Theme.textMuted : it.highlighted ? Theme.textOnColor : it.danger ? Theme.danger : Theme.text
            font.pixelSize: Theme.fontBody
            font.weight: Font.Medium
            elide: Text.ElideRight
        }
    }
    background: Rectangle {
        radius: 6
        color: it.highlighted && it.enabled ? (it.danger ? Theme.danger : Theme.accent) : "transparent"
    }
}
