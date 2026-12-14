import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Roles and permissions: administrator accounts and their roles. CREATING an account and CHANGING a PASSWORD only from the terminal
// (telsiz-server --admin-add / --admin-passwd); the panel only changes the role and disables accounts.
Item {
    id: pg
    property var panel
    property var rows: []
    function load() { if (panel.isOwner) panel.run("admins.list", {}, (ok, msg, r) => { if (ok) rows = r; else panel.say(msg, false) }) }
    onPanelChanged: if (panel) load()
    function act(op, args) { panel.run(op, args, (ok, msg) => { panel.say(msg, ok); load() }) }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        Text { text: qsTr("Roller ve Yetkiler"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
        Rectangle {
            Layout.fillWidth: true; implicitHeight: info.implicitHeight + 24; radius: 10; color: Theme.bg2; border.width: 1; border.color: Theme.border
            Text { id: info; anchors.fill: parent; anchors.margins: 12; wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: Theme.fontBody; textFormat: Text.PlainText
                text: qsTr("Sahip (owner): tüm işlemler (ayarlar, odalar, dosya silme, hesap silme, yönetici rolleri).\nModeratör: kullanıcı çıkarma/taşıma/susturma/yasaklama, yayın durdurma, mesaj silme, listeleri görüntüleme.\nYönetici hesabı açma ve parola değiştirme yalnız sunucu terminalinden yapılır; bu panelden yapılamaz. Normal kullanıcı rolleri bu sürümde yoktur.") }
        }
        Text { visible: !panel.isOwner; text: qsTr("Yönetici hesaplarını yalnız sahip görebilir."); color: Theme.textMuted }
        AdminTable {
            id: tbl
            visible: panel.isOwner
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.rows
            columns: [{ key: "name", title: qsTr("Yönetici"), w: 2 }, { key: "role", title: qsTr("Rol"), w: 1 },
                      { key: "disabled", title: qsTr("Durum"), w: 1, fmt: (v) => v === "1" ? qsTr("devre dışı") : qsTr("etkin") },
                      { key: "online", title: qsTr("Oturum"), w: 1, fmt: (v) => v === "1" ? qsTr("açık") : "" },
                      { key: "changed", title: qsTr("Son değişiklik"), w: 2, fmt: (v) => panel.fmtTime(v) }]
            onContext: m.popup()
        }
    }
    AppMenu {
        id: m
        readonly property var r: tbl.currentRow
        AppMenuItem { iconName: "shield"; text: !!m.r && m.r.role === "owner" ? qsTr("Moderatör yap") : qsTr("Sahip yap")
            onTriggered: pg.act("admin.setrole", { name: m.r.name, role: m.r.role === "owner" ? "moderator" : "owner" }) }
        AppMenuItem { iconName: "lock"; text: !!m.r && m.r.disabled === "1" ? qsTr("Etkinleştir") : qsTr("Devre dışı bırak"); danger: !!m.r && m.r.disabled !== "1"
            onTriggered: pg.act("admin.disable", { name: m.r.name, on: m.r.disabled === "1" ? 0 : 1 }) }
    }
}
