import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {

    focus: true
    id: picker
    signal picked(string emoji)
    width: 360
    height: 380
    padding: 8
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

    property int category: 0
    property var recent: []

    readonly property var categories: [
        { icon: "🕘", name: qsTr("Son kullanılanlar"), list: [] },
        { icon: "😀", name: qsTr("Yüzler"), list: ["😀","😃","😄","😁","😆","😅","🤣","😂","🙂","🙃","😉","😊","😇","🥰","😍","🤩","😘","😗","😚","😋","😛","😜","🤪","😝","🤑","🤗","🤭","🤫","🤔","🤐","🤨","😐","😑","😶","😏","😒","🙄","😬","😌","😔","😪","🤤","😴","😷","🤒","🤕","🤢","🤮","🥵","🥶","🥴","😵","🤯","🤠","🥳","😎","🤓","🧐","😕","😟","🙁","😮","😯","😲","😳","🥺","😦","😧","😨","😰","😥","😢","😭","😱","😖","😣","😞","😓","😩","😫","🥱","😤","😡","😠","🤬","😈","👿","💀","☠️","💩","🤡","👻","👽","🤖"] },
        { icon: "👍", name: qsTr("El ve insanlar"), list: ["👍","👎","👌","🤌","✌️","🤞","🤟","🤘","🤙","👈","👉","👆","👇","☝️","✋","🤚","🖐️","🖖","👋","👏","🙌","👐","🤲","🤝","🙏","✍️","💪","🦾","🫶","👀","👁️","🧠","👶","🧒","👦","👧","🧑","👨","👩","🧓","👴","👵","🙋","🙅","🙆","🤷","🤦","💁","🙇","🕺","💃","🏃","🚶","🧘"] },
        { icon: "❤️", name: qsTr("Kalpler ve semboller"), list: ["❤️","🧡","💛","💚","💙","💜","🖤","🤍","🤎","💔","❣️","💕","💞","💓","💗","💖","💘","💝","💯","💢","💥","💫","💦","💨","🕳️","💬","💭","💤","✅","❌","⭕","❗","❓","⚠️","🚫","🔞","♻️","✨","⭐","🌟","🔥","⚡","☀️","🌙","🌈","☁️","❄️","🎵","🎶","➕","➖","✔️","🔔","🔕","📢"] },
        { icon: "🐶", name: qsTr("Hayvanlar ve doğa"), list: ["🐶","🐱","🐭","🐹","🐰","🦊","🐻","🐼","🐨","🐯","🦁","🐮","🐷","🐸","🐵","🙈","🙉","🙊","🐔","🐧","🐦","🐤","🦆","🦅","🦉","🦇","🐺","🐗","🐴","🦄","🐝","🐛","🦋","🐌","🐞","🐢","🐍","🦎","🐙","🦑","🦀","🐠","🐟","🐬","🐳","🦈","🐊","🐘","🦒","🌵","🌲","🌴","🌱","🌿","🍀","🍁","🌸","🌹","🌻","🌼"] },
        { icon: "🍕", name: qsTr("Yiyecek ve içecek"), list: ["🍏","🍎","🍐","🍊","🍋","🍌","🍉","🍇","🍓","🍒","🍑","🥭","🍍","🥥","🥝","🍅","🥑","🌶️","🌽","🥕","🥔","🥐","🍞","🧀","🥚","🍳","🥓","🍗","🍖","🌭","🍔","🍟","🍕","🥪","🌮","🌯","🥗","🍝","🍜","🍲","🍣","🍤","🍩","🍪","🎂","🍰","🧁","🍫","🍬","🍭","🍿","☕","🍵","🥤","🍺","🍻","🥂","🍷","🧃","🧉"] },
        { icon: "⚽", name: qsTr("Etkinlik ve nesneler"), list: ["⚽","🏀","🏈","⚾","🎾","🏐","🏓","🎱","🥊","🏆","🥇","🥈","🥉","🎮","🕹️","🎲","♟️","🎯","🎳","🎸","🎹","🥁","🎤","🎧","🎬","📷","📸","📹","💻","🖥️","⌨️","🖱️","📱","☎️","🔋","🔌","💡","🔦","📚","📝","✏️","📌","📎","✂️","🔒","🔑","🔨","🛠️","⚙️","🧲","💣","🎁","🎉","🎊","🎈","🚀","✈️","🚗","🏍️","🏠"] }
    ]
    readonly property var current: category === 0 ? recent : categories[category].list

    onOpened: {
        const r = appSettings.value("ui/recentEmojis")
        recent = r ? r : []
        if (category === 0 && recent.length === 0) category = 1
    }

    function choose(e) {
        let r = recent.filter(x => x !== e)
        r.unshift(e)
        if (r.length > 32) r = r.slice(0, 32)
        recent = r
        appSettings.setValue("ui/recentEmojis", r)
        picked(e)
    }

    background: Rectangle { radius: 12; color: Theme.bg1; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 } }

    contentItem: ColumnLayout {
        spacing: 6
        Row {
            Layout.fillWidth: true
            spacing: 2
            Repeater {
                model: picker.categories
                delegate: Rectangle {
                    width: 40; height: 34; radius: 8
                    color: picker.category === index ? Theme.accentSoft : catMa.containsMouse ? Theme.bg3 : "transparent"
                    Text { anchors.centerIn: parent; text: modelData.icon; font.family: Theme.emojiFont; font.pixelSize: 18 }
                    MouseArea { id: catMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: picker.category = index }
                    ToolTip.visible: catMa.containsMouse
                    ToolTip.text: modelData.name
                    ToolTip.delay: Theme.tooltipDelay
                }
            }
        }
        Text {
            text: picker.categories[picker.category].name
            color: Theme.textMuted
            font.pixelSize: Theme.fontSmall
            font.weight: Font.Bold
            font.capitalization: Font.AllUppercase
            leftPadding: 4
        }
        GridView {
            id: grid
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            cellWidth: Math.floor(width / 8)
            cellHeight: 40
            model: picker.current
            ScrollBar.vertical: ThinScrollBar {}
            delegate: Rectangle {
                width: grid.cellWidth
                height: grid.cellHeight
                radius: 8
                color: eMa.containsMouse ? Theme.bg4 : "transparent"
                Text { anchors.centerIn: parent; text: modelData; font.family: Theme.emojiFont; font.pixelSize: 24 }
                MouseArea { id: eMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: picker.choose(modelData) }
            }
            Text {
                anchors.centerIn: parent
                visible: grid.count === 0
                text: qsTr("Henüz emoji kullanmadın")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
        }
    }
}
