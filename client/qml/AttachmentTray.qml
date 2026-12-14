import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Above the message box: attachments waiting to be sent (pasted screenshots, chosen files)
Item {
    id: tray
    property ListModel model
    signal removeRequested(int index)
    implicitHeight: model && model.count > 0 ? 132 : 0
    visible: implicitHeight > 0
    clip: true

    ListView {
        id: lv
        anchors.fill: parent
        anchors.topMargin: 12
        anchors.bottomMargin: 8
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        orientation: ListView.Horizontal
        spacing: 10
        model: tray.model
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.horizontal: ThinScrollBar {}

        add: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140 } }

        delegate: Rectangle {
            id: att
            width: 112
            height: lv.height
            radius: 10
            color: Theme.bg2
            border.width: 1
            border.color: attHover.hovered ? Theme.borderStrong : Theme.border
            HoverHandler { id: attHover }

            Item {
                id: preview
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                height: parent.height - 34
                Rectangle { anchors.fill: parent; radius: 7; color: Theme.bg0; visible: model.isImage }
                Image {
                    anchors.fill: parent
                    visible: model.isImage
                    source: model.isImage ? model.url : ""
                    sourceSize.width: 220
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                    smooth: true
                    clip: true
                }
                FileIcon {
                    visible: !model.isImage
                    anchors.centerIn: parent
                    fileName: model.name
                    width: 38
                    height: 46
                }
            }
            Column {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 7
                anchors.bottomMargin: 5
                Text {
                    width: parent.width
                    text: model.name
                    color: Theme.text
                    font.pixelSize: Theme.fontSmall
                    font.weight: Font.DemiBold
                    elide: Text.ElideMiddle
                }
                Text {
                    width: parent.width
                    text: app.transfers.formatSize(model.size)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontTiny
                }
            }
            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 3
                width: 24
                height: 24
                radius: 12
                color: rmMa.containsMouse ? Theme.danger : Qt.rgba(0, 0, 0, 0.7)
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.14)
                Icon { anchors.centerIn: parent; name: "x"; size: 12; strokeWidth: 2.6; color: Theme.textOnColor }
                MouseArea { id: rmMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: tray.removeRequested(index) }
                ToolTip.visible: rmMa.containsMouse
                ToolTip.text: qsTr("Kaldır")
                ToolTip.delay: Theme.tooltipDelay
            }
        }
    }
}
