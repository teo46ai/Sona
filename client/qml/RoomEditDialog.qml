import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

// Edit / create a room (same form): name (emoji allowed), name color, room icon (preset icon or emoji).
// Edit: the change goes to the server. Create: the room is born with the chosen settings in ONE operation. Both visible to everyone at once.
Popup {
    id: dlg
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(560, parent ? parent.width - 40 : 560)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property int channelId: 0
    property bool creating: false   // true: new room form
    property bool adminMode: false  // true: admin panel; saving returns through the saved signal instead of app (the server checks room permissions)
    signal saved(string name, string color, string icon)
    property string roomName
    property string roomColor   // "" = default
    property string roomIcon    // "", "preset:x", "emoji:x"
    property int iconTab: 0     // 0 preset icons, 1 emoji

    function create() {
        creating = true
        channelId = 0
        roomName = ""
        roomColor = ""
        roomIcon = ""
        iconTab = 0
        nameField.text = ""
        open()
        nameField.field.forceActiveFocus()
    }
    function edit(id, name, color, icon) {
        creating = false
        channelId = id
        roomName = name
        roomColor = color || ""
        roomIcon = icon || ""
        iconTab = roomIcon.indexOf("emoji:") === 0 ? 1 : 0
        nameField.text = name
        open()
        nameField.field.forceActiveFocus()
        nameField.field.selectAll()
    }
    function save() {
        const n = nameField.text.trim()
        if (n === "") return
        if (adminMode) saved(n, roomColor, roomIcon)
        else if (creating) app.createChannel(n, roomColor, roomIcon)
        else app.updateChannel(channelId, n, roomColor, roomIcon)
        close()
    }

    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: 16; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 } }

    contentItem: ColumnLayout {
        spacing: 0

        // ---- title + live preview
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: 22
            Layout.bottomMargin: 14
            spacing: 14
            RowLayout {
                Layout.fillWidth: true
                Text { text: dlg.creating ? qsTr("Oda oluştur") : qsTr("Odayı düzenle"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
                IconButton { icon: "x"; tooltip: qsTr("Kapat"); onClicked: dlg.close() }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 44
                radius: 10
                color: Theme.bg1
                border.width: 1
                border.color: Theme.border
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 10
                    RoomIcon {
                        icon: dlg.roomIcon
                        size: 18
                        color: dlg.roomColor !== "" ? Theme.readable(dlg.roomColor, Theme.bg1) : Theme.textMuted
                    }
                    Text {
                        Layout.fillWidth: true
                        text: nameField.text.trim() !== "" ? nameField.text : qsTr("oda adı")
                        color: dlg.roomColor !== "" ? Theme.readable(dlg.roomColor, Theme.bg1) : Theme.text
                        font.pixelSize: Theme.fontTitle
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text { text: qsTr("önizleme"); color: Theme.textMuted; font.pixelSize: Theme.fontSmall }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

        ScrollView {
            id: body
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(bodyCol.implicitHeight + 36, (dlg.parent ? dlg.parent.height : 800) - 220)
            contentWidth: availableWidth
            clip: true
            ScrollBar.vertical: ThinScrollBar { parent: body; x: body.width - width - 4; y: 4; height: body.height - 8 }

            ColumnLayout {
                id: bodyCol
                x: 22
                y: 18
                width: body.availableWidth - 44
                spacing: 18

                // ---- ad + emoji ekle
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    TextInputField {
                        id: nameField
                        Layout.fillWidth: true
                        label: qsTr("Oda adı")
                        placeholder: qsTr("örn. oyun-gecesi")
                        field.maximumLength: 40
                        onAccepted: dlg.save()
                    }
                    IconButton {
                        Layout.alignment: Qt.AlignBottom
                        Layout.bottomMargin: 6
                        icon: "smile"
                        tooltip: qsTr("Ada emoji ekle")
                        onClicked: nameEmoji.open()
                        EmojiPicker {
                            id: nameEmoji
                            y: -height - 6
                            x: -width + 34
                            onPicked: (e) => {
                                const f = nameField.field
                                const pos = f.cursorPosition
                                f.insert(pos, e)
                                f.cursorPosition = pos + e.length
                                f.forceActiveFocus()
                                close()
                            }
                        }
                    }
                }

                // ---- ad rengi
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    SectionLabel { text: qsTr("Ad rengi") }
                    Flow {
                        Layout.fillWidth: true
                        spacing: 8
                        Swatch {
                            swatchColor: Theme.text
                            selected: dlg.roomColor === ""
                            tip: qsTr("Varsayılan")
                            isDefault: true
                            onPicked: dlg.roomColor = ""
                        }
                        Repeater {
                            model: Theme.roomColors
                            delegate: Swatch {
                                required property string modelData
                                swatchColor: modelData
                                selected: dlg.roomColor.toLowerCase() === modelData.toLowerCase()
                                onPicked: dlg.roomColor = modelData
                            }
                        }
                        Swatch {
                            readonly property bool custom: dlg.roomColor !== "" && Theme.roomColors.map(c => c.toLowerCase()).indexOf(dlg.roomColor.toLowerCase()) < 0
                            swatchColor: custom ? dlg.roomColor : Theme.bg3
                            selected: custom
                            tip: qsTr("Özel renk…")
                            plus: !custom
                            onPicked: {
                                colorDlg.selectedColor = dlg.roomColor !== "" ? dlg.roomColor : Theme.accent
                                colorDlg.open()
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Renk her temada okunur kalacak şekilde otomatik koyulaştırılır/açılır.")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSmall
                        wrapMode: Text.WordWrap
                    }
                }

                // ---- simge
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    RowLayout {
                        Layout.fillWidth: true
                        SectionLabel { text: qsTr("Oda simgesi"); Layout.fillWidth: true }
                        Rectangle {
                            implicitWidth: tabRow.implicitWidth + 6
                            implicitHeight: 30
                            radius: 8
                            color: Theme.bg0
                            border.width: 1
                            border.color: Theme.border
                            Row {
                                id: tabRow
                                anchors.centerIn: parent
                                spacing: 2
                                Repeater {
                                    model: [qsTr("Simgeler"), qsTr("Emoji")]
                                    delegate: Rectangle {
                                        width: tabTxt.implicitWidth + 22
                                        height: 24
                                        radius: 6
                                        color: dlg.iconTab === index ? Theme.accent : tabMa.containsMouse ? Theme.bg3 : "transparent"
                                        Text {
                                            id: tabTxt
                                            anchors.centerIn: parent
                                            text: modelData
                                            color: dlg.iconTab === index ? Theme.textOnColor : Theme.textDim
                                            font.pixelSize: Theme.fontCaption
                                            font.weight: Font.DemiBold
                                        }
                                        MouseArea { id: tabMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: dlg.iconTab = index }
                                    }
                                }
                            }
                        }
                    }

                    // preset icons
                    Flow {
                        visible: dlg.iconTab === 0
                        Layout.fillWidth: true
                        spacing: 6
                        Repeater {
                            model: Theme.roomIcons
                            delegate: IconCell {
                                required property string modelData
                                readonly property string desc: modelData === "hash" ? "" : "preset:" + modelData
                                selected: dlg.roomIcon === desc
                                onPicked: dlg.roomIcon = desc
                                Icon {
                                    anchors.centerIn: parent
                                    name: modelData
                                    size: 19
                                    color: parent.selected ? Theme.accentText : parent.hovered ? Theme.text : Theme.textDim
                                }
                            }
                        }
                    }

                    // emoji simgeler
                    Flow {
                        visible: dlg.iconTab === 1
                        Layout.fillWidth: true
                        spacing: 6
                        Repeater {
                            model: ["🎮", "🎧", "🎵", "🎤", "🎬", "📺", "📚", "💻", "🧠", "☕", "🍕", "🍻", "⚽", "🏀", "🏆", "🎯",
                                    "🚀", "🔥", "⚡", "⭐", "🌙", "☀️", "🌈", "❄️", "💬", "📢", "🔔", "🔒", "🛠️", "💼", "🎨", "📷",
                                    "🐱", "🐶", "🦊", "🐼", "👾", "🤖", "👻", "💎", "❤️", "💜", "💚", "💙", "🏠", "🌍", "🎉", "😎"]
                            delegate: IconCell {
                                required property string modelData
                                selected: dlg.roomIcon === "emoji:" + modelData
                                onPicked: dlg.roomIcon = "emoji:" + modelData
                                Text {
                                    anchors.centerIn: parent
                                    text: modelData
                                    font.family: Theme.emojiFont
                                    font.pixelSize: Theme.fontHeading
                                }
                            }
                        }
                        IconCell {
                            onPicked: iconEmoji.open()
                            Icon { anchors.centerIn: parent; name: "plus"; size: 17; color: Theme.textDim }
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Başka bir emoji seç")
                            EmojiPicker {
                                id: iconEmoji
                                y: -height - 6
                                onPicked: (e) => { dlg.roomIcon = "emoji:" + e; close() }
                            }
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 16
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            spacing: 10
            PrimaryButton {
                variant: "ghost"
                text: qsTr("Sıfırla")
                onClicked: { dlg.roomColor = ""; dlg.roomIcon = "" }
            }
            Item { Layout.fillWidth: true }
            PrimaryButton { variant: "ghost"; text: qsTr("İptal"); onClicked: dlg.close() }
            PrimaryButton {
                text: dlg.creating ? qsTr("Oluştur") : qsTr("Kaydet")
                enabled: nameField.text.trim() !== ""
                onClicked: dlg.save()
            }
        }
    }

    ColorDialog {
        id: colorDlg
        title: qsTr("Oda adı rengi")
        onAccepted: {
            const c = selectedColor
            dlg.roomColor = "#" + [c.r, c.g, c.b].map(v => ("0" + Math.round(v * 255).toString(16)).slice(-2)).join("")
        }
    }

    component SectionLabel: Text {
        color: Theme.textDim
        font.pixelSize: Theme.fontSmall
        font.weight: Font.Bold
        font.letterSpacing: 0.6
        font.capitalization: Font.AllUppercase
    }

    component Swatch: Rectangle {
        id: sw
        property color swatchColor
        property bool selected: false
        property bool isDefault: false
        property bool plus: false
        property string tip
        signal picked()
        width: 30; height: 30; radius: 15
        color: sw.isDefault || sw.plus ? Theme.bg3 : sw.swatchColor
        border.width: sw.isDefault || sw.plus ? 1 : 0
        border.color: Theme.borderStrong
        Text {
            visible: sw.isDefault
            anchors.centerIn: parent
            text: "A"
            color: Theme.text
            font.pixelSize: Theme.fontBody
            font.weight: Font.Bold
        }
        Icon { visible: sw.plus; anchors.centerIn: parent; name: "plus"; size: 14; color: Theme.textDim }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: width / 2
            color: "transparent"
            border.width: sw.selected ? 2 : swMa.containsMouse ? 1 : 0
            border.color: sw.selected ? Theme.accent : Theme.borderStrong
        }
        MouseArea { id: swMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: sw.picked() }
        ToolTip.visible: swMa.containsMouse && sw.tip !== ""
        ToolTip.delay: Theme.tooltipDelay
        ToolTip.text: sw.tip
    }

    component IconCell: Rectangle {
        id: ic
        property bool selected: false
        readonly property bool hovered: icMa.containsMouse
        signal picked()
        width: 40; height: 40; radius: 9
        color: ic.selected ? Theme.accentSoft : icMa.containsMouse ? Theme.bg3 : Theme.bg1
        border.width: 1
        border.color: ic.selected ? Theme.accent : Theme.border
        MouseArea { id: icMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: ic.picked() }
    }
}
