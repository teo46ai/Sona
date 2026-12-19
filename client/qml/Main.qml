import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs

ApplicationWindow {
    id: window
    width: 1320
    height: 820
    minimumWidth: 980
    minimumHeight: 620
    visible: false     // shown after C++ has attached the native frame
    flags: Qt.Window | Qt.FramelessWindowHint
    title: app.connectionState === 2 ? app.serverName + " — Sona" : "Sona"
    color: Theme.bg0

    // Right to left languages: the interface is mirrored; video, images and graphics (Canvas/Image) are not
    LayoutMirroring.enabled: language.rightToLeft
    LayoutMirroring.childrenInherit: true

    readonly property bool inSession: app.connectionState === 2 || app.connectionState === 3
    // 15.2.2: with saved automatic sign-in the connect screen is never shown; main interface + small connection state
    readonly property bool showMain: inSession || (app.connectionState === 1 && app.autoConnecting)
    readonly property bool maximized: frame.maximized || visibility === Window.Maximized
    property bool stageFullscreen: false
    onInSessionChanged: if (!inSession && stageFullscreen) toggleStageFullscreen()   // the main view (and its stream) is gone
    property alias toastItem: toast

    palette.toolTipBase: Theme.tooltipBg
    palette.toolTipText: Theme.tooltipText
    palette.window: Theme.bg2
    palette.windowText: Theme.text
    palette.base: Theme.bg0
    palette.text: Theme.text
    palette.button: Theme.bg3
    palette.buttonText: Theme.text
    palette.highlight: Theme.accent
    palette.highlightedText: Theme.textOnColor
    palette.light: Theme.bg4
    palette.mid: Theme.borderStrong
    palette.dark: Theme.bg0
    palette.placeholderText: Theme.textMuted
    palette.alternateBase: Theme.bg3

    // Theme (Settings > General > Appearance)
    Binding { target: Theme; property: "name"; value: appSettings.get(appSettings.revision, "ui/theme") }
    Binding { target: Theme; property: "accentName"; value: appSettings.get(appSettings.revision, "ui/accent") }
    Binding { target: Theme; property: "density"; value: Number(appSettings.get(appSettings.revision, "ui/density")) || 0 }
    Binding { target: Theme; property: "uiScale"; value: Math.max(90, Math.min(120, Number(appSettings.get(appSettings.revision, "ui/fontScale")) || 100)) / 100 }
    Binding { target: Theme; property: "chatSize"; value: Math.max(12, Math.min(20, Number(appSettings.get(appSettings.revision, "ui/chatFontSize")) || 14)) }
    Binding { target: Theme; property: "chatFamily"; value: typography.chatFamily(appSettings.get(appSettings.revision, "ui/chatFont")) || Qt.application.font.family }
    Connections {
        target: Theme
        function onIsLightChanged() { frame.setDarkFrame(!Theme.isLight) }
    }

    function openSettings(page) { settingsDialog.get().openPage(page === undefined ? 1 : page) }
    function openSoundPicker(slot) { settingsDialog.get().openSoundPicker(slot) }
    function openStreamSetup() { streamSetup.get().open() }
    function openImage(src, fileId, name, size, author) { imageViewer.get().show(src, fileId, name, size, author) }
    // Save file: ask for the location per setting (default) or directly Downloads/Sona
    function saveFile(fileId, name, size) {
        if (!appSettings.get(appSettings.revision, "files/askLocation")) {
            app.transfers.download(fileId, name, size)
            return
        }
        saveDialog.fid = fileId
        saveDialog.fname = name
        saveDialog.fsize = size
        const folder = app.transfers.defaultSaveFolder()
        saveDialog.currentFolder = folder
        saveDialog.selectedFile = folder + "/" + encodeURIComponent(name)
        const dot = name.lastIndexOf(".")
        const ext = dot > 0 ? name.substring(dot + 1) : ""
        saveDialog.nameFilters = ext !== "" ? [qsTr("%1 dosyası (*.%2)").arg(ext.toUpperCase()).arg(ext), qsTr("Tüm dosyalar (*)")]
                                            : [qsTr("Tüm dosyalar (*)")]
        saveDialog.open()
    }
    FileDialog {
        id: saveDialog
        property real fid: 0
        property string fname
        property real fsize: 0
        title: qsTr("Nereye kaydedilsin?")
        fileMode: FileDialog.SaveFile
        onAccepted: app.transfers.saveTo(fid, fname, fsize, selectedFile.toString())
    }
    property bool maximizedBeforeFullscreen: false
    function toggleStageFullscreen() {
        stageFullscreen = !stageFullscreen
        if (stageFullscreen) {
            maximizedBeforeFullscreen = window.maximized
            window.showFullScreen()
        } else if (maximizedBeforeFullscreen) {
            window.showMaximized()   // if it was maximized before full screen, return to maximized
        } else {
            window.showNormal()
        }
    }

    // Position, size, monitor and maximized/full screen state are saved and restored on the C++ side (WindowFrame)
    Component.onCompleted: {
        frame.setDarkFrame(!Theme.isLight)
        app.tryAutoConnect()
    }

    onClosing: (close) => {
        if (app.quitting) return
        close.accepted = false
        if (app.trayAvailable && appSettings.get(appSettings.revision, "ui/closeToTray")) {
            frame.hideToTray()       // remember the state and hide: the application keeps running in the system tray
            app.showTrayHint()
        } else {
            frame.savePlacement()
            app.requestQuit()
        }
    }

    // Esc: first reset the stream zoom, then leave full screen
    property var zoomedTile: null
    property var switcherRecent: []   // Ctrl+K recently opened (over the session)
    Shortcut {
        sequence: "Esc"
        enabled: window.zoomedTile !== null || window.stageFullscreen
        onActivated: {
            if (window.zoomedTile) window.zoomedTile.resetZoom()
            else window.toggleStageFullscreen()
        }
    }
    Shortcut { sequence: "Ctrl+Shift+M"; enabled: window.inSession; onActivated: app.toggleMute() }
    Shortcut { sequence: "Ctrl+Shift+D"; enabled: window.inSession; onActivated: app.toggleDeafen() }
    Shortcut { sequence: "Ctrl+,"; onActivated: window.openSettings(1) }
    Shortcut { sequence: "Ctrl+Shift+Y"; enabled: window.inSession && app.voiceChannelId !== 0; onActivated: app.leaveVoice() }
    // Room navigation: Alt+↑/↓ previous/next room, Alt+Shift+↑/↓ room with unread messages (wraps)
    function stepRoom(delta, unreadOnly) {
        const n = app.channels.count
        if (n === 0) return
        let cur = -1
        for (let i = 0; i < n; ++i) if (app.channels.get(i).channelId === app.currentChannelId) { cur = i; break }
        for (let k = 1; k <= n; ++k) {
            const c = app.channels.get(((cur + delta * k) % n + n) % n)
            if (!unreadOnly || c.unread > 0) { app.selectChannel(c.channelId); return }
        }
    }
    Shortcut { sequence: "Alt+Up"; enabled: window.inSession; onActivated: window.stepRoom(-1, false) }
    Shortcut { sequence: "Alt+Down"; enabled: window.inSession; onActivated: window.stepRoom(1, false) }
    Shortcut { sequence: "Alt+Shift+Up"; enabled: window.inSession; onActivated: window.stepRoom(-1, true) }
    Shortcut { sequence: "Alt+Shift+Down"; enabled: window.inSession; onActivated: window.stepRoom(1, true) }
    Shortcut { sequence: "Ctrl+K"; enabled: app.connectionState === 2; onActivated: switcher.item && switcher.item.visible ? switcher.item.close() : switcher.get().open() }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TitleBar {
            Layout.fillWidth: true
            window: window
            visible: !window.stageFullscreen
        }
        Binding { target: frame; property: "captionHeight"; value: window.stageFullscreen ? 0 : 36 }
        Binding { target: frame; property: "buttonsWidth"; value: 46 * 3 }

        // ---- smooth transition between views
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // The connect screen is created only when needed (with automatic sign-in not built in the first frame at all)
            Loader {
                id: connectLoader
                objectName: "connectLoader"
                property int loads: 0          // how many times created (with automatic sign-in the connect screen must never be built; test report)
                onLoaded: ++loads
                function geometryReport() {
                    return { active: active, ready: status === Loader.Ready, loads: loads, state: app.connectionState,
                             autoConnecting: app.autoConnecting, mainShown: mainLoader.shown, banner: connBanner.visible,
                             status: app.statusText, error: app.lastError }
                }
                anchors.fill: parent
                active: !window.showMain
                opacity: window.showMain ? 0 : 1
                visible: opacity > 0
                enabled: !window.showMain
                Behavior on opacity { NumberAnimation { duration: 240; easing.type: Easing.OutCubic } }
                sourceComponent: ConnectView {}
            }

            // Main view (15.2.2): created while the connection STARTS (overlaps the handshake; ready when the session opens).
            // An asynchronous Loader was tried: Qt does the completion phase in one go, so it caused a longer stall (470–620 ms).
            Loader {
                id: mainLoader
                objectName: "mainLoader"
                anchors.fill: parent
                active: window.inSession || app.connectionState === 1
                readonly property bool shown: window.showMain && status === Loader.Ready
                opacity: shown ? 1 : 0
                visible: opacity > 0
                enabled: window.inSession
                Behavior on opacity { NumberAnimation { duration: 240; easing.type: Easing.OutCubic } }
                sourceComponent: MainView {
                    stageFullscreen: window.stageFullscreen
                }
            }

            // Empty background while the main view is prepared (first few frames); connection state strip with automatic sign-in
            Rectangle {
                anchors.fill: parent
                visible: window.showMain && !mainLoader.shown
                color: Theme.bg1
            }
            Rectangle {
                id: connBanner
                visible: app.connectionState === 1 && window.showMain
                anchors.top: parent.top
                anchors.topMargin: 12
                anchors.horizontalCenter: parent.horizontalCenter
                z: 50
                width: bannerRow.implicitWidth + 28
                height: 40
                radius: 20
                color: Theme.bg3
                border.width: 1
                border.color: Theme.border
                RowLayout {
                    id: bannerRow
                    anchors.centerIn: parent
                    spacing: 10
                    BusyIndicator { running: connBanner.visible; implicitWidth: 18; implicitHeight: 18 }
                    Text {
                        text: (app.statusText !== "" ? app.statusText : qsTr("Bağlanılıyor...")) + "  " + typography.ltr(app.serverAddress)
                        color: Theme.textDim
                        font.pixelSize: Theme.fontCaption
                    }
                    PrimaryButton {
                        variant: "ghost"; text: qsTr("İptal")
                        implicitHeight: 28
                        onClicked: app.disconnectFromServer()   // back to the connect screen (server change/retry)
                    }
                }
            }
        }
    }

    // thin frame
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        // Windows 11 draws the frame itself (rounded corners + thin edge); a thin frame on others
        visible: !frame.native
        border.width: window.maximized || window.stageFullscreen ? 0 : 1
        border.color: Theme.borderStrong
        z: 900
    }

    // ---- resizing from the edges (native system resizing)
    Item {
        anchors.fill: parent
        z: 950
        visible: !frame.native && !window.maximized && !window.stageFullscreen
        readonly property int g: 6
        Edge { anchors { left: parent.left; top: parent.top; bottom: parent.bottom; topMargin: 12; bottomMargin: 12 } width: parent.g; edges: Qt.LeftEdge; cursor: Qt.SizeHorCursor }
        Edge { anchors { right: parent.right; top: parent.top; bottom: parent.bottom; topMargin: 12; bottomMargin: 12 } width: parent.g; edges: Qt.RightEdge; cursor: Qt.SizeHorCursor }
        Edge { anchors { top: parent.top; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 } height: parent.g - 2; edges: Qt.TopEdge; cursor: Qt.SizeVerCursor }
        Edge { anchors { bottom: parent.bottom; left: parent.left; right: parent.right; leftMargin: 12; rightMargin: 12 } height: parent.g; edges: Qt.BottomEdge; cursor: Qt.SizeVerCursor }
        Edge { anchors { left: parent.left; top: parent.top } width: 12; height: 12; edges: Qt.LeftEdge | Qt.TopEdge; cursor: Qt.SizeFDiagCursor }
        Edge { anchors { right: parent.right; top: parent.top } width: 12; height: 12; edges: Qt.RightEdge | Qt.TopEdge; cursor: Qt.SizeBDiagCursor }
        Edge { anchors { left: parent.left; bottom: parent.bottom } width: 12; height: 12; edges: Qt.LeftEdge | Qt.BottomEdge; cursor: Qt.SizeBDiagCursor }
        Edge { anchors { right: parent.right; bottom: parent.bottom } width: 12; height: 12; edges: Qt.RightEdge | Qt.BottomEdge; cursor: Qt.SizeFDiagCursor }
    }

    component Edge: MouseArea {
        property int edges: 0
        property int cursor: Qt.ArrowCursor
        cursorShape: cursor
        acceptedButtons: Qt.LeftButton
        onPressed: frame.startResize(edges)
    }

    // ---- dialog windows: created on first opening, released after closing. While closed they have no objects,
    //      bindings (e.g. level meters in settings, profile picture list) or memory.
    component LazyPopup: Loader {
        id: lazy
        active: false
        function get() { active = true; return item }
        Connections {
            target: lazy.item
            function onClosed() { Qt.callLater(() => { if (lazy.item && !lazy.item.visible) lazy.active = false }) }
        }
    }
    LazyPopup { id: settingsDialog; sourceComponent: Component { SettingsDialog {} } }
    // admin panel: created only after admin sign-in/when needed; released on close (no idle cost)
    LazyPopup { id: adminPanel; sourceComponent: Component { AdminPanel {} } }
    LazyPopup { id: adminLogin; sourceComponent: Component { AdminLoginDialog { onSuccess: adminPanel.get().show() } } }
    function openAdminPage(n) { const p = adminPanel.get(); p.show(); p.page = n }
    function openAdmin() { if (admin.loggedIn) adminPanel.get().show(); else adminLogin.get().begin() }
    LazyPopup { id: roomEdit; sourceComponent: Component { RoomEditDialog {} } }
    function editRoom(id, name, color, icon) { roomEdit.get().edit(id, name, color, icon) }
    function createRoom() { roomEdit.get().create() }
    // development/test: open the room edit window (by index)
    function editRoomAt(row) {
        const c = app.channels.get(row)
        if (c.channelId !== undefined) editRoom(c.channelId, c.name, c.nameColor, c.icon)
    }
    LazyPopup { id: imageViewer; sourceComponent: Component { ImageViewer {} } }
    LazyPopup { id: switcher; sourceComponent: Component { QuickSwitcher {} } }
    function openSwitcher() { switcher.get().open() }
    function openActivities() { if (mainLoader.item) mainLoader.item.openActivities() }
    LazyPopup { id: perfDialog; sourceComponent: Component { PerformanceDialog {} } }
    function openPerformance() { perfDialog.get().open() }
    LazyPopup { id: streamSetup; sourceComponent: Component { StreamSetupDialog {} } }
    // Common confirmation for destructive actions (delete room, remove saved server, end activity)
    LazyPopup { id: confirmDlg; sourceComponent: Component { ConfirmDialog {} } }
    // update: no window opens while a call/stream is active, only a notice
    LazyPopup { id: updateDlg; sourceComponent: Component { UpdateDialog {} } }
    Connections {
        target: updates
        function onUpdateOffered(version) {
            toast.show(qsTr("Yeni sürüm %1 bulundu. Ayarlar > Güncellemeler").arg(version), false)
            if (updates.busyReasons().length === 0) updateDlg.get().open()
        }
        function onChanged() {
            if (updates.notice !== "") { toast.show(updates.notice, true); updates.dismiss() }
        }
    }
    function confirm(opts, accept) { confirmDlg.get().ask(opts, accept) }
    // Confirmed connection file waiting for the connect screen (which fills its form from it)
    property var pendingFill: null
    Connections {
        target: app
        function onConnectionFileOpened(draft) {
            let lines = [qsTr("Adres: %1").arg(draft.address),
                         draft.fingerprint !== "" ? qsTr("Sunucunun kimliği dosyadaki parmak iziyle doğrulanacak.")
                                                  : qsTr("Sunucunun kimliği sertifika yetkilisiyle doğrulanacak."),
                         qsTr("Yalnızca güvendiğiniz birinden aldığınız dosyaları açın.")]
            if (draft.identityChanged) lines.push(qsTr("UYARI: Bu sunucu için daha önce güvendiğiniz kimlik farklı. Değişikliği beklemiyorsanız devam etmeyin."))
            if (draft.busy) lines.push(qsTr("Mevcut bağlantınız kesilecek."))
            confirm({ title: qsTr("%1 sunucusuna bağlanılsın mı?").arg(draft.name), text: lines.join("\n\n"),
                      confirmText: qsTr("Devam et"), danger: draft.identityChanged || draft.busy, enterAccepts: false },
                    () => {
                        if (app.connectionState !== 0) app.disconnectFromServer()
                        pendingFill = draft
                    })
        }
    }
    // Profile card: opens at the local x,y of the clicked item (src); single shared instance
    LazyPopup { id: profileCard; sourceComponent: Component { ProfileCard {} } }
    function showProfile(name, src, x, y) { if (name) profileCard.get().show(name, src, x, y) }
    // measurement/test (UiMetrics popups:<n>): open the shared popups in turn
    function benchPopup(k) {
        if (k % 2 === 0) {
            const idle = app.idleUsers
            showProfile(idle.length > 0 ? idle[0].name : app.myName, null, 200, 120)
        } else {
            confirm({ title: qsTr("Odayı sil"), text: "test", confirmText: qsTr("Sil") }, null)
        }
    }

    Toast {
        id: toast
        anchors.horizontalCenter: parent.horizontalCenter
        // bottom center: does not cover the title and room header; above the message input
        anchors.bottom: parent.bottom
        anchors.bottomMargin: window.stageFullscreen ? 24 : 96
        z: 1000
    }

    Connections {
        target: app
        function onToast(message, isError) { toast.show(message, isError) }
    }
}
