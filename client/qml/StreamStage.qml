import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Stream stage: split screen (automatic grid) or focus (large + strip) layout
Rectangle {
    id: stage
    color: Theme.mediaBg
    property bool fullscreen: false
    property int layoutMode: appSettings.get(appSettings.revision, "ui/streamLayout")   // 0 grid, 1 focus
    readonly property bool hasAct: app.activities.joined
    readonly property int actOffset: hasAct ? 1 : 0          // the activity tile is always first
    readonly property int count: app.streams.count + actOffset
    property bool actFocus: false
    readonly property int gap: 8
    readonly property int pad: fullscreen ? 0 : 12
    readonly property int stripH: 132
    readonly property real aspect: 16 / 9
    // focused tile: -1 activity, else the broadcaster's id
    readonly property int focusId: hasAct && (actFocus || app.focusedStream === 0 || !streamExists(app.focusedStream)) ? -1
                                   : app.focusedStream !== 0 ? app.focusedStream : firstId
    function streamExists(id) {
        for (let i = 0; i < tiles.count; ++i) {
            const it = tiles.itemAt(i)
            if (it && it.userId === id) return true
        }
        return false
    }
    onHasActChanged: if (hasAct) actFocus = true
    property int firstId: 0

    function setLayout(m) {
        layoutMode = m
        appSettings.setValue("ui/streamLayout", m)
    }

    // tile rectangle for index/userId
    function tileRect(index, userId, w, h, n, mode, fid, fidx) {
        const W = w - pad * 2
        const H = h - pad * 2 - (fullscreen ? 0 : 44)
        const top = pad + (fullscreen ? 0 : 44)
        if (n <= 0) return Qt.rect(0, 0, 0, 0)

        if (mode === 1 && n > 1) {
            // Focus layout
            const bigH = H - stripH - gap
            if (userId === fid) return cell(userId, pad, top, W, bigH)
            const order = index < fidx ? index : index - 1
            const thumbW = Math.min((W - gap * (n - 2)) / (n - 1), stripH * aspect)
            const totalW = thumbW * (n - 1) + gap * (n - 2)
            const startX = pad + (W - totalW) / 2
            return cell(userId, startX + order * (thumbW + gap), top + bigH + gap, thumbW, stripH)
        }

        // Grid layout (split screen)
        let best = { cols: 1, size: 0 }
        for (let cols = 1; cols <= n; ++cols) {
            const rows = Math.ceil(n / cols)
            const cw = (W - gap * (cols - 1)) / cols
            const ch = (H - gap * (rows - 1)) / rows
            const tw = Math.min(cw, ch * aspect)
            if (tw > best.size) best = { cols: cols, size: tw }
        }
        const cols = best.cols
        const rows = Math.ceil(n / cols)
        const cw = (W - gap * (cols - 1)) / cols
        const ch = (H - gap * (rows - 1)) / rows
        const r = Math.floor(index / cols)
        const c = index % cols
        // center the last row if incomplete
        const inRow = r === rows - 1 ? n - cols * (rows - 1) : cols
        const rowW = inRow * cw + (inRow - 1) * gap
        const x0 = pad + (W - rowW) / 2
        return cell(userId, x0 + c * (cw + gap), top + r * (ch + gap), cw, ch)
    }

    // streams are fitted to 16:9; the activity (-1) uses the whole cell
    function cell(uid, x, y, w, h) { return uid === -1 ? Qt.rect(x, y, w, h) : fit(x, y, w, h) }
    function fit(x, y, w, h) {
        let tw = w, th = w / aspect
        if (th > h) { th = h; tw = h * aspect }
        return Qt.rect(x + (w - tw) / 2, y + (h - th) / 2, tw, th)
    }

    property int focusIndex: 0

    // ------------------------------------------------------------ top bar
    RowLayout {
        visible: !stage.fullscreen
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 8
        height: 36
        spacing: 6

        Rectangle {
            implicitWidth: lt.implicitWidth + 16
            implicitHeight: 26
            radius: 13
            color: Theme.bg3
            Row {
                id: lt
                anchors.centerIn: parent
                spacing: 6
                Rectangle { width: 7; height: 7; radius: 4; color: Theme.live; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: {
                        const n = app.streams.count
                        const s = qsTr("%n yayın izleniyor", "", n)
                        if (!stage.hasAct) return s
                        return n > 0 ? qsTr("Etkinlik: %1 · %2").arg(app.activities.name).arg(s) : qsTr("Etkinlik: %1").arg(app.activities.name)
                    }
                    color: Theme.textDim
                    font.pixelSize: Theme.fontCaption
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
        Item { Layout.fillWidth: true }
        IconButton {
            icon: "grid"
            highlighted: stage.layoutMode === 0
            tooltip: qsTr("Ekran bölme (ızgara)")
            onClicked: stage.setLayout(0)
        }
        IconButton {
            icon: "focus"
            highlighted: stage.layoutMode === 1
            enabled: stage.count > 1
            tooltip: qsTr("Odak düzeni")
            onClicked: stage.setLayout(1)
        }
        IconButton {
            icon: "maximize"
            tooltip: qsTr("Tam ekran (Esc ile çık)")
            onClicked: window.toggleStageFullscreen()
        }
    }

    // activity: lives until the person leaves (even with the stage hidden)
    ActivityTile {
        id: actTile
        visible: stage.hasAct
        focused: stage.layoutMode === 1 && stage.count > 1 && stage.focusId === -1
        readonly property rect r: stage.hasAct ? stage.tileRect(0, -1, stage.width, stage.height, stage.count,
                                                              stage.layoutMode, stage.focusId, stage.focusIndex)
                                               : Qt.rect(0, 0, 0, 0)
        // activities are not fitted to 16:9, they use the whole allotted cell
        x: r.x
        y: r.y
        width: r.width
        height: r.height
        Behavior on x { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
        Behavior on y { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
        Behavior on width { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
        Behavior on height { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
        onFocusRequested: {
            if (stage.layoutMode === 1 && stage.focusId === -1) stage.setLayout(0)
            else { stage.actFocus = true; stage.setLayout(1) }
        }
        onFullscreenRequested: {
            stage.actFocus = true
            if (stage.count > 1) stage.setLayout(1)
            window.toggleStageFullscreen()
        }
    }

    Repeater {
        id: tiles
        model: app.streams
        delegate: StreamTile {
            id: tile
            userId: model.userId
            userName: model.userName
            hasAudio: model.hasAudio
            degraded: model.degraded
            streamKbps: model.streamKbps
            focused: stage.layoutMode === 1 && stage.count > 1 && model.userId === stage.focusId
            readonly property rect r: stage.tileRect(index + stage.actOffset, model.userId, stage.width, stage.height,
                                                     stage.count, stage.layoutMode, stage.focusId, stage.focusIndex)
            x: r.x
            y: r.y
            width: r.width
            height: r.height
            Behavior on x { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
            Behavior on y { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
            Behavior on width { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
            Behavior on height { NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic } }
            onFocusRequested: {
                if (stage.layoutMode === 1 && stage.focusId === model.userId) {
                    stage.setLayout(0)
                } else {
                    stage.actFocus = false
                    app.focusedStream = model.userId
                    stage.setLayout(1)
                }
            }
            onFullscreenRequested: {
                stage.actFocus = false
                app.focusedStream = model.userId
                if (stage.count > 1) stage.setLayout(1)
                window.toggleStageFullscreen()
            }
            Component.onCompleted: stage.refreshFocus()
            Component.onDestruction: Qt.callLater(stage.refreshFocus)
        }
    }

    // Keyboard: F full screen, M sound of the focused (else first) stream. Letter shortcuts do not fire
    // while a text field has focus (Qt text input accepts ShortcutOverride).
    function currentTile() {
        for (let i = 0; i < tiles.count; ++i) {
            const it = tiles.itemAt(i)
            if (it && it.userId === app.focusedStream) return it
        }
        return tiles.count > 0 ? tiles.itemAt(0) : null
    }
    Shortcut {
        sequence: "F"
        enabled: stage.visible && tiles.count > 0
        onActivated: { const t = stage.currentTile(); if (t) t.fullscreenRequested() }
    }
    Shortcut {
        sequence: "M"
        enabled: stage.visible && tiles.count > 0
        onActivated: { const t = stage.currentTile(); if (t && t.hasAudio) t.toggleMute() }
    }

    function refreshFocus() {
        firstId = tiles.count > 0 && tiles.itemAt(0) ? tiles.itemAt(0).userId : 0
        let idx = 0
        if (focusId !== -1) {
            for (let i = 0; i < tiles.count; ++i) {
                const it = tiles.itemAt(i)
                if (it && it.userId === focusId) idx = i + actOffset
            }
        }
        focusIndex = idx
    }
    onFocusIdChanged: refreshFocus()
    onActOffsetChanged: Qt.callLater(refreshFocus)
    onCountChanged: Qt.callLater(refreshFocus)
}
