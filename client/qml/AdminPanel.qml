import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Server administration panel (native QML). Created only when opened (Main.qml LazyPopup); category pages too
// are loaded only when selected. Authorization on the server: this interface only forwards requests and shows the server's message if refused.
Popup {
    id: panel
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(1180, parent ? parent.width - 40 : 1180)
    height: Math.min(760, parent ? parent.height - 40 : 760)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape

    property int page: 0
    property string statusText: ""
    property bool statusOk: true
    property var cbs: ({})
    readonly property bool isOwner: admin.role === "owner"

    readonly property var pages: [
        { t: qsTr("Genel Bakış"), i: "info", src: "AdminOverviewPage.qml" },
        { t: qsTr("Kullanıcılar"), i: "users", src: "AdminUsersPage.qml" },
        { t: qsTr("Odalar"), i: "hash", src: "AdminRoomsPage.qml" },
        { t: qsTr("Roller ve Yetkiler"), i: "shield", src: "AdminRolesPage.qml" },
        { t: qsTr("Yasaklamalar"), i: "lock", src: "AdminBansPage.qml" },
        { t: qsTr("Mesajlar"), i: "message", src: "AdminMessagesPage.qml" },
        { t: qsTr("Dosyalar"), i: "folder", src: "AdminFilesPage.qml" },
        { t: qsTr("Etkinlikler"), i: "gamepad", src: "AdminActivitiesPage.qml" },
        { t: qsTr("Sunucu Ayarları"), i: "settings", src: "AdminSettingsPage.qml" },
        { t: qsTr("Performans"), i: "activity", src: "AdminPerformancePage.qml" },
        { t: qsTr("İşlem Geçmişi"), i: "book", src: "AdminAuditPage.qml" }
    ]

    function show() { page = 0; statusText = ""; open() }

    // ---- helpers (used by the pages)
    function run(op, args, cb) {
        const id = admin.call(op, args || {})
        if (id > 0 && cb) cbs[id] = cb
        else if (id <= 0) say(qsTr("Sunucuya ulaşılamıyor ya da yönetici oturumu yok"), false)
    }
    function say(msg, ok) { statusText = msg; statusOk = ok !== false }
    function fmtBytes(n) {
        n = Number(n)
        if (!isFinite(n)) return ""
        const u = ["B", "KB", "MB", "GB", "TB"]
        let i = 0
        while (n >= 1024 && i < 4) { n /= 1024; ++i }
        return (i === 0 ? n.toFixed(0) : n.toLocaleString(Qt.locale(), "f", 1)) + " " + u[i]
    }
    function fmtTime(ms) { ms = Number(ms); return ms > 0 ? new Date(ms).toLocaleString(Qt.locale(), Locale.ShortFormat) : "—" }
    function fmtDur(s) {
        s = Number(s)
        const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60)
        return (d > 0 ? d + qsTr(" g ") : "") + (h > 0 || d > 0 ? h + qsTr(" sa ") : "") + m + qsTr(" dk")
    }
    function ask(opts, fn) { prompt.ask(opts, fn) }
    function sure(opts, fn) { window.confirm(opts, fn) }

    Connections {
        target: admin
        function onFinished(id, ok, msg, rows) {
            const f = panel.cbs[id]
            delete panel.cbs[id]
            if (f) f(ok, msg, rows)
            else if (msg !== "") panel.say(msg, ok)
        }
        function onRevoked(note) { panel.close() }
    }
    onClosed: { cbs = ({}); statusText = "" }

    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: Theme.radiusLg; color: Theme.bg1; border.width: 1; border.color: Theme.borderStrong }
    AdminPrompt { id: prompt }

    contentItem: ColumnLayout {
        spacing: 0
        // top bar
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 54
            color: Theme.bg2
            topLeftRadius: Theme.radiusLg
            topRightRadius: Theme.radiusLg
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 18
                anchors.rightMargin: 12
                spacing: 10
                Icon { name: "shield"; size: 20; color: Theme.accent }
                Text { text: qsTr("Yönetim Paneli"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
                Text {
                    text: app.serverName + " · " + admin.adminName + " (" + (panel.isOwner ? qsTr("sahip") : qsTr("moderatör")) + ")"
                    color: Theme.textMuted; font.pixelSize: Theme.fontBody; Layout.fillWidth: true; elide: Text.ElideRight
                }
                PrimaryButton {
                    variant: "ghost"; text: qsTr("Yönetici oturumunu kapat"); icon: "logout"
                    onClicked: { admin.logout(); panel.close() }
                }
                IconButton { icon: "x"; tooltip: qsTr("Kapat"); onClicked: panel.close() }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            // kategoriler
            Rectangle {
                Layout.preferredWidth: 210
                Layout.fillHeight: true
                color: Theme.bg2
                Column {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 2
                    Repeater {
                        model: panel.pages
                        delegate: Rectangle {
                            width: parent.width
                            height: 38
                            radius: 8
                            color: panel.page === index ? Theme.bg4 : navMa.containsMouse ? Theme.bg3 : "transparent"
                            Row {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                spacing: 10
                                Icon { name: modelData.i; size: 16; color: panel.page === index ? Theme.accent : Theme.textDim; anchors.verticalCenter: parent.verticalCenter }
                                Text { text: modelData.t; color: panel.page === index ? Theme.text : Theme.textDim; font.pixelSize: Theme.fontBody; font.weight: panel.page === index ? Font.DemiBold : Font.Medium; anchors.verticalCenter: parent.verticalCenter }
                            }
                            MouseArea { id: navMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: { panel.page = index; panel.statusText = "" } }
                        }
                    }
                }
            }
            // page (only the selected one is loaded; on page change the previous one's objects are destroyed)
            Loader {
                id: pageLoader
                Layout.fillWidth: true
                Layout.fillHeight: true
                source: panel.pages[panel.page].src
                onLoaded: item.panel = panel
            }
        }
        // status bar
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 32
            color: Theme.bg2
            bottomLeftRadius: Theme.radiusLg
            bottomRightRadius: Theme.radiusLg
            Text {
                anchors.fill: parent
                anchors.leftMargin: 18
                verticalAlignment: Text.AlignVCenter
                text: panel.statusText
                color: panel.statusOk ? Theme.textDim : Theme.danger
                font.pixelSize: Theme.fontSmall
                elide: Text.ElideRight
            }
        }
    }
}
