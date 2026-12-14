import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    property string title
    property string valueText: Math.round(slider.value) + suffix
    property string suffix: ""
    property alias from: slider.from
    property alias to: slider.to
    property alias value: slider.value
    property alias stepSize: slider.stepSize
    property alias slider: slider
    signal moved(real value)

    spacing: 4

    RowLayout {
        Layout.fillWidth: true
        visible: root.title !== ""
        Text {
            text: root.title
            color: Theme.text
            font.pixelSize: Theme.fontBodyLg
            font.weight: Font.Medium
            Layout.fillWidth: true
        }
        Text {
            text: root.valueText
            color: Theme.accentText
            font.pixelSize: Theme.fontBody
            font.weight: Font.DemiBold
        }
    }

    Slider {
        id: slider
        Layout.fillWidth: true
        onMoved: root.moved(value)

        background: Rectangle {
            x: slider.leftPadding
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: slider.availableWidth
            height: 6
            radius: 3
            color: Theme.bg4
            Rectangle {
                width: slider.visualPosition * parent.width
                height: parent.height
                radius: 3
                color: Theme.accent
            }
        }
        handle: Rectangle {
            x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: 18
            height: 18
            radius: 9
            color: Theme.textOnColor
            // so the white handle is not lost on white in a light theme: thin edge
            border.width: slider.pressed ? 4 : Theme.isLight ? 1 : 0
            border.color: slider.pressed ? Theme.accent : Theme.borderStrong
            scale: slider.pressed || slider.hovered ? 1.1 : 1
            Behavior on scale { NumberAnimation { duration: 100 } }
            Behavior on border.width { NumberAnimation { duration: 100 } }
        }
    }
}
