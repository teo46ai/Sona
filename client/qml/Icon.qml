import QtQuick
import QtQuick.Window

// Vector icon: drawn once from SVG on the C++ side and cached.
// (The per icon MSAA layer of the old version made window dragging stutter.)
Item {
    id: root
    property string name
    property color color: Theme.text
    property real size: 20
    property real strokeWidth: 2

    implicitWidth: size
    implicitHeight: size

    Image {
        anchors.fill: parent
        source: root.name !== "" ? "image://icon/" + root.name + "/" + root.color.toString().substring(1) + "/" + root.strokeWidth : ""
        sourceSize.width: Math.ceil(root.size * Screen.devicePixelRatio)
        sourceSize.height: Math.ceil(root.size * Screen.devicePixelRatio)
        smooth: true
        cache: true
        asynchronous: false
    }
}
