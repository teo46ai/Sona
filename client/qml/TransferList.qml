import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Above the message box: ongoing / paused / failed uploads and downloads
Column {
    id: root
    spacing: 6

    Repeater {
        model: app.transfers
        delegate: Rectangle {
            readonly property bool show: !model.preview && model.state !== 3
            visible: show
            width: root.width
            height: show ? 54 : 0
            radius: 10
            color: Theme.bg1
            border.width: 1
            border.color: model.state === 4 ? Theme.dangerBorder : Theme.border

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 6
                spacing: 10
                Icon {
                    name: model.isUpload ? "upload" : "download"
                    size: 18
                    color: model.state === 4 ? Theme.danger : model.state === 2 ? Theme.warning : Theme.accentText
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 5
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            Layout.fillWidth: true
                            text: model.name
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            font.weight: Font.DemiBold
                            elide: Text.ElideMiddle
                        }
                        Text {
                            color: model.state === 4 ? Theme.danger : Theme.textMuted
                            font.pixelSize: Theme.fontSmall
                            text: model.state === 4 ? model.error
                                 : model.state === 2 ? qsTr("Duraklatıldı · %1 / %2").arg(app.transfers.formatSize(model.doneBytes)).arg(app.transfers.formatSize(model.size))
                                 : model.state === 0 ? qsTr("Sırada")
                                 : qsTr("%1 / %2 · %3/sn").arg(app.transfers.formatSize(model.doneBytes))
                                                         .arg(app.transfers.formatSize(model.size))
                                                         .arg(app.transfers.formatSize(model.speed))
                            elide: Text.ElideRight
                            Layout.maximumWidth: 260
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 4
                        radius: 2
                        color: Theme.bg4
                        Rectangle {
                            width: parent.width * model.progress
                            height: parent.height
                            radius: 2
                            color: model.state === 4 ? Theme.danger : model.state === 2 ? Theme.warning : Theme.accent
                            Behavior on width { NumberAnimation { duration: 250 } }
                        }
                    }
                }
                IconButton {
                    visible: model.state === 1 || model.state === 0
                    icon: "pause"
                    iconSize: 16
                    tooltip: qsTr("Duraklat")
                    onClicked: app.transfers.pause(model.transferId)
                }
                IconButton {
                    visible: model.state === 2 || model.state === 4
                    icon: "play"
                    iconSize: 16
                    tooltip: qsTr("Devam et")
                    onClicked: app.transfers.resume(model.transferId)
                }
                IconButton {
                    icon: "x"
                    iconSize: 16
                    tooltip: qsTr("İptal et")
                    onClicked: app.transfers.cancel(model.transferId)
                }
            }
        }
    }
}
