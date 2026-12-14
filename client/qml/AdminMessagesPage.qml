import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Public room messages: listing and deleting. There is NO interface for private message content.
Item {
    id: pg
    property var panel
    property var rooms: []
    property var rows: []
    property bool more: false
    function room() { return roomBox.currentIndex >= 0 && rooms.length ? rooms[roomBox.currentIndex].id : "" }
    function load(older) {
        if (room() === "") return
        const before = older && rows.length ? rows[rows.length - 1].id : 0
        panel.run("msgs.list", { channel: room(), before: before }, (ok, msg, r) => {
            if (!ok) { panel.say(msg, false); return }
            rows = older ? rows.concat(r) : r
            more = r.length >= 100
        })
    }
    onPanelChanged: if (panel) panel.run("rooms.list", {}, (ok, m, r) => { rooms = r; roomBox.currentIndex = r.length ? 0 : -1; load(false) })
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        RowLayout {
            Layout.fillWidth: true; spacing: 8
            Text { text: qsTr("Mesajlar"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
            ComboBox { id: roomBox; model: pg.rooms; textRole: "name"; implicitWidth: 220; onActivated: pg.load(false) }
            PrimaryButton { variant: "secondary"; text: qsTr("Yenile"); icon: "refresh"; onClicked: pg.load(false) }
            PrimaryButton { variant: "danger"; text: qsTr("Oda geçmişini temizle"); enabled: panel.isOwner && pg.room() !== ""
                onClicked: panel.sure({ title: qsTr("Oda geçmişini temizle"), confirmText: qsTr("Temizle"),
                    text: qsTr("Bu odanın TÜM mesajları ve odaya yüklenen dosyalar silinecek. Özel mesajlara dokunulmaz. Geri alınamaz.") },
                    () => panel.run("channel.clear", { channel: pg.room(), confirm: 1 }, (ok, msg) => { panel.say(msg, ok); pg.load(false) })) }
        }
        AdminTable {
            id: tbl
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.rows
            emptyText: qsTr("Mesaj yok")
            columns: [{ key: "ts", title: qsTr("Zaman"), w: 1.8, fmt: (v) => panel.fmtTime(v) }, { key: "user", title: qsTr("Kullanıcı"), w: 1.3 },
                      { key: "text", title: qsTr("Mesaj"), w: 5, fmt: (v, r) => r.deleted === "1" ? qsTr("(silinmiş)") : (v || (r.file ? "📎 " + r.file : "")) },
                      { key: "id", title: qsTr("No"), w: 0.8 }]
            onContext: m.popup()
        }
        RowLayout {
            Layout.fillWidth: true
            Text { Layout.fillWidth: true; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; text: qsTr("Sağ tık: mesajı sil. Mesajlar yeniden eskiye sıralıdır.") }
            PrimaryButton { variant: "ghost"; text: qsTr("Daha eski"); visible: pg.more; onClicked: pg.load(true) }
        }
    }
    AppMenu {
        id: m
        AppMenuItem { iconName: "trash"; text: qsTr("Mesajı sil"); danger: true
            onTriggered: { const r = tbl.currentRow; panel.sure({ title: qsTr("Mesajı sil"), confirmText: qsTr("Sil"), text: qsTr("%1 kullanıcısının mesajı herkes için silinecek.").arg(r.user) },
                () => panel.run("msg.delete", { channel: pg.room(), id: r.id }, (ok, msg) => { panel.say(msg, ok); pg.load(false) })) } }
    }
}
