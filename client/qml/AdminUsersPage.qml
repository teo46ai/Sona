import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: pg
    property var panel
    property var rows: []
    property int total: 0
    property var rooms: []
    readonly property var sel: tbl.currentRow
    function load(append) {
        panel.run("users.list", { q: search.text, sort: sortBox.currentValue, filter: filterBox.currentValue, offset: append ? rows.length : 0, limit: 200 }, (ok, msg, r) => {
            if (!ok) { panel.say(msg, false); return }
            rows = append ? rows.concat(r) : r
            total = Number((msg.split(":")[1] || "0").trim())
        })
    }
    onPanelChanged: if (panel) { load(false); panel.run("rooms.list", {}, (ok, m, r) => { rooms = r }) }
    function act(op, args, okText) { panel.run(op, args, (ok, msg) => { panel.say(msg || okText, ok); load(false) }) }
    function roomOptions() { return rooms.map(r => ({ text: r.name, value: r.id })) }

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        RowLayout {
            Layout.fillWidth: true; spacing: 8
            Text { text: qsTr("Kullanıcılar"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
            TextField { id: search; implicitWidth: 200; placeholderText: qsTr("Ara…"); color: Theme.text; onAccepted: pg.load(false)
                background: Rectangle { radius: 8; color: Theme.bg2; border.width: 1; border.color: search.activeFocus ? Theme.accent : Theme.border } }
            ComboBox { id: filterBox; textRole: "t"; valueRole: "v"; model: [{ t: qsTr("Tümü"), v: "" }, { t: qsTr("Çevrimiçi"), v: "online" }, { t: qsTr("Yasaklı"), v: "banned" }]; onActivated: pg.load(false) }
            ComboBox { id: sortBox; textRole: "t"; valueRole: "v"; model: [{ t: qsTr("Ada göre"), v: "name" }, { t: qsTr("Son görülme"), v: "seen" }, { t: qsTr("Oluşturulma"), v: "created" }]; onActivated: pg.load(false) }
            PrimaryButton { variant: "secondary"; text: qsTr("Ara"); onClicked: pg.load(false) }
        }
        AdminTable {
            id: tbl
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.rows
            columns: [
                { key: "name", title: qsTr("Kullanıcı"), w: 2 },
                { key: "online", title: qsTr("Durum"), w: 1, fmt: (v, r) => v === "1" ? "● " + qsTr("çevrimiçi") : "○" },
                { key: "room", title: qsTr("Oda"), w: 1.5 },
                { key: "id", title: qsTr("Kimlik"), w: 0.7 },
                { key: "created", title: qsTr("Oluşturulma"), w: 1.7, fmt: (v) => panel.fmtTime(v) },
                { key: "seen", title: qsTr("Son görülme"), w: 1.7, fmt: (v, r) => r.online === "1" ? qsTr("şimdi") : panel.fmtTime(v) },
                { key: "role", title: qsTr("Rol"), w: 1.2 },
                { key: "muted", title: qsTr("Notlar"), w: 1.3, fmt: (v, r) => [r.muted === "1" ? qsTr("susturulmuş") : "", r.banned === "1" ? qsTr("yasaklı") : "", r.streaming === "1" ? qsTr("yayında") : ""].filter(x => x).join(", ") }
            ]
            onContext: userMenu.popup()
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Gösterilen %1 / toplam %2 · sağ tık: işlemler").arg(pg.rows.length).arg(pg.total); color: Theme.textMuted; font.pixelSize: Theme.fontSmall; Layout.fillWidth: true }
            PrimaryButton { variant: "ghost"; text: qsTr("Daha fazla"); visible: pg.rows.length < pg.total; onClicked: pg.load(true) }
        }
    }
    AppMenu {
        id: userMenu
        readonly property var u: pg.sel
        readonly property bool online: !!u && u.online === "1"
        AppMenuItem { iconName: "hash"; text: qsTr("Başka odaya taşı…"); enabled: userMenu.online
            onTriggered: { const n = userMenu.u.name; panel.ask({ title: qsTr("Odaya taşı"), text: n, fields: [{ key: "channel", label: qsTr("Oda"), options: pg.roomOptions() }] }, v => pg.act("user.move", { name: n, channel: v.channel })) } }
        AppMenuItem { iconName: "micOff"; text: !!userMenu.u && userMenu.u.muted === "1" ? qsTr("Susturmayı kaldır") : qsTr("Sustur"); enabled: userMenu.online
            onTriggered: pg.act("user.mute", { name: userMenu.u.name, on: userMenu.u.muted === "1" ? 0 : 1 }) }
        AppMenuItem { iconName: "screenStop"; text: qsTr("Ekran paylaşımını durdur"); enabled: userMenu.online && userMenu.u.streaming === "1"
            onTriggered: pg.act("user.stopstream", { name: userMenu.u.name }) }
        AppMenuItem { iconName: "logout"; text: qsTr("Sunucudan çıkar"); enabled: userMenu.online
            onTriggered: { const n = userMenu.u.name; panel.sure({ title: qsTr("Kullanıcıyı çıkar"), confirmText: qsTr("Çıkar"), text: qsTr("%1 sunucudan atılacak (yeniden bağlanabilir).").arg(n) }, () => pg.act("user.kick", { name: n })) } }
        MenuSeparator { contentItem: Rectangle { implicitHeight: 1; color: Theme.border } }
        AppMenuItem { iconName: "lock"; text: qsTr("Yasakla…"); danger: true
            onTriggered: { const n = userMenu.u.name; panel.ask({ title: qsTr("Yasakla"), text: n, danger: true, okText: qsTr("Yasakla"), fields: [{ key: "minutes", label: qsTr("Süre (dakika; 0 = kalıcı)"), value: "0" }, { key: "reason", label: qsTr("Neden (isteğe bağlı)"), value: "" }] }, v => pg.act("user.ban", { name: n, minutes: v.minutes, reason: v.reason })) } }
        AppMenuItem { iconName: "image"; text: qsTr("Profil resmini sıfırla"); enabled: panel.isOwner
            onTriggered: { const n = userMenu.u.name; panel.sure({ title: qsTr("Profili sıfırla"), confirmText: qsTr("Sıfırla"), text: qsTr("%1 kullanıcısının avatarı ve arka planı kaldırılacak.").arg(n) }, () => pg.act("user.resetprofile", { name: n })) } }
        AppMenuItem { iconName: "refresh"; text: qsTr("Cihaz bağını sıfırla"); enabled: panel.isOwner
            onTriggered: { const n = userMenu.u.name; panel.sure({ title: qsTr("Cihaz bağını sıfırla"), confirmText: qsTr("Sıfırla"), text: qsTr("%1 adı bir sonraki bağlanan cihaza yeniden bağlanır.").arg(n) }, () => pg.act("user.resetdevice", { name: n })) } }
        AppMenuItem { iconName: "trash"; text: qsTr("Hesabı sil…"); danger: true; enabled: panel.isOwner
            onTriggered: { const n = userMenu.u.name; panel.sure({ title: qsTr("Hesabı sil"), confirmText: qsTr("Sil"), text: qsTr("\"%1\" hesabı kalıcı olarak silinecek (eski mesajlar 'bilinmeyen' görünür). Bu işlem geri alınamaz.").arg(n) }, () => pg.act("user.delete", { name: n, confirm: 1 })) } }
    }
}
