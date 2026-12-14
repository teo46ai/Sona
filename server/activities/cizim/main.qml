import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Telsiz

// Shared Whiteboard — example Sona activity (live event stream)
//
// Strokes are written to live events, not to the shared state (many small updates):
//   "s"     { id, c: color, w: width, p: [x,y,...], f: finished }  stroke piece (~20 per second)
//   "clear" {}                                                     clear the board
//   "hello" {}                                                     new joiner: ask for history
//   "sync"  { strokes: [...], last: bool }                         the host sends history to the new person
// Coordinates are on a logical 1600x900 board; everyone sees the same ratio.
Item {
    id: root
    readonly property int bw: 1600
    readonly property int bh: 900
    property var strokes: ({})        // id -> { c, w, p: [] }
    property var orderIds: []
    property var queue: []            // pieces waiting to be drawn
    property bool fullRedraw: true
    property color brush: "#ffffff"
    property int brushW: 6
    property bool synced: false
    readonly property var colors: ["#ffffff", "#ff5a5f", "#ffb020", "#ffe14d", "#3ddc84", "#22d3ee", "#4f8cff", "#a78bfa", "#ff7ac6", "#111318"]

    // ---------------------------------------------------------------- olaylar
    function addPoints(id, c, w, pts) {
        let s = strokes[id]
        if (!s) {
            s = { c: c, w: w, p: [] }
            strokes[id] = s
            orderIds.push(id)
        }
        const from = s.p.length
        for (let i = 0; i < pts.length; ++i) s.p.push(pts[i])
        queue.push({ s: s, from: Math.max(0, from - 2) })
        canvas.requestPaint()
    }
    function clearAll() {
        strokes = ({})
        orderIds = []
        queue = []
        fullRedraw = true
        canvas.requestPaint()
    }
    Connections {
        target: activity
        function onEventReceived(from, type, data) {
            if (type === "s") {
                if (!activity.isMe(from)) root.addPoints(data.id, data.c, data.w, data.p)
            } else if (type === "clear") {
                root.clearAll()
            } else if (type === "hello") {
                // the host sends the existing drawing to a newcomer in pieces
                if (activity.isHost && !activity.isMe(from)) root.sendHistory(from)
            } else if (type === "sync") {
                if (!root.synced) {
                    for (const s of data.strokes) root.addPoints(s.id, s.c, s.w, s.p)
                    if (data.last) root.synced = true
                }
            }
        }
    }
    function sendHistory(to) {
        let batch = [], size = 0
        for (const id of orderIds) {
            const s = strokes[id]
            const item = { id: id, c: s.c, w: s.w, p: s.p }
            const est = s.p.length * 5 + 40
            if (size + est > 45000 && batch.length > 0) {
                activity.send("sync", { strokes: batch, last: false }, to)
                batch = []
                size = 0
            }
            batch.push(item)
            size += est
        }
        activity.send("sync", { strokes: batch, last: true }, to)
    }
    Component.onCompleted: {
        // the host is the true owner of the drawing; others ask them for the history
        if (activity.isHost || activity.participants.length < 2) synced = true
        else activity.send("hello", {})
    }
    Timer { interval: 4000; running: !root.synced; onTriggered: root.synced = true }   // wait if no reply comes

    // ---------------------------------------------------------------- my own drawing
    property string curId: ""
    property var pending: []
    function flush(done) {
        if (curId === "" || (pending.length === 0 && !done)) return
        activity.send("s", { id: curId, c: brush.toString(), w: brushW, p: pending, f: done })
        pending = []
    }
    Timer { interval: 50; repeat: true; running: root.curId !== ""; onTriggered: root.flush(false) }

    Rectangle { anchors.fill: parent; color: Theme.bg0 }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        // toolbar
        RowLayout {
            Layout.fillWidth: true
            spacing: 5
            clip: true
            Repeater {
                model: root.colors
                delegate: Rectangle {
                    required property string modelData
                    width: 20; height: 20; radius: 10
                    color: modelData
                    border.width: Qt.colorEqual(root.brush, modelData) ? 3 : 1
                    border.color: Qt.colorEqual(root.brush, modelData) ? Theme.accent : Theme.borderStrong
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.brush = parent.modelData }
                }
            }
            Rectangle { width: 1; height: 22; color: Theme.border; Layout.leftMargin: 4; Layout.rightMargin: 4 }
            Repeater {
                model: [3, 6, 12, 24]
                delegate: Rectangle {
                    required property int modelData
                    width: 26; height: 26; radius: 6
                    color: root.brushW === modelData ? Theme.accentSoft : wMa.containsMouse ? Theme.bg3 : "transparent"
                    Rectangle { anchors.centerIn: parent; width: Math.min(20, parent.modelData); height: width; radius: width / 2; color: Theme.text }
                    MouseArea { id: wMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: root.brushW = parent.modelData }
                }
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: !root.synced
                text: qsTr("Çizim alınıyor…")
                color: Theme.textMuted
                font.pixelSize: 12
            }
            IconButton {
                icon: "trash"
                iconSize: 17
                implicitWidth: 32; implicitHeight: 32
                tooltip: qsTr("Tahtayı herkes için temizle")
                onClicked: activity.send("clear", {})
            }
        }

        // board (16:9, fitted)
        Item {
            id: area
            Layout.fillWidth: true
            Layout.fillHeight: true
            readonly property real k: Math.min(width / root.bw, height / root.bh)

            Rectangle {
                id: paper
                anchors.centerIn: parent
                width: root.bw * area.k
                height: root.bh * area.k
                radius: 8
                color: "#1b1e26"
                border.width: 1
                border.color: Theme.border
                clip: true

                Canvas {
                    id: canvas
                    anchors.fill: parent
                    onWidthChanged: { root.fullRedraw = true; requestPaint() }
                    onHeightChanged: { root.fullRedraw = true; requestPaint() }
                    function strokePart(ctx, s, from) {
                        const k = width / root.bw
                        const p = s.p
                        if (p.length < 2) return
                        ctx.strokeStyle = s.c
                        ctx.fillStyle = s.c
                        ctx.lineWidth = Math.max(1, s.w * k)
                        if (p.length === 2) {   // tek nokta
                            ctx.beginPath()
                            ctx.arc(p[0] * k, p[1] * k, ctx.lineWidth / 2, 0, Math.PI * 2)
                            ctx.fill()
                            return
                        }
                        ctx.beginPath()
                        ctx.moveTo(p[from] * k, p[from + 1] * k)
                        for (let i = from + 2; i + 1 < p.length; i += 2) ctx.lineTo(p[i] * k, p[i + 1] * k)
                        ctx.stroke()
                    }
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.lineCap = "round"
                        ctx.lineJoin = "round"
                        if (root.fullRedraw) {
                            ctx.clearRect(0, 0, width, height)
                            for (const id of root.orderIds) strokePart(ctx, root.strokes[id], 0)
                            root.fullRedraw = false
                            root.queue = []
                            return
                        }
                        for (const q of root.queue) strokePart(ctx, q.s, q.from - (q.from % 2))
                        root.queue = []
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.CrossCursor
                    function pt(m) {
                        const k = width / root.bw
                        return [Math.round(Math.max(0, Math.min(root.bw, m.x / k))), Math.round(Math.max(0, Math.min(root.bh, m.y / k)))]
                    }
                    onPressed: (m) => {
                        root.curId = activity.me + ":" + Date.now()
                        const p = pt(m)
                        root.pending = p.slice()
                        root.addPoints(root.curId, root.brush.toString(), root.brushW, p)
                    }
                    onPositionChanged: (m) => {
                        if (root.curId === "") return
                        const p = pt(m)
                        const s = root.strokes[root.curId]
                        const n = s.p.length
                        if (n >= 2 && Math.abs(s.p[n - 2] - p[0]) + Math.abs(s.p[n - 1] - p[1]) < 3) return
                        root.pending = root.pending.concat(p)
                        root.addPoints(root.curId, root.brush.toString(), root.brushW, p)
                    }
                    onReleased: { root.flush(true); root.curId = "" }
                    onCanceled: { root.flush(true); root.curId = "" }
                }
            }
        }
    }
}
