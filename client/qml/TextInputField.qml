import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    property alias text: field.text
    property alias field: field
    property string label
    property string placeholder
    property string icon
    property bool password: false
    property bool reveal: false
    property bool error: false
    property bool ltr: false   // address/password: left to right even in a right to left interface
    signal accepted()

    spacing: 6

    Text {
        visible: root.label !== ""
        text: root.label
        color: root.error ? Theme.danger : Theme.textDim
        font.pixelSize: Theme.fontSmall
        font.weight: Font.Bold
        font.letterSpacing: 0.6
        font.capitalization: Font.AllUppercase
    }

    TextField {
        id: field
        LayoutMirroring.enabled: !root.ltr && language.rightToLeft
        horizontalAlignment: root.ltr ? TextInput.AlignLeft : undefined
        Layout.fillWidth: true
        placeholderText: root.placeholder
        placeholderTextColor: Theme.textMuted
        echoMode: root.password && !root.reveal ? TextInput.Password : TextInput.Normal
        color: Theme.text
        selectionColor: Theme.accent
        selectedTextColor: Theme.textOnColor
        selectByMouse: true
        font.pixelSize: Theme.fontBodyLg
        leftPadding: root.icon !== "" ? 40 : 14
        rightPadding: root.password ? 40 : 14
        topPadding: 11
        bottomPadding: 11
        onAccepted: root.accepted()

        background: Rectangle {
            radius: 8
            color: Theme.bg0
            border.width: 1
            border.color: root.error ? Theme.danger : field.activeFocus ? Theme.accent : field.hovered ? Theme.borderStrong : Theme.border
            Behavior on border.color { ColorAnimation { duration: Theme.animFast } }
        }

        Icon {
            visible: root.icon !== ""
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            name: root.icon
            size: 17
            color: field.activeFocus ? Theme.accentText : Theme.textMuted
        }

        IconButton {
            visible: root.password
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            width: 32
            height: 32
            icon: root.reveal ? "eyeOff" : "eye"
            iconSize: 17
            tooltip: root.reveal ? qsTr("Gizle") : qsTr("Göster")
            onClicked: root.reveal = !root.reveal
        }
    }
}
