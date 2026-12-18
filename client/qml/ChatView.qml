import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window

Rectangle {
    id: root
    objectName: "chatView"
    color: Theme.bg2
    property int newWhileScrolled: 0
    // escaping for user names that go into StyledText (H4)
    // C++ chat HTML is produced with the default dark/purple colors (ChatFormat.cpp); convert the colors for another theme/accent.
    // For plain messages without formatting (no style=) the cost is a single indexOf.
    readonly property bool _recolor: Theme.name !== "dark" || Theme.accentName !== "violet"
    function themeHtml(h) {
        if (!_recolor || h.indexOf("style=") < 0) return h
        return h.replace(/#a99bff/g, String(Theme.chatLink)).replace(/#c9b8ff/g, String(Theme.chatMention))
                .replace(/#2b2f3a/g, String(Theme.chatCodeBg))
    }
    // "@name" typing: looking back from the cursor for an "@" after a space or line start
    function updateMention() {
        // only the last characters before the cursor matter (a pasted long text must not be copied on every key)
        const from = Math.max(0, input.cursorPosition - 40)
        const before = input.getText(from, input.cursorPosition)
        const m = before.match(from === 0 ? /(^|\s)@([^\s@]{0,32})$/ : /(\s)@([^\s@]{0,32})$/)
        if (!m || !input.activeFocus) { if (mention.active) mention.close(); return }
        mention.atPos = input.cursorPosition - m[2].length - 1
        if (!mention.active) {
            mention.active = true
            mention.item.load()
            mention.item.open()
        }
        mention.item.query = m[2]
        mention.item.filter()
    }
    function insertMention(name) {
        const start = mention.atPos
        if (start < 0) return
        input.remove(start, input.cursorPosition)
        input.insert(start, "@" + name + " ")
        mention.close()
        input.forceActiveFocus()
    }
    function esc(t) { return String(t).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;") }
    readonly property bool inDm: app.currentDm !== ""
    readonly property string targetLabel: inDm ? "@" + app.currentDm : "#" + app.currentChannelName

    // Go surely to the very bottom: with variable height rows the ListView uses an estimated height at first
    // positioning and may stop a little above; align to the end a few more times as rows are created and measured.
    // Report the newest visible message as "seen" (only if the window is active, not minimized, chat visible)
    function reportSeen() {
        const w = list.Window.window
        if (!w || !w.active || w.visibility === Window.Minimized || w.visibility === Window.Hidden) return
        if (!root.visible || list.count === 0 || Qt.application.state !== Qt.ApplicationActive) return
        let idx = list.indexAt(list.width / 2, list.contentY + list.height - 14)
        if (idx < 0) idx = root.atBottom ? list.count - 1 : list.indexAt(list.width / 2, list.contentY + list.height / 2)
        if (idx < 0) return
        const it = list.itemAtIndex(idx)
        if (it && it.messageId > 0) app.markSeen(it.messageId)
    }

    // ---------------------------------------------------------------- scroll controller (15.2.1)
    // SINGLE decider: only pinToEnd / restoreAnchor change contentY (programmatic); everything else is the user.
    //  follow = true  → FOLLOW_LATEST: aligns to the true end on new message, card/image growth, window resize.
    //  follow = false → HISTORY_BROWSING: a visible message (id + pixel position on screen) is the anchor; kept in place when content changes.
    // The state changes only with USER input (drag/flick, wheel, scrollbar); asynchronous loading does not change it.
    // No timer: layout events (contentHeight/originY/height/count) merge into one correction with Qt.callLater.
    property bool follow: true
    readonly property real benchContentY: list.contentY   // for the measurement step (wheel)
    readonly property bool atBottom: follow          // geriye uyum (okundu bildirimi, Esc)
    property bool _prog: false                       // programmatic contentY change in progress
    property bool _pinQueued: false
    property bool _restoreQueued: false
    property double _userInputAt: 0
    property double anchorId: 0
    property real anchorOffset: 0
    readonly property real followTolerance: 2        // px: fraction/DPI rounding; not to hide position errors
    function userInput() { _userInputAt = Date.now() }
    function userActive() { return list.moving || list.dragging || vbar.pressed || Date.now() - _userInputAt < 300 }
    // Distance to the true end: originY and margins included (NOT contentHeight - contentY - height)
    function distToEnd() { return (list.originY + list.contentHeight + list.bottomMargin) - (list.contentY + list.height) }
    function endY() { return Math.max(list.originY - list.topMargin, list.originY + list.contentHeight + list.bottomMargin - list.height) }
    function scrollable() { return list.contentHeight + list.topMargin + list.bottomMargin > list.height + 1 }
    function setY(y) { _prog = true; list.contentY = y; _prog = false }
    function pinToEnd() {
        _pinQueued = false
        if (!follow || userActive() || list.count === 0) return
        _prog = true
        list.positionViewAtEnd()             // let the last delegates be created and measured
        _prog = false
        const y = endY()
        if (Math.abs(list.contentY - y) > 0.5) setY(y)
    }
    function schedulePin() { if (!_pinQueued) { _pinQueued = true; Qt.callLater(pinToEnd) } }
    function captureAnchor() {
        let idx = list.indexAt(list.width / 2, list.contentY + 4)
        if (idx < 0) idx = list.indexAt(list.width / 2, list.contentY + 40)
        const it = idx >= 0 ? list.itemAtIndex(idx) : null
        if (!it || !(it.messageId > 0)) return
        anchorId = it.messageId
        anchorOffset = it.y - list.contentY
    }
    function restoreAnchor() {
        _restoreQueued = false
        if (follow || userActive() || anchorId <= 0) return
        const row = app.chat.rowOfMessage(anchorId)
        if (row < 0) { anchorId = 0; captureAnchor(); return }   // anchor deleted: take the nearest visible message
        let it = list.itemAtIndex(row)
        if (!it) {
            _prog = true
            list.positionViewAtIndex(row, ListView.Beginning)
            _prog = false
            it = list.itemAtIndex(row)
            if (!it) return
        }
        const delta = (it.y - list.contentY) - anchorOffset
        if (Math.abs(delta) > 0.5) setY(list.contentY + delta)
    }
    // Measurement/regression (TELSIZ_UI_BENCH chatgeom): do visible delegates overlap, does content overflow the delegate,
    // follow state and distance to the true end. Read only; changes no state.
    function geometryReport() {
        let overlaps = 0, overflows = 0, cards = 0, cardsWithImage = 0, visible = 0, prevBottom = -1e9
        let wideCards = 0, pointerCards = 0, cardMaxW = 0
        const first = Math.max(0, list.indexAt(list.width / 2, list.contentY + 1))
        let last = list.indexAt(list.width / 2, list.contentY + list.height - 1)
        if (last < 0) last = list.count - 1
        for (let i = first; i <= last; ++i) {
            const it = list.itemAtIndex(i)
            if (!it) continue
            ++visible
            if (it.y < prevBottom - 0.5) ++overlaps
            prevBottom = it.y + it.height
            const o = it.contentOverflow()
            if (o > 0.5) ++overflows
            cards += it.cardCount()
            cardsWithImage += it.cardImageCount()
            const cs = it.cardStats()
            wideCards += cs.wide; pointerCards += cs.pointer; cardMaxW = Math.max(cardMaxW, cs.maxW)
        }
        return { count: list.count, visible: visible, overlaps: overlaps, overflows: overflows, cards: cards, cardsWithImage: cardsWithImage,
                 follow: follow, distToEnd: Math.round(distToEnd() * 10) / 10, scrollable: scrollable(), jumpVisible: jumpBtn.visible,
                 contentY: Math.round(list.contentY), originY: Math.round(list.originY), anchorId: anchorId,
                 anchorScreen: anchorScreen(), wideCards: wideCards, pointerCards: pointerCards,
                 cardMaxW: Math.round(cardMaxW), listW: Math.round(list.width) }
    }
    function anchorScreen() {
        if (anchorId <= 0) return null
        const it = list.itemAtIndex(app.chat.rowOfMessage(anchorId))
        return it ? Math.round((it.y - list.contentY) * 10) / 10 : null
    }
    // User-like upward scroll (bench): marked like wheel input, then contentY changes
    function benchScrollUp(px) { userInput(); list.contentY = Math.max(list.originY - list.topMargin, list.contentY - px) }
    function scheduleRestore() { if (!_restoreQueued) { _restoreQueued = true; Qt.callLater(restoreAnchor) } }
    function onLayoutChanged() { if (follow) schedulePin(); else scheduleRestore() }

    // "Go to newest messages" and sending one's own message: enter follow mode, stop a running flick, go to the true end
    function scrollToEnd() {
        follow = true
        newWhileScrolled = 0
        anchorId = 0
        _userInputAt = 0
        list.cancelFlick()
        pinToEnd()
        requestPreviews()
    }

    // ---------------------------------------------------------------- link preview requests (15.2.1)
    // Only VISIBLE lines (+ a small prefetch range) are requested; delegates in the cache buffer produce no request.
    // No request during fast scrolling: when scrolling stops (one shot delay) visible ones have priority.
    readonly property int previewPrefetchRows: 3
    function requestPreviews() { previewTimer.restart() }
    Connections { target: linkPreviews; function onCacheCleared() { root.requestPreviews() } }
    Connections { target: appSettings; function onRevisionChanged() { root.requestPreviews() } }
    Timer {
        id: previewTimer
        interval: 150
        onTriggered: {
            if (!root.visible || list.count === 0 || !appSettings.value("ui/linkPreviews")) return
            if (list.moving && Math.abs(list.verticalVelocity) > 1200) { restart(); return }
            let first = list.indexAt(list.width / 2, list.contentY + 4)
            let last = list.indexAt(list.width / 2, list.contentY + list.height - 4)
            if (first < 0) first = 0
            if (last < 0) last = list.count - 1
            const vis = [], pre = []
            const lo = Math.max(0, first - root.previewPrefetchRows), hi = Math.min(list.count - 1, last + root.previewPrefetchRows)
            for (let i = lo; i <= hi; ++i) {
                const it = list.itemAtIndex(i)
                if (!it || !it.linkUrls || it.linkUrls.length === 0) continue
                for (const u of it.linkUrls) (i >= first && i <= last ? vis : pre).push(u)
            }
            if (vis.length) linkPreviews.request(vis, 0, !root.inDm)
            if (pre.length) linkPreviews.request(pre, 1, !root.inDm)
        }
    }

    // attachments waiting to be sent
    ListModel { id: pending }

    // expanded/collapsed state of long messages (kept even if delegates are recreated)
    property var expanded: ({})
    property int expandRev: 0
    function toggleExpanded(id) {
        expanded[id] = !(expanded[id] === true)
        expandRev++
    }

    function askDelete(id, preview, fileName) {
        confirmDelete.messageId = id
        confirmDelete.preview = preview && preview.length > 0 ? preview : (fileName ? "📎 " + typography.fileLabel(fileName) : "")
        confirmDelete.open()
    }

    // files dragged from the web (GIF etc.) become attachments once downloaded
    Connections {
        target: app
        function onRemoteAttachmentReady(path) { root.addAttachments([path]) }
        function onRemoteAttachmentFailed(url, reason) { app.toast(qsTr("İndirilemedi: %1").arg(reason), true) }
    }

    function urlsToStrings(list) {
        const a = []
        if (!list) return a
        for (let i = 0; i < list.length; ++i) a.push(String(list[i]))
        return a
    }
    function addAttachments(paths) {
        let added = 0
        for (let i = 0; i < paths.length; ++i) {
            if (pending.count >= 10) { app.toast(qsTr("Tek seferde en fazla 10 dosya eklenebilir"), true); break }
            const d = app.describeFile(paths[i])
            if (!d.exists) { app.toast(qsTr("Dosya açılamadı: %1").arg(paths[i]), true); continue }
            if (d.size > 1024 * 1024 * 1024) { app.toast(qsTr("%1 çok büyük (en fazla 1 GB)").arg(d.name), true); continue }
            let dup = false
            for (let j = 0; j < pending.count; ++j) if (pending.get(j).path === d.path) dup = true
            if (dup) continue
            pending.append({ "path": d.path, "url": d.url, "name": d.name, "size": d.size, "isImage": d.isImage })
            ++added
        }
        if (added > 0) input.forceActiveFocus()
    }
    // Drag and drop: local files are added directly; an image/GIF dragged from a browser (http, data:)
    // is downloaded first. When a browser drags an image wrapped in a link, uri-list shows the page and html
    // shows the image: then <img src> is preferred.
    function handleDrop(d) {
        const local = [], remote = []
        const urls = d.hasUrls ? urlsToStrings(d.urls) : []
        for (const u of urls) {
            if (/^file:/i.test(u)) local.push(u)
            else if (/^(https?|data):/i.test(u)) remote.push(u)
        }
        if (local.length > 0) addAttachments(app.localPaths(local))
        if (d.hasHtml) {
            const m = /<img[^>]+src\s*=\s*["']([^"']+)["']/i.exec(d.html)
            if (m && /^(https?|data):/i.test(m[1])) {
                const src = m[1].replace(/&amp;/g, "&")
                const looksImage = (u) => /\.(gif|png|jpe?g|webp|bmp|svg)(\?|#|$)/i.test(u) || /^data:image/i.test(u)
                if (remote.length === 0 || !looksImage(remote[0])) { remote.length = 0; remote.push(src) }
            }
        }
        if (remote.length === 0 && local.length === 0 && d.hasText && /^(https?):\/\/\S+$/i.test(d.text.trim()))
            remote.push(d.text.trim())
        if (remote.length > 0) app.fetchRemoteAttachments(remote)
    }

    function pasteAttachments() {
        const p = app.clipboardAttachments()
        if (p.length > 0) { addAttachments(p); return true }
        return false
    }
    function submit() {
        if (input.inputMethodComposing) Qt.inputMethod.commit()   // so half text is not lost when sending with the button
        const text = input.text
        if (pending.count === 0) {
            if (text.trim().length === 0) return
            if (!app.sendChat(text)) return   // not sent: keep the text in the box
        } else {
            if (app.connectionState !== 2) return
            const paths = []
            for (let i = 0; i < pending.count; ++i) paths.push(pending.get(i).path)
            app.sendWithAttachments(text, paths)
            pending.clear()
        }
        input.text = ""
        app.clearUnreadMark()   // whoever sends their own message has read the chat: the divider goes
        root.scrollToEnd()
    }

    Connections {
        target: app
        function onCurrentChannelChanged() { pending.clear() }
        // the server refused the message just sent: the text comes back into an empty box
        function onRestoreDraft(t) { if (input.text.length === 0) input.text = t }
    }
    // size of the text as it will be sent (UTF-8 bytes); computed after a short pause, only for longer texts
    property int draftBytes: 0
    Timer {
        id: sizeTimer
        interval: 200
        onTriggered: root.draftBytes = input.length > 1500 ? app.utf8Size(input.text) : 0
    }
    // Wraps the selection (or the whole text) in a ``` fence: "Send as code"
    function formatAsCode() {
        const a = input.selectionStart, b = input.selectionEnd
        const sel = a !== b
        const t = sel ? input.getText(a, b) : input.text
        if (t.trim().length === 0) return
        const wrapped = "```\n" + t + (t.endsWith("\n") ? "" : "\n") + "```"
        if (sel) { input.remove(a, b); input.insert(a, wrapped) } else input.text = wrapped
        input.forceActiveFocus()
    }

    // catch a screenshot on Ctrl+V while elsewhere too (text fields handle their own paste first)
    Shortcut {
        sequences: [StandardKey.Paste]
        enabled: app.connectionState === 2 && !input.activeFocus
        onActivated: {
            if (!root.pasteAttachments()) { input.forceActiveFocus(); input.paste() }
        }
    }

    // B4: Ctrl+F local search (created only when opened)
    Shortcut {
        sequence: StandardKey.Find
        enabled: app.connectionState === 2 && root.visible
        onActivated: { searchPop.active = true; searchPop.item.open() }
    }
    Loader {
        id: searchPop
        active: false
        sourceComponent: ChatSearch {
            x: root.width - width - 16
            y: 8
            onClosed: Qt.callLater(() => { if (!visible) searchPop.active = false })
            onJump: (row) => { list.positionViewAtIndex(row, ListView.Center); close() }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: list
                objectName: "chatList"   // found by the measurement scenario (UiMetrics scroll)
                anchors.fill: parent
                model: app.chat
                clip: true
                topMargin: 8
                bottomMargin: 10
                boundsBehavior: Flickable.StopAtBounds
                cacheBuffer: 1600
                ScrollBar.vertical: ThinScrollBar { id: vbar; onPressedChanged: if (pressed) root.userInput() }
                // layout change (card/image loaded, message added/removed, window size): the controller decides
                onContentHeightChanged: root.onLayoutChanged()
                onOriginYChanged: root.onLayoutChanged()
                onHeightChanged: root.onLayoutChanged()

                onContentYChanged: {
                    if (!seenTimer.running) seenTimer.start()
                    root.requestPreviews()
                    if (!root._prog) {
                        if (root.userActive()) {
                            // the user is scrolling: far from the end go to history mode, at the end return to follow
                            const d = root.distToEnd()
                            if (d > root.followTolerance) { if (root.follow && d > 24) root.follow = false }
                            else if (!root.follow) { root.follow = true; root.newWhileScrolled = 0 }
                            if (!root.follow) root.captureAnchor()
                        } else root.onLayoutChanged()   // the ListView's own correction: to the end if following, else to the anchor
                    }
                    if (contentY - originY < 200 && app.historyHasMore && !app.historyLoading && count > 0)
                        app.loadOlder()
                }
                onCountChanged: {
                    if (root.follow) root.schedulePin()
                    root.requestPreviews()
                    seenTimer.restart()
                }
                onMovementEnded: {
                    if (root.distToEnd() <= root.followTolerance) { root.follow = true; root.newWhileScrolled = 0 }
                    else if (!root.follow) root.captureAnchor()
                    seenTimer.restart()
                }

                // read: report the newest visible message as "seen" while the window is active and the chat visible
                Timer {
                    id: seenTimer
                    interval: 400
                    onTriggered: root.reportSeen()
                }
                Connections {
                    target: list.Window.window
                    function onActiveChanged() { seenTimer.restart() }
                    function onVisibilityChanged() { seenTimer.restart() }
                }

                Connections {
                    target: app
                    function onCurrentChannelChanged() {
                        // new chat: the anchor/pending preview work of the previous chat is not applied
                        linkPreviews.setContext(root.inDm ? "dm:" + app.currentDm : "ch:" + app.currentChannelName)
                        root.anchorId = 0
                        Qt.callLater(root.scrollToEnd)
                        seenTimer.restart()
                    }
                    // old messages prepended: the anchor message (by id) stays at the same screen position
                    function onHistoryPrepended(n) { root.onLayoutChanged() }
                }
                // "N new messages": only rows appended to the end of this view are counted (other room/DM and
                // prepended old pages are not counted)
                Connections {
                    target: app.chat
                    function onRowsInserted(parent, first, last) {
                        if (first > 0 && last === app.chat.rowCount() - 1 && !root.follow) root.newWhileScrolled += last - first + 1
                    }
                }

                header: Item {
                    width: list.width
                    height: app.historyLoading || !app.historyHasMore ? 44 : 8
                    Row {
                        anchors.centerIn: parent
                        spacing: 8
                        visible: app.historyLoading
                        BusyIndicator { width: 20; height: 20; running: app.historyLoading }
                        Text { text: qsTr("Eski mesajlar yükleniyor..."); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; anchors.verticalCenter: parent.verticalCenter }
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: !app.historyLoading && !app.historyHasMore && list.count > 0
                        text: qsTr("— Sohbetin başlangıcı —")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSmall
                    }
                }

                delegate: Item {
                    id: msg
                    width: list.width
                    height: col.implicitHeight
                    readonly property bool compact: model.compact
                    readonly property real messageId: model.messageId
                    readonly property var linkUrls: linksLoader.urls   // the preview timer reads it (no request starts here)
                    // regression measurement: do link cards overflow the delegate height (overflow = overlap)
                    // the NATURAL size of the content (implicitHeight/childrenRect) is measured: overflow is seen even if a forced height is 0
                    function contentOverflow() {
                        const it = linksLoader.item
                        if (!it) return 0
                        const natural = Math.max(it.height, it.implicitHeight, it.childrenRect.height)
                        return Math.max(it.mapToItem(msg, 0, natural).y - msg.height, natural - linksLoader.height)
                    }
                    function cardCount() { return linksLoader.item ? linksLoader.urls.length : 0 }
                    function cardStats() {   // 15.2.2: wide layout / cursor / widest card (regression test)
                        const r = { wide: 0, pointer: 0, maxW: 0 }
                        if (!linksLoader.item) return r
                        for (let i = 0; i < linksLoader.item.children.length; ++i) {
                            const c = linksLoader.item.children[i]
                            if (c.wide) ++r.wide
                            if (c.pointerCursor) ++r.pointer
                            if (c.url !== undefined) r.maxW = Math.max(r.maxW, c.width)
                        }
                        return r
                    }
                    function cardImageCount() {
                        if (!linksLoader.item) return 0
                        let n = 0
                        for (let i = 0; i < linksLoader.item.children.length; ++i) { const c = linksLoader.item.children[i]; if (c.imageReady) ++n }
                        return n
                    }

                    Column {
                        id: col
                        width: parent.width

                        // date divider (created only in rows that show it)
                        Loader {
                            visible: model.showDate
                            active: visible
                            width: parent.width
                            sourceComponent: Item {
                            height: 40
                            Rectangle { anchors.verticalCenter: parent.verticalCenter; x: 16; width: parent.width - 32; height: 1; color: Theme.border }
                            Rectangle {
                                anchors.centerIn: parent
                                width: dateTxt.implicitWidth + 18
                                height: 22
                                radius: 11
                                color: Theme.bg2
                                border.width: 1
                                border.color: Theme.border
                                Text { id: dateTxt; anchors.centerIn: parent; text: model.dateText; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; font.weight: Font.DemiBold }
                            }
                            }
                        }

                        // "NEW MESSAGES" divider: created only in the first unread row
                        Loader {
                            visible: app.firstUnreadId > 0 && model.messageId === app.firstUnreadId
                            active: visible
                            width: parent.width
                            sourceComponent: Item {
                                height: 26
                                Rectangle { anchors.verticalCenter: parent.verticalCenter; x: 16; width: parent.width - 32; height: 1; color: Theme.danger; opacity: 0.6 }
                                Rectangle {
                                    anchors.right: parent.right
                                    anchors.rightMargin: 16
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: newTxt.implicitWidth + 12
                                    height: 16
                                    radius: Theme.radiusSm
                                    color: Theme.danger
                                    Text { id: newTxt; anchors.centerIn: parent; text: qsTr("YENİ"); color: Theme.textOnColor; font.pixelSize: Theme.fontBadge; font.weight: Font.Black; font.letterSpacing: 0.5 }
                                }
                            }
                        }

                        // deleted message: a thin, small, italic single line
                        Loader {
                            visible: model.deleted
                            active: visible
                            width: parent.width
                            sourceComponent: Item {
                            height: 26
                            HoverHandler { id: delHover }
                            Row {
                                x: 70
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 6
                                Icon { name: "trash"; size: 12; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter; opacity: 0.8 }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    textFormat: Text.StyledText
                                    text: qsTr("<b>%1</b> mesajını sildi").arg(root.esc(model.userName))
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontCaption
                                    font.italic: true
                                    font.weight: Font.Light
                                }
                                Text {
                                    visible: delHover.hovered
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: model.timeText
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontTiny
                                    opacity: 0.8
                                }
                            }
                            }
                        }

                        Rectangle {
                            id: msgRow
                            visible: !model.deleted
                            width: parent.width
                            height: visible ? body.implicitHeight + (msg.compact ? (Theme.compact ? 2 : 4) : (Theme.compact ? 6 : 14)) : 0
                            color: model.mentionsMe ? Theme.mentionBg : hover.hovered || (msgMenu.item && msgMenu.item.visible) ? Theme.hoverTint : "transparent"
                            HoverHandler { id: hover }

                            // context menu
                            MouseArea {
                                anchors.fill: parent
                                acceptedButtons: Qt.RightButton
                                onClicked: msgMenu.popup()
                            }
                            // created on the first right click (instead of a menu + 4 items per row)
                            Loader {
                                id: msgMenu
                                active: false
                                function popup() { active = true; item.popup() }
                                sourceComponent: AppMenu {
                                AppMenuItem { text: qsTr("Metni kopyala"); iconName: "copy"; enabled: model.hasText
                                              onTriggered: app.copyText(model.raw) }
                                AppMenuItem { text: qsTr("Profili göster"); iconName: "user"
                                              onTriggered: window.showProfile(model.userName, msg, 64, 8) }
                                AppMenuItem { visible: !model.isSelf; text: qsTr("Özel mesaj gönder"); iconName: "message"
                                              onTriggered: app.openDm(model.userName) }
                                AppMenuItem { visible: !model.isSelf; text: qsTr("Bahset (@%1)").arg(model.userName); iconName: "at"
                                              onTriggered: { input.insert(input.cursorPosition, "@" + model.userName + " "); input.forceActiveFocus() } }
                                AppMenuItem { visible: model.isSelf; text: qsTr("Mesajı sil"); iconName: "trash"; danger: true
                                              onTriggered: root.askDelete(model.messageId, model.raw.substring(0, 120), model.fileName) }
                                }
                            }

                            Rectangle { visible: model.mentionsMe; width: 3; height: parent.height; color: Theme.warning }

                            Avatar {
                                visible: !msg.compact
                                x: Theme.compact ? 24 : 16
                                y: Theme.compact ? 4 : 8
                                name: model.userName
                                desc: app.avatarFor(model.userName, app.usersRevision, app.dmRevision)
                                size: Theme.compact ? 32 : 40
                                showRing: false
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: window.showProfile(model.userName, parent, parent.width + 8, 0)
                                    onDoubleClicked: if (!model.isSelf) app.openDm(model.userName)
                                }
                            }
                            Text {
                                visible: msg.compact && hover.hovered
                                x: 12
                                width: 48
                                y: 4
                                horizontalAlignment: Text.AlignHCenter
                                text: model.timeText
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontTiny
                            }

                            Column {
                                id: body
                                x: 70
                                y: msg.compact ? (Theme.compact ? 1 : 2) : (Theme.compact ? 4 : 8)
                                width: parent.width - x - 20
                                spacing: 4

                                Row {
                                    visible: !msg.compact
                                    spacing: 8
                                    Text {
                                        text: model.userName
                                        color: model.isSelf ? Theme.accentText : Theme.readable(Theme.avatarColor(model.userName))
                                        font.pixelSize: Theme.fontTitle
                                        font.weight: Font.DemiBold
                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: window.showProfile(model.userName, parent, parent.width + 8, 0)
                                            onDoubleClicked: if (!model.isSelf) app.openDm(model.userName)
                                        }
                                    }
                                    Text {
                                        topPadding: 3
                                        text: model.timeText
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontSmall
                                        HoverHandler { id: timeHover }
                                        ToolTip.visible: timeHover.hovered
                                        ToolTip.delay: Theme.tooltipDelay
                                        // the long date is formatted only on hover (not while each row is created)
                                        ToolTip.text: timeHover.hovered ? new Date(model.timestamp).toLocaleString(Qt.locale(), "d MMMM yyyy dddd, HH:mm:ss") : ""
                                    }
                                }

                                // text: shortened if very long ("Show more")
                                Item {
                                    id: textBox
                                    visible: model.hasText && !model.rich
                                    width: parent.width
                                    readonly property int collapsedHeight: Theme.chatSize * 1.45 * 9   // ≈9 lines
                                    readonly property bool isLong: textItem.implicitHeight > collapsedHeight + 40
                                    readonly property bool expanded: { root.expandRev; return root.expanded[model.messageId] === true }
                                    height: visible ? (isLong && !expanded ? collapsedHeight : textItem.implicitHeight) : 0
                                    clip: isLong && !expanded
                                    TextEdit {
                                        id: textItem
                                        width: parent.width
                                        text: model.rich ? "" : root.themeHtml(model.html)
                                        textFormat: TextEdit.RichText
                                        wrapMode: TextEdit.Wrap
                                        readOnly: true
                                        selectByMouse: true
                                        color: Theme.text
                                        selectionColor: Theme.accent
                                        font.pixelSize: model.emojiOnly ? 38 : Theme.chatSize
                                        font.family: Theme.chatFamily
                                        onLinkActivated: (link) => Qt.openUrlExternally(link)
                                        HoverHandler { cursorShape: parent.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor }
                                    }
                                    // context menu over the text too (left click goes to TextEdit for selection)
                                    MouseArea {
                                        anchors.fill: parent
                                        acceptedButtons: Qt.RightButton
                                        z: 10
                                        onClicked: msgMenu.popup()
                                    }
                                    Rectangle {
                                        visible: textBox.isLong && !textBox.expanded
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: 42
                                        gradient: Gradient {
                                            GradientStop { position: 0; color: Qt.rgba(Theme.bg2.r, Theme.bg2.g, Theme.bg2.b, 0) }
                                            GradientStop { position: 1; color: Theme.bg2 }
                                        }
                                    }
                                }
                                // long text or ```code``` blocks: segments (text + code blocks), created only for rows that exist
                                Loader {
                                    id: richLoader
                                    active: model.hasText && model.rich
                                    width: parent.width
                                    sourceComponent: MessageBody {
                                        raw: model.raw
                                        themeHtml: root.themeHtml
                                    }
                                    // context menu over the whole block (Copy message = the raw text)
                                    MouseArea {
                                        anchors.fill: parent
                                        acceptedButtons: Qt.RightButton
                                        z: 10
                                        onClicked: msgMenu.popup()
                                    }
                                }
                                Text {
                                    visible: textBox.visible && textBox.isLong
                                    text: textBox.expanded ? qsTr("Daha az göster") : qsTr("Devamını göster")
                                    color: moreMa.containsMouse ? Theme.text : Theme.accentText
                                    font.pixelSize: Theme.fontBody
                                    font.weight: Font.DemiBold
                                    MouseArea {
                                        id: moreMa
                                        anchors.fill: parent
                                        anchors.margins: -4
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.toggleExpanded(model.messageId)
                                    }
                                }
                                // the file card is created only in messages with attachments
                                Loader {
                                    visible: model.fileId > 0
                                    active: visible
                                    sourceComponent: FileCard {
                                    maxWidth: body.width
                                    width: Math.min(body.width, implicitWidth)
                                    height: implicitHeight
                                    author: model.userName
                                    fileId: model.fileId
                                    fileName: model.fileName
                                    fileSize: model.fileSize
                                    available: model.fileAvailable
                                    isImage: model.isImage
                                    deletable: model.isSelf
                                    onDeleteRequested: {
                                        if (app.keyboardModifiers() & Qt.ShiftModifier) app.deleteMessage(model.messageId)
                                        else root.askDelete(model.messageId, model.raw.substring(0, 120), model.fileName)
                                    }
                                    }
                                }
                                // link preview cards (≤3): only in non-deleted messages with a link; created while the delegate is visible
                                // Height is NOT bound: an explicit Loader height forces the item to that size (old bug: the Column squeezed
                                // to 0 and cards overlapped the following messages). The Loader size comes from the item's natural size.
                                Loader {
                                    id: linksLoader
                                    readonly property var urls: { appSettings.revision; return (model.hasText && !model.deleted) ? linkPreviews.extractHtml(model.html) : [] }
                                    active: urls.length > 0
                                    width: parent.width
                                    sourceComponent: Column {
                                        spacing: 6
                                        Repeater {
                                            model: linksLoader.urls
                                            LinkPreviewCard { url: modelData; maxWidth: body.width }
                                        }
                                    }
                                }
                                // read: avatars of those whose read position is at this message (✓), full list on hover
                                Item {
                                    visible: model.readers.length > 0
                                    width: parent.width
                                    height: visible ? 20 : 0
                                    Loader {
                                        active: parent.visible
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        sourceComponent: ReadReceipts {
                                            readers: model.readers
                                            messageId: model.messageId
                                            author: model.userName
                                        }
                                    }
                                }
                            }

                            // action bar on hover (created only in the hovered row)
                            Loader {
                                active: hover.hovered && (model.isSelf || model.hasText || !model.isSelf)
                                anchors.right: parent.right
                                anchors.rightMargin: 16
                                y: -10
                                z: 5
                                sourceComponent: Rectangle {
                                width: actRow.implicitWidth + 8
                                height: 32
                                radius: 8
                                color: Theme.bg1
                                border.width: 1
                                border.color: Theme.borderStrong
                                Row {
                                    id: actRow
                                    anchors.centerIn: parent
                                    spacing: 2
                                    IconButton {
                                        visible: model.hasText
                                        icon: "copy"
                                        iconSize: 15
                                        implicitWidth: 28
                                        implicitHeight: 28
                                        tooltip: qsTr("Metni kopyala")
                                        onClicked: app.copyText(model.raw)
                                    }
                                    IconButton {
                                        visible: !model.isSelf
                                        icon: "at"
                                        iconSize: 15
                                        implicitWidth: 28
                                        implicitHeight: 28
                                        tooltip: qsTr("Bahset")
                                        onClicked: { input.insert(input.cursorPosition, "@" + model.userName + " "); input.forceActiveFocus() }
                                    }
                                    IconButton {
                                        visible: !model.isSelf
                                        icon: "message"
                                        iconSize: 15
                                        implicitWidth: 28
                                        implicitHeight: 28
                                        tooltip: qsTr("Özel mesaj")
                                        onClicked: app.openDm(model.userName)
                                    }
                                    IconButton {
                                        visible: model.isSelf
                                        icon: "trash"
                                        iconSize: 15
                                        implicitWidth: 28
                                        implicitHeight: 28
                                        iconColor: Theme.danger
                                        tooltip: qsTr("Mesajı sil (Shift: onaysız)")
                                        onClicked: {
                                            if (app.keyboardModifiers() & Qt.ShiftModifier) app.deleteMessage(model.messageId)
                                            else root.askDelete(model.messageId, model.raw.substring(0, 120), model.fileName)
                                        }
                                    }
                                }
                            }
                            }
                        }
                    }
                }
            }

            FadeEdges { anchors.fill: list; target: list; color: Theme.bg2; size: 22 }

            // empty chat
            Column {
                anchors.centerIn: parent
                spacing: 12
                visible: list.count === 0 && !app.historyLoading
                width: Math.min(parent.width - 40, 400)
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: 72; height: 72; radius: 36
                    color: Theme.bg3
                    Icon { anchors.centerIn: parent; visible: root.inDm; name: "message"; size: 34; color: Theme.textMuted }
                    RoomIcon {
                        anchors.centerIn: parent
                        visible: !root.inDm
                        icon: app.currentChannelIcon
                        size: 34
                        color: app.currentChannelColor !== "" ? Theme.readable(app.currentChannelColor) : Theme.textMuted
                    }
                }
                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: root.inDm ? qsTr("%1 ile özel sohbet").arg(app.currentDm) : qsTr("#%1 odasına hoş geldin!").arg(app.currentChannelName)
                    color: Theme.text
                    font.pixelSize: Theme.fontHeading
                    font.weight: Font.Bold
                    wrapMode: Text.WordWrap
                }
                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: root.inDm ? qsTr("Bu konuşmayı yalnızca ikiniz görebilirsiniz. Mesajlar ve dosyalar sunucuda saklanır.")
                                    : qsTr("Bu odanın başlangıcı. Dosya göndermek için sürükleyip bırakabilirsin.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.WordWrap
                }
            }

            // Wheel (15.2.2): every event is marked "user is scrolling". Only a CLASSIC notched wheel
            // (angleDelta a multiple of 120, no pixelDelta, no modifier) is processed accelerated here and the event consumed;
            // touchpad, high resolution wheel (fractional delta) and Ctrl/Shift+wheel go Qt's own way
            // (the event is not processed twice). The line count comes from the OS preference (wheelScrollLines). No timer:
            // acceleration is computed only from the time between consecutive events; a 350 ms pause or a direction change resets it.
            MouseArea {
                id: wheelArea
                anchors.fill: list
                acceptedButtons: Qt.NoButton
                property double lastAt: 0
                property int lastDir: 0
                property real accel: 1
                readonly property real baseLinePx: 30          // ≈1.5 times the Qt default (~20 px/line)
                readonly property real maxAccel: 2.6
                function step(w) {
                    const ay = w.angleDelta.y
                    if (ay === 0 || w.pixelDelta.y !== 0 || (ay % 120) !== 0 || w.modifiers !== Qt.NoModifier) return false
                    const now = Date.now(), dir = ay > 0 ? 1 : -1
                    const dt = now - lastAt
                    if (dir !== lastDir || dt > 350) accel = 1
                    else if (dt < 140) accel = Math.min(maxAccel, accel * 1.22 + 0.08)   // rapid consecutive notches: gradual increase
                    lastAt = now; lastDir = dir
                    const lines = Math.max(1, Qt.styleHints.wheelScrollLines)
                    const px = (ay / 120) * lines * baseLinePx * accel * (w.inverted ? -1 : 1)
                    const lo = list.originY - list.topMargin
                    const hi = Math.max(lo, list.originY + list.contentHeight + list.bottomMargin - list.height)
                    list.cancelFlick()
                    list.contentY = Math.max(lo, Math.min(hi, list.contentY - px))
                    return true
                }
                onWheel: (w) => { root.userInput(); w.accepted = step(w) }
            }
            // jump down
            Rectangle {
                id: jumpBtn
                visible: !root.follow && list.count > 0 && root.scrollable()
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottomMargin: 10
                width: jumpRow.implicitWidth + 24
                height: 32
                radius: 16
                color: Theme.accent
                Row {
                    id: jumpRow
                    anchors.centerIn: parent
                    spacing: 6
                    Text {
                        text: root.newWhileScrolled > 0 ? qsTr("%n yeni mesaj", "", root.newWhileScrolled) : qsTr("En yeni mesajlara git")
                        color: Theme.textOnColor
                        font.pixelSize: Theme.fontCaption
                        font.weight: Font.DemiBold
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Icon { name: "chevronDown"; size: 14; color: Theme.textOnColor; anchors.verticalCenter: parent.verticalCenter }
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.scrollToEnd()
                }
            }

            // sending files by drag and drop
            DropArea {
                id: drop
                anchors.fill: parent
                onDropped: (d) => {
                    root.handleDrop(d)
                    d.acceptProposedAction()
                }
            }
            Rectangle {
                anchors.fill: parent
                anchors.margins: 12
                visible: drop.containsDrag
                radius: 14
                color: Theme.accentSoft
                border.width: 2
                border.color: Theme.accent
                Column {
                    anchors.centerIn: parent
                    spacing: 10
                    Icon { anchors.horizontalCenter: parent.horizontalCenter; name: "upload"; size: 44; color: Theme.accentText }
                    Text { text: qsTr("%1 için bırak").arg(root.targetLabel); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("Dosya başına en fazla 1 GB"); color: Theme.textDim; font.pixelSize: Theme.fontCaption }
                }
            }
        }

        // ----------------------------------------- ongoing transfers
        TransferList {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
        }

        // ---------------------------------------------------- mesaj yazma
        Rectangle {
            id: composer
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            Layout.bottomMargin: 0
            Layout.topMargin: 6
            Layout.preferredHeight: attTray.implicitHeight + Math.min(180, Math.max(48, input.implicitHeight + 10))
            radius: 12
            color: Theme.bg3
            border.width: 1
            border.color: input.activeFocus ? Theme.borderStrong : Theme.border
            Behavior on Layout.preferredHeight { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }

            // size counter: only when the text is long; turns warning near the limit and red above it
            Text {
                visible: root.draftBytes > 0
                anchors.right: parent.right
                anchors.rightMargin: 14
                anchors.top: parent.top
                anchors.topMargin: 2
                z: 3
                text: qsTr("%1 / %2 bayt").arg(root.draftBytes).arg(app.maxChatBytes)
                color: root.draftBytes > app.maxChatBytes ? Theme.danger : root.draftBytes > app.maxChatBytes * 0.9 ? Theme.warning : Theme.textMuted
                font.pixelSize: Theme.fontTiny
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                AttachmentTray {
                    id: attTray
                    Layout.fillWidth: true
                    Layout.preferredHeight: implicitHeight
                    model: pending
                    onRemoveRequested: (i) => pending.remove(i)
                }
                Rectangle {
                    visible: attTray.visible
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    Layout.preferredHeight: 1
                    color: Theme.border
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 6
                    Layout.rightMargin: 6
                    spacing: 2

                    IconButton {
                        Layout.alignment: Qt.AlignBottom
                        Layout.bottomMargin: 7
                        icon: "code"
                        iconSize: 19
                        enabled: input.length > 0
                        tooltip: qsTr("Kod bloğu olarak biçimlendir (seçili metin ya da tümü)")
                        onClicked: root.formatAsCode()
                    }
                    IconButton {
                        Layout.alignment: Qt.AlignBottom
                        Layout.bottomMargin: 7
                        icon: "paperclip"
                        iconSize: 19
                        tooltip: qsTr("Dosya ekle (en fazla 1 GB) — sürükle-bırak veya Ctrl+V ile ekran görüntüsü de yapıştırabilirsin")
                        onClicked: fileDialog.open()
                    }
                    ScrollView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        ScrollBar.vertical: ThinScrollBar {}
                        TextArea {
                            id: input
                            objectName: "chatInput"
                            placeholderText: pending.count > 0 ? qsTr("Açıklama ekle (isteğe bağlı)") : qsTr("%1 için mesaj yaz").arg(root.targetLabel)
                            placeholderTextColor: Theme.textMuted
                            color: Theme.text
                            font.pixelSize: Theme.chatSize
                            font.family: Theme.chatFamily
                            wrapMode: TextArea.Wrap
                            selectByMouse: true
                            selectionColor: Theme.accent
                            background: null
                            verticalAlignment: TextEdit.AlignVCenter
                            enabled: app.connectionState === 2

                            onTextChanged: {
                                if (text.length > 0 && activeFocus) app.notifyTyping()
                                root.updateMention()
                                if (length > 1500 || root.draftBytes > 0) sizeTimer.restart()
                            }
                            onCursorPositionChanged: if (mention.active) root.updateMention()
                            Keys.onPressed: (e) => {
                                // while IME composition (kana/pinyin/hangul) is running the keys belong to the input method
                                if (input.inputMethodComposing) return
                                // with the @ list open: ↑/↓ select, Enter/Tab insert, Esc close
                                if (mention.shown) {
                                    if (e.key === Qt.Key_Up) { mention.item.move(-1); e.accepted = true; return }
                                    if (e.key === Qt.Key_Down) { mention.item.move(1); e.accepted = true; return }
                                    if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter || e.key === Qt.Key_Tab)
                                            && !(e.modifiers & Qt.ShiftModifier) && mention.item.items.length > 0) {
                                        mention.item.accept(); e.accepted = true; return
                                    }
                                    if (e.key === Qt.Key_Escape) { mention.close(); e.accepted = true; return }
                                }
                                if (e.matches(StandardKey.Paste) && root.pasteAttachments()) { e.accepted = true; return }
                                if (e.key === Qt.Key_Escape && pending.count > 0) { pending.clear(); e.accepted = true; return }
                                // Esc: mark read (remove the divider) and go to the newest messages
                                if (e.key === Qt.Key_Escape && (app.firstUnreadId > 0 || !root.atBottom)) {
                                    app.clearUnreadMark(); root.scrollToEnd(); e.accepted = true
                                }
                            }
                            Keys.onReturnPressed: (e) => {
                                if ((e.modifiers & Qt.ShiftModifier) || input.inputMethodComposing) { e.accepted = false; return }
                                root.submit()
                                e.accepted = true
                            }
                            Keys.onEnterPressed: (e) => {
                                if ((e.modifiers & Qt.ShiftModifier) || input.inputMethodComposing) { e.accepted = false; return }
                                root.submit()
                                e.accepted = true
                            }
                        }
                    }
                    IconButton {
                        id: emojiBtn
                        Layout.alignment: Qt.AlignBottom
                        Layout.bottomMargin: 7
                        icon: "smile"
                        iconSize: 19
                        highlighted: picker.visible
                        tooltip: qsTr("Emoji")
                        onClicked: picker.visible ? picker.close() : picker.open()
                    }
                    IconButton {
                        Layout.alignment: Qt.AlignBottom
                        Layout.bottomMargin: 7
                        icon: "send"
                        iconSize: 18
                        enabled: input.text.trim().length > 0 || pending.count > 0
                        iconColor: enabled ? Theme.accentText : Theme.textMuted
                        tooltip: qsTr("Gönder (Enter) · Yeni satır: Shift+Enter")
                        onClicked: root.submit()
                    }
                }
            }

            // @ autocomplete: created only while typing "@", released when closed
            Loader {
                id: mention
                active: false
                readonly property bool shown: active && item && item.visible
                property int atPos: -1
                function close() { active = false; atPos = -1 }
                sourceComponent: MentionPopup {
                    x: 0
                    y: -height - 8
                    onPicked: (name) => root.insertMention(name)
                    onClosed: Qt.callLater(mention.close)
                }
            }

            EmojiPicker {
                id: picker
                x: parent.width - width
                y: -height - 8
                onPicked: (e) => {
                    input.insert(input.cursorPosition, e)
                    input.forceActiveFocus()
                }
            }
        }

        // "... is typing" indicator (the space is always reserved: the layout does not jump)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 24
            Layout.leftMargin: 20
            Row {
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                visible: app.typingText !== ""
                Row {
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 3
                    Repeater {
                        model: 3
                        Rectangle {
                            width: 5; height: 5; radius: 2.5
                            color: Theme.textDim
                            SequentialAnimation on opacity {
                                // no animation timer in a hidden / minimized window
                                running: app.typingText !== "" && !frame.moving && root.Window.visibility !== Window.Hidden
                                         && root.Window.visibility !== Window.Minimized
                                loops: Animation.Infinite
                                PauseAnimation { duration: index * 160 }
                                NumberAnimation { from: 0.25; to: 1; duration: 260 }
                                NumberAnimation { from: 1; to: 0.25; duration: 260 }
                                PauseAnimation { duration: (2 - index) * 160 + 200 }
                            }
                        }
                    }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    textFormat: Text.StyledText
                    text: {
                        const names = app.typingNames
                        const bold = (n) => "<b>" + root.esc(n) + "</b>"
                        if (names.length === 1) return qsTr("%1 yazıyor").arg(bold(names[0])) + "…"
                        if (names.length === 2) return qsTr("%1 ve %2 yazıyor").arg(bold(names[0])).arg(bold(names[1])) + "…"
                        return app.typingText + "…"
                    }
                    color: Theme.textDim
                    font.pixelSize: Theme.fontCaption
                }
            }
        }
    }

    // message delete confirmation
    Popup {
        id: confirmDelete
        property real messageId: 0
        property string preview
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: 420
        modal: true
        focus: true
        padding: 22
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: Theme.modalDim }
        background: Rectangle { radius: 14; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
        enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 } }
        contentItem: ColumnLayout {
            spacing: 14
            Text { text: qsTr("Mesajı sil"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
            Text {
                Layout.fillWidth: true
                text: qsTr("Bu mesajı silmek istediğine emin misin? Bu işlem geri alınamaz; ekli dosya da sunucudan kaldırılır.")
                color: Theme.textDim
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
            }
            Rectangle {
                visible: confirmDelete.preview !== ""
                Layout.fillWidth: true
                implicitHeight: pv.implicitHeight + 20
                radius: 8
                color: Theme.bg3
                border.width: 1
                border.color: Theme.border
                Text {
                    id: pv
                    anchors.fill: parent
                    anchors.margins: 10
                    text: confirmDelete.preview
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.WordWrap
                    maximumLineCount: 3
                    elide: Text.ElideRight
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                Item { Layout.fillWidth: true }
                PrimaryButton { variant: "ghost"; text: qsTr("Vazgeç"); onClicked: confirmDelete.close() }
                PrimaryButton {
                    text: qsTr("Sil")
                    variant: "danger"
                    onClicked: { app.deleteMessage(confirmDelete.messageId); confirmDelete.close() }
                }
            }
        }
        Shortcut {
            sequences: ["Return", "Enter"]
            enabled: confirmDelete.visible
            onActivated: { app.deleteMessage(confirmDelete.messageId); confirmDelete.close() }
        }
    }

    FileDialog {
        id: fileDialog
        title: qsTr("Gönderilecek dosyaları seç")
        fileMode: FileDialog.OpenFiles
        onAccepted: root.addAttachments(app.localPaths(root.urlsToStrings(selectedFiles)))
    }

}
