import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    property string title
    property alias model: combo.model
    property alias currentIndex: combo.currentIndex
    property alias currentText: combo.currentText
    property alias combo: combo
    signal activated(int index)

    spacing: 6

    Text {
        visible: root.title !== ""
        text: root.title
        color: Theme.textDim
        font.pixelSize: Theme.fontSmall
        font.weight: Font.Bold
        font.letterSpacing: 0.6
        font.capitalization: Font.AllUppercase
    }

    ComboBox {
        id: combo
        Layout.fillWidth: true
        onActivated: (i) => root.activated(i)
        implicitHeight: 42
        font.pixelSize: Theme.fontBodyLg

        background: Rectangle {
            radius: 8
            color: Theme.bg0
            border.width: 1
            border.color: combo.popup.visible ? Theme.accent : combo.hovered ? Theme.borderStrong : Theme.border
        }
        contentItem: Text {
            leftPadding: 14
            rightPadding: 36
            text: combo.displayText
            color: Theme.text
            font: combo.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        indicator: Icon {
            x: combo.width - width - 12
            y: (combo.height - height) / 2
            name: "chevronDown"
            size: 16
            color: Theme.textDim
            rotation: combo.popup.visible ? 180 : 0
            Behavior on rotation { NumberAnimation { duration: Theme.animFast } }
        }
        delegate: ItemDelegate {
            id: dlg
            width: combo.width - 8
            x: 4
            height: 36
            highlighted: combo.highlightedIndex === index
            contentItem: Text {
                text: modelData
                color: combo.currentIndex === index ? Theme.accentText : Theme.text
                font.pixelSize: Theme.fontBodyLg
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: 6
                color: dlg.highlighted ? Theme.bg4 : "transparent"
            }
        }
        popup: Popup {
            y: combo.height + 4
            width: combo.width
            implicitHeight: Math.min(contentItem.implicitHeight + 8, 320)
            padding: 4
            contentItem: ListView {
                clip: true
                implicitHeight: contentHeight
                model: combo.popup.visible ? combo.delegateModel : null
                currentIndex: combo.highlightedIndex
                ScrollBar.vertical: ThinScrollBar {}
            }
            background: Rectangle {
                radius: 8
                color: Theme.bg2
                border.width: 1
                border.color: Theme.borderStrong
            }
            enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 } }
        }
    }
}
