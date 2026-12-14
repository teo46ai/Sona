import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Common table of the admin panel: column definition [{key, title, w, fmt}], row selection, right click / double click.
// Virtual list (ListView): only visible rows are created; large lists are paged by the pages.
Item {
    id: t
    property var rows: []
    property var columns: []
    property int current: -1
    property string emptyText: qsTr("Kayıt yok")
    readonly property var currentRow: current >= 0 && current < rows.length ? rows[current] : null
    signal activated(var row)
    signal context(var row)

    readonly property real totalW: { let s = 0; for (const c of columns) s += (c.w || 1); return Math.max(1, s) }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 30
            color: Theme.bg1
            radius: 6
            Row {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                Repeater {
                    model: t.columns
                    delegate: Text {
                        width: (t.width - 20) * (modelData.w || 1) / t.totalW
                        height: parent.height
                        verticalAlignment: Text.AlignVCenter
                        text: modelData.title
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSmall
                        font.weight: Font.Bold
                        elide: Text.ElideRight
                    }
                }
            }
        }
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: t.rows
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ThinScrollBar {}
            delegate: Rectangle {
                id: rowItem
                required property var modelData
                required property int index
                width: list.width
                height: 34
                color: t.current === index ? Theme.accentSoft : rowMa.containsMouse ? Theme.bg3 : index % 2 ? "transparent" : Theme.bg2
                Row {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    Repeater {
                        model: t.columns
                        delegate: Text {
                            required property var modelData
                            width: (t.width - 20) * (modelData.w || 1) / t.totalW
                            height: parent.height
                            verticalAlignment: Text.AlignVCenter
                            text: modelData.fmt ? modelData.fmt(rowItem.modelData[modelData.key], rowItem.modelData) : (rowItem.modelData[modelData.key] || "")
                            textFormat: Text.PlainText   // text from the server is never interpreted as formatting
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            elide: Text.ElideRight
                        }
                    }
                }
                MouseArea {
                    id: rowMa
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onClicked: (m) => { t.current = index; if (m.button === Qt.RightButton) t.context(rowItem.modelData) }
                    onDoubleClicked: t.activated(rowItem.modelData)
                }
            }
            Text {
                visible: t.rows.length === 0
                anchors.centerIn: parent
                text: t.emptyText
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
            }
        }
    }
}
