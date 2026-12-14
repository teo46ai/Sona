import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

// Notification sound picker: search, filter by group, browse by listening.
//  - Click: select and play · Double click / Enter: apply · ↑↓: each sound plays while browsing · Space: replay
//  - "Add your own sound": WAV / MP3 / FLAC
Popup {
    id: picker
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(620, parent ? parent.width - 40 : 620)
    height: Math.min(640, parent ? parent.height - 60 : 640)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property string slot: "message"
    property string slotTitle
    property string selectedId
    property string defaultId
    property string playingId
    property int group: -1          // -1 all
    property bool autoPreview: true // play while browsing with ↑↓

    function openFor(slotName, title) {
        slot = slotName
        slotTitle = title
        defaultId = app.defaultSoundForSlot(slotName)
        selectedId = app.soundForSlot(slotName)
        group = -1
        search.text = ""
        rebuild()
        open()
        search.forceActiveFocus()
        selectIndexOf(selectedId, false)
    }
    function rebuild() {
        const q = search.text.trim().toLocaleLowerCase()
        const all = (app.soundsRevision, app.soundList())
        soundModel.clear()
        for (const s of all) {
            if (group >= 0 && s.group !== group) continue
            if (q !== "" && s.title.toLocaleLowerCase().indexOf(q) < 0 && s.groupName.toLocaleLowerCase().indexOf(q) < 0) continue
            soundModel.append({ sid: s.id, title: s.title, grp: s.group, groupName: s.groupName, custom: s.custom })
        }
    }
    function selectIndexOf(id, play) {
        for (let i = 0; i < soundModel.count; ++i) {
            if (soundModel.get(i).sid === id) {
                autoPreview = play
                list.currentIndex = i
                autoPreview = true
                list.positionViewAtIndex(i, ListView.Center)
                return
            }
        }
    }
    function play(id) {
        const ms = app.playSound(id)
        playingId = ms > 0 ? id : ""
        playTimer.interval = Math.max(300, ms)
        playTimer.restart()
    }
    function choose(i, andPlay) {
        if (i < 0 || i >= soundModel.count) return
        list.currentIndex = i
        selectedId = soundModel.get(i).sid
        if (andPlay) play(selectedId)
    }
    function apply() {
        if (selectedId !== "") app.setSoundForSlot(slot, selectedId)
        close()
    }

    onClosed: { app.stopSoundPreview(); playingId = "" }

    Timer { id: playTimer; onTriggered: picker.playingId = "" }
    ListModel { id: soundModel }
    Connections {
        target: app
        function onSoundsChanged() { if (picker.visible) { picker.rebuild(); picker.selectIndexOf(picker.selectedId, false) } }
    }

    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: 16; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 } }

    contentItem: ColumnLayout {
        spacing: 0

        // ---- title + search + groups
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: 20
            Layout.bottomMargin: 12
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text { text: qsTr("%1 sesi").arg(picker.slotTitle); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
                    Text {
                        text: qsTr("↑ ↓ ile gezerken her ses çalar · Enter seçer · Boşluk yeniden çalar")
                        color: Theme.textMuted; font.pixelSize: Theme.fontCaption
                    }
                }
                IconButton { icon: "x"; tooltip: qsTr("Kapat"); onClicked: picker.close() }
            }
            TextField {
                id: search
                Layout.fillWidth: true
                placeholderText: qsTr("Ses ara…")
                placeholderTextColor: Theme.textMuted
                color: Theme.text
                font.pixelSize: Theme.fontBodyLg
                leftPadding: 38
                topPadding: 9
                bottomPadding: 9
                selectByMouse: true
                background: Rectangle {
                    radius: 8
                    color: Theme.bg0
                    border.width: 1
                    border.color: search.activeFocus ? Theme.accent : Theme.border
                }
                Icon { anchors.left: parent.left; anchors.leftMargin: 12; anchors.verticalCenter: parent.verticalCenter; name: "search"; size: 16; color: Theme.textMuted }
                onTextChanged: { picker.rebuild(); picker.selectIndexOf(picker.selectedId, false) }
                Keys.onPressed: (e) => {
                    if (e.key === Qt.Key_Down) { picker.choose(Math.min(list.currentIndex + 1, soundModel.count - 1), true); list.positionViewAtIndex(list.currentIndex, ListView.Contain); e.accepted = true }
                    else if (e.key === Qt.Key_Up) { picker.choose(Math.max(list.currentIndex - 1, 0), true); list.positionViewAtIndex(list.currentIndex, ListView.Contain); e.accepted = true }
                    else if (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) { picker.apply(); e.accepted = true }
                    else if (e.key === Qt.Key_Space && search.text === "") { if (picker.selectedId !== "") picker.play(picker.selectedId); e.accepted = true }
                }
            }
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: {
                        app.soundsRevision
                        const groups = [{ g: -1, t: qsTr("Tümü") }]
                        const seen = {}
                        for (const s of app.soundList()) {
                            if (seen[s.group]) continue
                            seen[s.group] = true
                            groups.push({ g: s.group, t: s.groupName })
                        }
                        return groups
                    }
                    delegate: Rectangle {
                        required property var modelData
                        readonly property bool on: picker.group === modelData.g
                        implicitWidth: chipTxt.implicitWidth + 22
                        implicitHeight: 28
                        radius: 14
                        color: on ? Theme.accent : chipMa.containsMouse ? Theme.bg4 : Theme.bg3
                        border.width: on ? 0 : 1
                        border.color: Theme.border
                        Text { id: chipTxt; anchors.centerIn: parent; text: modelData.t; color: parent.on ? Theme.textOnColor : Theme.text; font.pixelSize: Theme.fontCaption; font.weight: Font.DemiBold }
                        MouseArea {
                            id: chipMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: { picker.group = modelData.g; picker.rebuild(); picker.selectIndexOf(picker.selectedId, false); search.forceActiveFocus() }
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

        // ---- ses listesi
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: soundModel
            currentIndex: -1
            boundsBehavior: Flickable.StopAtBounds
            topMargin: 6
            bottomMargin: 6
            ScrollBar.vertical: ThinScrollBar {}
            section.property: "groupName"
            section.delegate: Item {
                required property string section
                width: list.width
                height: 30
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 20
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 6
                    text: parent.section
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSmall
                    font.weight: Font.Bold
                    font.letterSpacing: 0.6
                    font.capitalization: Font.AllUppercase
                }
            }
            Text {
                anchors.centerIn: parent
                visible: soundModel.count === 0
                text: qsTr("Bu aramayla eşleşen ses yok")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
            }

            delegate: Rectangle {
                id: row
                required property int index
                required property string sid
                required property string title
                required property bool custom
                readonly property bool selected: picker.selectedId === sid
                readonly property bool playing: picker.playingId === sid
                width: list.width - 16
                x: 8
                height: 42
                radius: 9
                color: selected ? Theme.accentSoft : rowMa.containsMouse ? Theme.bg3 : "transparent"
                border.width: list.currentIndex === index && !selected ? 1 : 0
                border.color: Theme.borderStrong

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 10
                    spacing: 10
                    // play button (wave icon while playing)
                    Rectangle {
                        Layout.preferredWidth: 28
                        Layout.preferredHeight: 28
                        radius: 14
                        color: row.playing ? Theme.accent : playMa.containsMouse ? Theme.bg4 : Theme.bg1
                        Icon {
                            anchors.centerIn: parent
                            anchors.horizontalCenterOffset: row.playing ? 0 : 1
                            name: row.playing ? "wave" : "play"
                            size: row.playing ? 15 : 11
                            color: row.playing ? Theme.textOnColor : Theme.text
                            SequentialAnimation on opacity {
                                running: row.playing
                                loops: Animation.Infinite
                                NumberAnimation { to: 0.45; duration: 380 }
                                NumberAnimation { to: 1; duration: 380 }
                                onStopped: parent.opacity = 1
                            }
                        }
                        MouseArea {
                            id: playMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: { list.currentIndex = row.index; picker.play(row.sid) }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.title
                        color: Theme.text
                        font.pixelSize: Theme.fontBodyLg
                        font.weight: row.selected ? Font.DemiBold : Font.Normal
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        visible: row.sid === picker.defaultId
                        implicitWidth: defTxt.implicitWidth + 12
                        implicitHeight: 20
                        radius: 10
                        color: Theme.bg3
                        border.width: 1
                        border.color: Theme.border
                        Text { id: defTxt; anchors.centerIn: parent; text: qsTr("varsayılan"); color: Theme.textDim; font.pixelSize: Theme.fontTiny; font.weight: Font.DemiBold }
                    }
                    IconButton {
                        visible: row.custom && (rowMa.containsMouse || hovered)
                        width: 26; height: 26
                        icon: "trash"
                        iconSize: 14
                        iconColor: hovered ? Theme.danger : Theme.textDim
                        tooltip: qsTr("Kitaplıktan kaldır")
                        onClicked: app.removeSound(row.sid)
                    }
                    Icon { visible: row.selected; name: "check"; size: 16; strokeWidth: 2.6; color: Theme.accentText }
                }
                MouseArea {
                    id: rowMa
                    anchors.fill: parent
                    z: -1
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: { picker.choose(row.index, true); search.forceActiveFocus() }
                    onDoubleClicked: { picker.choose(row.index, false); picker.apply() }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

        // ---- bottom bar
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 14
            Layout.leftMargin: 20
            Layout.rightMargin: 20
            spacing: 8
            PrimaryButton {
                variant: "ghost"
                icon: "plus"
                text: qsTr("Kendi sesini ekle…")
                onClicked: importDlg.open()
            }
            PrimaryButton {
                variant: "ghost"
                icon: "refresh"
                text: qsTr("Varsayılan")
                enabled: picker.selectedId !== picker.defaultId
                onClicked: { picker.group = -1; search.text = ""; picker.selectedId = picker.defaultId; picker.selectIndexOf(picker.defaultId, false); picker.play(picker.defaultId) }
            }
            Item { Layout.fillWidth: true }
            PrimaryButton { variant: "ghost"; text: qsTr("İptal"); onClicked: picker.close() }
            PrimaryButton { text: qsTr("Seç"); enabled: picker.selectedId !== ""; onClicked: picker.apply() }
        }
    }

    FileDialog {
        id: importDlg
        title: qsTr("Bildirim sesi ekle")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("Ses dosyaları (*.wav *.mp3 *.flac)"), qsTr("Tüm dosyalar (*)")]
        onAccepted: {
            const id = app.importSound(selectedFile.toString())
            if (id !== "") {
                picker.group = -1
                search.text = ""
                picker.rebuild()
                picker.selectedId = id
                picker.selectIndexOf(id, false)
                picker.play(id)
            }
        }
    }
}
