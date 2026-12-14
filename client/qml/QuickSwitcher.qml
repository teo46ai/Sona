import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Ctrl+K: quick keyboard switch between rooms and people
Popup {
    id: qs
    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round(parent.height * 0.16)
    width: Math.min(560, parent.width - 80)
    padding: 0
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property var all: []
    property int current: 0
    function lowerTr(t) { return typography.fold(t) }
    // commands with ">" (existing functions); recently opened on top of an empty search (over the session, Main.switcherRecent)
    readonly property var commands: [
        { kind: "cmd", cmd: "join", name: qsTr("Sese katıl"), detail: qsTr("açık oda"), icon: "volume" },
        { kind: "cmd", cmd: "leave", name: qsTr("Sesten ayrıl"), detail: "Ctrl+Shift+Y", icon: "phoneDown" },
        { kind: "cmd", cmd: "stream", name: qsTr("Ekran paylaş"), detail: "", icon: "screenShare" },
        { kind: "cmd", cmd: "mute", name: qsTr("Mikrofonu aç/kapat"), detail: "Ctrl+Shift+M", icon: "mic" },
        { kind: "cmd", cmd: "deafen", name: qsTr("Sağırlaştır"), detail: "Ctrl+Shift+D", icon: "headphones" },
        { kind: "cmd", cmd: "settings", name: qsTr("Ayarlar"), detail: "Ctrl+,", icon: "settings" },
        { kind: "cmd", cmd: "activities", name: qsTr("Etkinlikler"), detail: "", icon: "gamepad" },
        { kind: "cmd", cmd: "perf", name: qsTr("Performans ve bağlantı"), detail: "", icon: "signal" },
        { kind: "cmd", cmd: "disconnect", name: qsTr("Bağlantıyı kes"), detail: "", icon: "logout" }
    ]
    function keyOf(it) { return it.kind + ":" + (it.kind === "channel" ? it.id : it.name) }
    readonly property var filtered: {
        const raw = search.text.trim()
        if (raw.indexOf(">") === 0) {
            const c = lowerTr(raw.substring(1).trim())
            return commands.filter(x => c === "" || lowerTr(x.name).indexOf(c) >= 0)
        }
        const q = lowerTr(raw)
        if (q === "") {
            const rec = window.switcherRecent || []
            const top = [], rest = []
            for (const it of all) (rec.indexOf(keyOf(it)) >= 0 ? top : rest).push(it)
            top.sort((a, b) => rec.indexOf(keyOf(a)) - rec.indexOf(keyOf(b)))
            return top.concat(rest)
        }
        const scored = []
        for (const it of all) {
            const n = lowerTr(it.name)
            const pos = n.indexOf(q)
            if (pos >= 0) scored.push({ it: it, s: (pos === 0 ? 0 : 1) + n.length / 100 })
        }
        scored.sort((a, b) => a.s - b.s)
        return scored.map(x => x.it)
    }
    onFilteredChanged: current = 0

    function choose(it) {
        if (!it) return
        close()
        if (it.kind === "cmd") { runCommand(it.cmd); return }
        const k = keyOf(it)
        window.switcherRecent = [k].concat((window.switcherRecent || []).filter(x => x !== k)).slice(0, 5)
        if (it.kind === "channel") app.selectChannel(it.id)
        else app.openDm(it.name)
    }
    function runCommand(c) {
        switch (c) {
        case "join": if (app.currentDm === "" && app.currentChannelId) app.joinVoice(app.currentChannelId); break
        case "leave": app.leaveVoice(); break
        case "stream": window.openStreamSetup(); break
        case "mute": app.toggleMute(); break
        case "deafen": app.toggleDeafen(); break
        case "settings": window.openSettings(1); break
        case "activities": window.openActivities(); break
        case "perf": window.openPerformance(); break
        case "disconnect": app.disconnectFromServer(); break
        }
    }
    function step(d) {
        const n = filtered.length
        if (n > 0) current = (current + d + n) % n   // wraps at the ends
    }

    onOpened: {
        all = app.switcherItems()
        search.text = ""
        search.forceActiveFocus()
    }

    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: 14; color: Theme.bg1; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 }
            NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: 150; easing.type: Easing.OutCubic }
        }
    }

    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 14
            spacing: 10
            Icon { name: "search"; size: 18; color: Theme.textMuted }
            TextField {
                id: search
                Layout.fillWidth: true
                placeholderText: qsTr("Oda ya da kişi ara…  ( > komutlar )")
                placeholderTextColor: Theme.textMuted
                color: Theme.text
                font.pixelSize: Theme.fontTitle
                background: null
                selectByMouse: true
                Keys.onDownPressed: qs.step(1)
                Keys.onUpPressed: qs.step(-1)
                Keys.onPressed: (e) => {
                    if (e.key === Qt.Key_PageDown) { qs.current = Math.min(qs.current + 8, qs.filtered.length - 1); e.accepted = true }
                    else if (e.key === Qt.Key_PageUp) { qs.current = Math.max(qs.current - 8, 0); e.accepted = true }
                    else if ((e.modifiers & Qt.ControlModifier) && e.key === Qt.Key_Home) { qs.current = 0; e.accepted = true }
                    else if ((e.modifiers & Qt.ControlModifier) && e.key === Qt.Key_End) { qs.current = Math.max(0, qs.filtered.length - 1); e.accepted = true }
                }
                Keys.onReturnPressed: qs.choose(qs.filtered[qs.current])
                Keys.onEnterPressed: qs.choose(qs.filtered[qs.current])
            }
            Rectangle {
                implicitWidth: escTxt.implicitWidth + 12
                implicitHeight: 20
                radius: 5
                color: Theme.bg3
                border.width: 1
                border.color: Theme.border
                Text { id: escTxt; anchors.centerIn: parent; text: "Esc"; color: Theme.textMuted; font.pixelSize: Theme.fontTiny; font.weight: Font.DemiBold }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        ListView {
            id: lv
            Layout.fillWidth: true
            Layout.preferredHeight: count === 0 ? 64 : Math.min(contentHeight, 360)
            Layout.topMargin: 6
            Layout.bottomMargin: 6
            clip: true
            model: qs.filtered
            currentIndex: qs.current
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ThinScrollBar {}
            onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
            delegate: Rectangle {
                width: lv.width - 12
                x: 6
                height: 44
                radius: 8
                readonly property bool active: index === qs.current
                color: active ? Theme.accentSoft : itemMa.containsMouse ? Theme.bg3 : "transparent"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 12
                    Item {
                        Layout.preferredWidth: 28
                        Layout.preferredHeight: 28
                        Icon {
                            anchors.centerIn: parent
                            visible: modelData.kind === "cmd"
                            name: modelData.kind === "cmd" ? modelData.icon : ""
                            size: 18
                            color: Theme.textDim
                        }
                        RoomIcon {
                            anchors.centerIn: parent
                            visible: modelData.kind === "channel"
                            icon: modelData.icon || ""
                            size: 18
                            color: modelData.nameColor ? Theme.readable(modelData.nameColor) : Theme.textDim
                        }
                        Avatar {
                            anchors.fill: parent
                            visible: modelData.kind === "user"
                            name: modelData.name
                            desc: modelData.avatar || ""
                            size: 28
                            showRing: false
                        }
                        Rectangle {
                            visible: modelData.kind === "user"
                            width: 10; height: 10; radius: 5
                            anchors.right: parent.right; anchors.bottom: parent.bottom
                            color: modelData.online ? Theme.success : Theme.textMuted
                            border.width: 2
                            border.color: Theme.bg1
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: modelData.name
                        color: Theme.text
                        font.pixelSize: Theme.fontBodyLg
                        font.weight: active ? Font.DemiBold : Font.Medium
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: (modelData.detail || "") !== ""
                        text: modelData.detail
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSmall
                    }
                    Rectangle {
                        visible: (modelData.unread || 0) > 0
                        implicitWidth: Math.max(20, unr.implicitWidth + 10)
                        implicitHeight: 18
                        radius: 9
                        color: Theme.danger
                        Text { id: unr; anchors.centerIn: parent; text: modelData.unread; color: Theme.textOnColor; font.pixelSize: Theme.fontTiny; font.weight: Font.Bold }
                    }
                    Text {
                        visible: active
                        text: "↵"
                        color: Theme.accentText
                        font.pixelSize: Theme.fontBodyLg
                    }
                }
                MouseArea {
                    id: itemMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: qs.current = index
                    onClicked: qs.choose(modelData)
                }
            }
            Text {
                anchors.centerIn: parent
                visible: lv.count === 0
                text: qsTr("Sonuç yok")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                topPadding: 20
                bottomPadding: 20
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
        Text {
            Layout.margins: 10
            Layout.leftMargin: 14
            text: qsTr("↑↓ gezin  ·  Enter aç  ·  > komutlar  ·  Ctrl+K her yerden açar")
            color: Theme.textMuted
            font.pixelSize: Theme.fontSmall
        }
    }
}
