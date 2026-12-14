import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A single user row in a room / the online list
Rectangle {
    id: root
    property var user: ({})
    property bool compact: false
    readonly property bool speaking: app.speakingUsers.indexOf(user.userId) >= 0
    readonly property bool isSelf: user.isSelf === true

    implicitHeight: (compact ? 36 : 42) - (Theme.compact ? 6 : 0)
    radius: 6
    color: ma.containsMouse ? Theme.bg3 : "transparent"
    Behavior on color { ColorAnimation { duration: Theme.animFast } }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 6
        spacing: 9

        Avatar {
            name: root.user.name || ""
            desc: root.user.avatar || ""
            size: root.compact ? 26 : 30
            speaking: root.speaking
        }
        Text {
            Layout.fillWidth: true
            text: root.user.name || ""
            color: root.speaking ? Theme.text : root.isSelf ? Theme.accentText : Theme.textDim
            font.pixelSize: root.compact ? 14 : 15
            font.weight: root.speaking || root.isSelf ? Font.DemiBold : Font.Medium
            elide: Text.ElideRight
        }
        Rectangle {
            visible: root.user.streaming === true
            implicitWidth: liveTxt.implicitWidth + 10
            implicitHeight: 17
            radius: 4
            color: Theme.live
            Text {
                id: liveTxt
                anchors.centerIn: parent
                text: qsTr("CANLI")
                color: Theme.textOnColor
                font.pixelSize: Theme.fontBadge
                font.weight: Font.Black
                font.letterSpacing: 0.5
            }
        }
        Icon { visible: root.user.muted === true && root.user.deafened !== true; name: "micOff"; size: 15; color: Theme.danger }
        Icon { visible: root.user.deafened === true; name: "headphonesOff"; size: 15; color: Theme.danger }
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onDoubleClicked: if (!root.isSelf) app.openDm(root.user.name)
        onClicked: (m) => {
            if (root.isSelf) {
                if (m.button === Qt.LeftButton) window.openSettings(0)
            } else if (m.button === Qt.RightButton) {
                // profile card (volume, message, watch) single shared instance: no popup per row
                window.showProfile(root.user.name, ma, ma.width + 8, 0)
            } else if (root.user.streaming) {
                app.isWatching(root.user.userId) ? app.unwatchStream(root.user.userId) : app.watchStream(root.user.userId)
            }
        }
    }
}
