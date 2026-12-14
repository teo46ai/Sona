import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Action history: the bounded audit log on the server (passwords/tokens/private message content are never written).
Item {
    id: pg
    property var panel
    property var rows: []
    function load() { panel.run("audit.list", { limit: 300 }, (ok, msg, r) => { if (ok) rows = r; else panel.say(msg, false) }) }
    onPanelChanged: if (panel) load()
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("İşlem Geçmişi"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
            PrimaryButton { variant: "secondary"; text: qsTr("Yenile"); icon: "refresh"; onClicked: pg.load() }
        }
        AdminTable {
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.rows
            columns: [{ key: "ts", title: qsTr("Zaman"), w: 2, fmt: (v) => panel.fmtTime(v) }, { key: "admin", title: qsTr("Yönetici"), w: 1.2 },
                      { key: "op", title: qsTr("İşlem"), w: 1.5 }, { key: "target", title: qsTr("Hedef"), w: 1.5 },
                      { key: "result", title: qsTr("Sonuç"), w: 0.8 }, { key: "note", title: qsTr("Not"), w: 3 }, { key: "ip", title: qsTr("IP"), w: 1.3 }]
        }
        Text { color: Theme.textMuted; font.pixelSize: Theme.fontSmall; text: qsTr("Son 300 kayıt. Günlük sunucuda en çok ~1 MB tutulur (eskisi dönerek silinir).") }
    }
}
