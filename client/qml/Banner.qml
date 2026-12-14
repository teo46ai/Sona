import QtQuick
import QtQuick.Window

// Profile banner: uploaded picture > color gradient preset > gradient derived from the name
Item {
    id: root
    property string name
    property string desc: ""
    property real radius: 14
    property bool dim: true           // darken the lower part so the text on it is readable

    readonly property int preset: Theme.presetIndex(desc)
    readonly property string imgUrl: desc.indexOf("img:") === 0 && typeof app !== "undefined"
                                     ? app.profileUrl(name, 1, desc, app.imagesRevision) : ""
    readonly property var colors: preset >= 0 ? Theme.bannerPresets[preset % Theme.bannerPresets.length]
                                              : [Qt.darker(Theme.avatarColor(name), 1.6), Theme.mediaTileBorder]

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        visible: root.imgUrl === "" || img.status !== Image.Ready
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: root.colors[0] }
            GradientStop { position: 1; color: root.colors[1] }
        }
    }

    Image {
        id: img
        anchors.fill: parent
        visible: root.imgUrl !== "" && status === Image.Ready
        source: root.imgUrl
        // the provider crops to exactly this size and rounds the corners
        sourceSize.width: Math.max(16, Math.ceil(root.width * Screen.devicePixelRatio))
        sourceSize.height: Math.max(16, Math.ceil(root.height * Screen.devicePixelRatio))
        smooth: true
        asynchronous: true
    }

    Rectangle {
        visible: root.dim
        anchors.fill: parent
        radius: root.radius
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.05) }
            GradientStop { position: 0.55; color: Qt.rgba(0, 0, 0, 0.25) }
            GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.7) }
        }
    }
}
