import QtQuick

// Soft fade on the top/bottom edges of a scrollable area: content does not look like it hits the edge.
// Use: FadeEdges { anchors.fill: list; target: list; color: Theme.bg2 }
Item {
    id: fe
    property Flickable target
    property color color: Theme.bg2
    property int size: 26
    property bool fadeTop: true
    property bool fadeBottom: true
    z: 20
    enabled: false   // do not block mouse events

    Rectangle {
        visible: fe.fadeTop
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: fe.size
        opacity: fe.target && !fe.target.atYBeginning ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 160 } }
        gradient: Gradient {
            GradientStop { position: 0.0; color: fe.color }
            GradientStop { position: 1.0; color: Qt.rgba(fe.color.r, fe.color.g, fe.color.b, 0) }
        }
    }
    Rectangle {
        visible: fe.fadeBottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: fe.size
        opacity: fe.target && !fe.target.atYEnd ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 160 } }
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(fe.color.r, fe.color.g, fe.color.b, 0) }
            GradientStop { position: 1.0; color: fe.color }
        }
    }
}
