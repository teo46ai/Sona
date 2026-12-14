import QtQuick
import QtQuick.Controls

// @ autocomplete list. Single instance in ChatView, created with a Loader only while typing "@".
// The candidate list is read once on opening (people in app.switcherItems); filtering only over this array.
Popup {
    id: pop
    property string query
    property var all: []
    property var items: []
    property int current: 0
    signal picked(string name)

    function load() {
        const src = app.switcherItems()
        let out = []
        for (let i = 0; i < src.length; ++i)
            if (src[i].kind === "user" && src[i].name !== app.myName) out.push(src[i])
        // online first
        out.sort((a, b) => (b.online === true) - (a.online === true) || a.name.localeCompare(b.name))
        all = out
    }
    function filter() {
        const q = typography.fold(query)
        let out = []
        for (let i = 0; i < all.length && out.length < 8; ++i)
            if (q === "" || typography.fold(all[i].name).indexOf(q) === 0) out.push(all[i])
        for (let i = 0; i < all.length && out.length < 8 && q !== ""; ++i)
            if (typography.fold(all[i].name).indexOf(q) > 0) out.push(all[i])
        items = out
        current = 0
    }
    function move(d) { if (items.length) current = (current + d + items.length) % items.length }
    function accept() { if (items.length) picked(items[current].name) }
    onQueryChanged: filter()

    width: 260
    height: Math.min(list.contentHeight, 8 * 34) + 12
    padding: 6
    closePolicy: Popup.CloseOnEscape
    focus: false   // focus stays in the input field; ChatView forwards the keys
    background: Rectangle { radius: Theme.radiusMd; color: Theme.popupBg; border.width: 1; border.color: Theme.borderStrong }

    contentItem: ListView {
        id: list
        clip: true
        model: pop.items
        currentIndex: pop.current
        delegate: Rectangle {
            required property var modelData
            required property int index
            width: ListView.view.width
            height: 34
            radius: Theme.radius
            color: index === pop.current ? Theme.accentSoft : ma.containsMouse ? Theme.hoverTint : "transparent"
            Row {
                anchors.verticalCenter: parent.verticalCenter
                x: Theme.sp2
                spacing: Theme.sp2
                Avatar { name: modelData.name; desc: modelData.avatar || ""; size: 22; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: modelData.name
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    visible: modelData.online !== true
                    text: qsTr("çevrimdışı")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSmall
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            MouseArea {
                id: ma
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: pop.picked(modelData.name)
            }
        }
    }
}
