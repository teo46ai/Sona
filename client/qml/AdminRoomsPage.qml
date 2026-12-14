import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Room management: create/edit uses the existing RoomEditDialog form (adminMode). Room capacity, password, access and
// permission settings do NOT exist in the server data model; not added (name, color, icon are the real supported fields).
Item {
    id: pg
    property var panel
    property var rows: []
    property int editId: 0
    function load() { panel.run("rooms.list", {}, (ok, msg, r) => { if (ok) rows = r; else panel.say(msg, false) }) }
    onPanelChanged: if (panel) load()
    function hex(n) { n = Number(n); return n ? "#" + ("000000" + (n & 0xFFFFFF).toString(16)).slice(-6) : "" }
    function colorNum(h) { return h ? String(parseInt(h.slice(1), 16)) : "0" }
    RoomEditDialog {
        id: dlg
        adminMode: true
        onSaved: (name, color, icon) => {
            const args = { name: name, color: pg.colorNum(color), icon: icon }
            if (pg.editId) args.id = pg.editId
            panel.run(pg.editId ? "room.update" : "room.create", args, (ok, msg) => { panel.say(msg, ok); pg.load() })
        }
    }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Odalar"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
            PrimaryButton { enabled: panel.isOwner; text: qsTr("Yeni oda"); icon: "plus"; onClicked: { pg.editId = 0; dlg.create() } }
        }
        AdminTable {
            id: tbl
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.rows
            columns: [{ key: "id", title: qsTr("Kimlik"), w: 0.6 }, { key: "name", title: qsTr("Ad"), w: 3 },
                      { key: "users", title: qsTr("Seste"), w: 0.8 }, { key: "icon", title: qsTr("Simge"), w: 1.4 },
                      { key: "color", title: qsTr("Renk"), w: 1, fmt: (v) => pg.hex(v) }]
            onContext: roomMenu.popup()
            onActivated: (r) => { if (panel.isOwner) { pg.editId = Number(r.id); dlg.edit(Number(r.id), r.name, pg.hex(r.color), r.icon) } }
        }
        Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fontSmall
               text: qsTr("Çift tık: düzenle · sağ tık: işlemler. Oda silinince seste olanlar odadan çıkarılır; mesaj kaydı arşivde kalır.") }
    }
    AppMenu {
        id: roomMenu
        AppMenuItem { iconName: "edit"; text: qsTr("Düzenle"); enabled: panel.isOwner
            onTriggered: { const r = tbl.currentRow; pg.editId = Number(r.id); dlg.edit(Number(r.id), r.name, pg.hex(r.color), r.icon) } }
        AppMenuItem { iconName: "trash"; text: qsTr("Odayı sil"); danger: true; enabled: panel.isOwner
            onTriggered: { const r = tbl.currentRow; panel.sure({ title: qsTr("Odayı sil"), confirmText: qsTr("Sil"), text: qsTr("\"%1\" odası silinecek; seste olanlar çıkarılır. Geri alınamaz.").arg(r.name) },
                () => panel.run("room.delete", { id: r.id, confirm: 1 }, (ok, msg) => { panel.say(msg, ok); pg.load() })) } }
    }
}
