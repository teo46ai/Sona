import QtQuick
import QtQuick.Controls

// Context menu with the same look across the application
Menu {
    id: menu
    padding: 6
    margins: 8
    implicitWidth: 230
    focus: true
    delegate: AppMenuItem {}
    background: Rectangle {
        implicitWidth: 230
        radius: 10
        color: Theme.popupBg
        border.width: 1
        border.color: Theme.borderStrong
    }
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 }
            NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: 130; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }
}
