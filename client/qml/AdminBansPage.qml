import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: pg
    property var panel
    property var rows: []
    function load() { panel.run("bans.list", {}, (ok, msg, r) => { if (ok) rows = r; else panel.say(msg, false) }) }
    onPanelChanged: if (panel) load()
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        Text { text: qsTr("Yasaklamalar"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
        AdminTable {
            id: tbl
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.rows
            emptyText: qsTr("Yasaklı kullanıcı yok")
            columns: [{ key: "name", title: qsTr("Kullanıcı"), w: 2 }, { key: "until", title: qsTr("Bitiş"), w: 2, fmt: (v) => v === "0" ? qsTr("kalıcı") : panel.fmtTime(v) },
                      { key: "reason", title: qsTr("Neden"), w: 3 }, { key: "by", title: qsTr("Yasaklayan"), w: 1.5 }, { key: "created", title: qsTr("Tarih"), w: 2, fmt: (v) => panel.fmtTime(v) }]
            onContext: m.popup()
        }
        Text { color: Theme.textMuted; font.pixelSize: Theme.fontSmall; text: qsTr("Sağ tık: yasağı kaldır. Yasak hem kullanıcı adına hem kayıtlı cihaza uygulanır.") }
    }
    AppMenu {
        id: m
        AppMenuItem { iconName: "check"; text: qsTr("Yasağı kaldır")
            onTriggered: panel.run("user.unban", { name: tbl.currentRow.name }, (ok, msg) => { panel.say(msg, ok); pg.load() }) }
    }
}
