import QtQuick

// Short notices at the bottom center of the screen
Column {
    id: root
    spacing: 8
    width: 420

    function show(message, isError) {
        toasts.append({ "msg": message, "err": isError, "born": Date.now() })
        if (toasts.count > 4) toasts.remove(0)
    }

    ListModel { id: toasts }

    Timer {
        interval: 500
        running: toasts.count > 0
        repeat: true
        onTriggered: {
            const now = Date.now()
            for (let i = toasts.count - 1; i >= 0; --i)
                if (now - toasts.get(i).born > 4500) toasts.remove(i)
        }
    }

    Repeater {
        model: toasts
        delegate: Rectangle {
            width: root.width
            height: label.implicitHeight + 24
            radius: 10
            color: Theme.bg3
            border.width: 1
            border.color: model.err ? Theme.dangerBorder : Theme.borderStrong
            opacity: 0
            Component.onCompleted: opacity = 1
            Behavior on opacity { NumberAnimation { duration: 180 } }

            Rectangle {
                width: 4
                height: parent.height - 16
                radius: 2
                anchors.left: parent.left
                anchors.leftMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                color: model.err ? Theme.danger : Theme.accent
            }
            Icon {
                id: ico
                anchors.left: parent.left
                anchors.leftMargin: 22
                anchors.verticalCenter: parent.verticalCenter
                name: model.err ? "alert" : "info"
                size: 18
                color: model.err ? Theme.danger : Theme.accentText
            }
            Text {
                id: label
                anchors.left: ico.right
                anchors.leftMargin: 10
                anchors.right: parent.right
                anchors.rightMargin: 14
                anchors.verticalCenter: parent.verticalCenter
                text: model.msg
                color: Theme.text
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontBody
            }
            MouseArea {
                anchors.fill: parent
                onClicked: toasts.remove(index)
            }
        }
    }
}
