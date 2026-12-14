import QtQuick
import QtQuick.Layouts

// Custom title bar: dragging uses the system's native move loop (smooth, Aero snap supported)
Rectangle {
    id: bar
    property var window
    implicitHeight: 36
    color: Theme.bg0

    // On Windows the caption area is reported to the OS as HTCAPTION (native drag, snap,
    // double click maximize); this MouseArea works only on other platforms.
    MouseArea {
        anchors.fill: parent
        enabled: !frame.native
        acceptedButtons: Qt.LeftButton
        onPressed: frame.startMove()
        onDoubleClicked: frame.toggleMaximize()
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        spacing: 8

        Image {
            source: "qrc:/qt/qml/Telsiz/assets/sona.png"
            sourceSize.width: 36
            sourceSize.height: 36
            Layout.preferredWidth: 18
            Layout.preferredHeight: 18
            smooth: true
        }
        Text {
            text: "Sona"
            color: Theme.textDim
            font.pixelSize: Theme.fontCaption
            font.weight: Font.DemiBold
        }
        Text {
            visible: app.connectionState === 2
            text: "—  " + app.serverName
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideRight
            Layout.maximumWidth: 300
        }
        Item { Layout.fillWidth: true }

        WinButton { icon: "winMin"; onClicked: frame.minimize() }
        WinButton { icon: bar.window.maximized ? "winRestore" : "winMax"; onClicked: frame.toggleMaximize() }
        WinButton { icon: "x"; danger: true; onClicked: bar.window.close() }
    }

    component WinButton: Rectangle {
        id: wb
        property string icon
        property bool danger: false
        signal clicked()
        Layout.preferredWidth: 46
        Layout.fillHeight: true
        color: wbMa.containsMouse ? (danger ? Theme.titleClose : Theme.bg3) : "transparent"
        Behavior on color { ColorAnimation { duration: 90 } }
        Icon {
            anchors.centerIn: parent
            name: wb.icon
            size: 15
            strokeWidth: 1.6
            color: wbMa.containsMouse && wb.danger ? Theme.textOnColor : Theme.textDim
        }
        MouseArea { id: wbMa; anchors.fill: parent; hoverEnabled: true; onClicked: wb.clicked() }
    }
}
