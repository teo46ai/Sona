import QtQuick
import QtQuick.Window

// Avatar: uploaded picture > emoji preset > initial
Item {
    id: root
    property string name
    property string desc: ""          // "" | "preset:N" | "img:<rev>"
    property real size: 32
    property bool speaking: false
    property bool showRing: true
    property string imageKey: name     // whose picture it is (server icon: "#sunucu")
    property bool square: false        // rounded square (server icons)
    readonly property real shapeRadius: square ? size * 0.28 : size / 2

    implicitWidth: size
    implicitHeight: size

    readonly property int preset: Theme.presetIndex(desc)
    readonly property string imgUrl: desc.indexOf("img:") === 0 && typeof app !== "undefined"
                                     ? app.profileUrl(imageKey, 0, desc, app.imagesRevision) : ""
    readonly property color baseColor: preset >= 0 ? Theme.bannerPresets[preset % Theme.bannerPresets.length][0]
                                                   : Theme.avatarColor(name)

    // Speaking ring
    Rectangle {
        anchors.centerIn: parent
        width: root.size + Math.max(6, root.size * 0.12)
        height: width
        radius: width / 2
        color: "transparent"
        border.width: Math.max(2, root.size * 0.05)
        border.color: Theme.speaking
        opacity: root.speaking && root.showRing ? 1 : 0
        scale: root.speaking ? 1 : 0.9
        Behavior on opacity { NumberAnimation { duration: 120 } }
        Behavior on scale { NumberAnimation { duration: 160; easing.type: Easing.OutBack } }
    }

    Rectangle {
        anchors.fill: parent
        radius: root.shapeRadius
        visible: root.imgUrl === "" || img.status !== Image.Ready
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.lighter(root.baseColor, 1.2) }
            GradientStop { position: 1; color: Qt.darker(root.baseColor, 1.1) }
        }
        Text {
            anchors.centerIn: parent
            text: root.preset >= 0 ? Theme.avatarEmojis[root.preset % Theme.avatarEmojis.length]
                                   : (root.name.length ? typography.initial(root.name) : "?")
            font.family: root.preset >= 0 ? Theme.emojiFont : ""
            color: Theme.textOnColor
            font.pixelSize: Math.round(root.size * (root.preset >= 0 ? 0.56 : 0.44))
            font.weight: Font.DemiBold
        }
    }

    Image {
        id: img
        anchors.fill: parent
        visible: root.imgUrl !== "" && status === Image.Ready
        source: root.square ? root.imgUrl.replace("image://profile/0/", "image://profile/2/") : root.imgUrl
        sourceSize.width: Math.ceil(root.size * Screen.devicePixelRatio)
        sourceSize.height: Math.ceil(root.size * Screen.devicePixelRatio)
        smooth: true
    }
}
