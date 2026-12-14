import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Shared files (room files). Private message files are not listed/deletable; no path is taken from the client (server id only).
Item {
    id: pg
    property var panel
    property var rows: []
    property int total: 0
    property string summary: ""
    function load(append) {
        panel.run("files.list", { q: search.text, offset: append ? rows.length : 0, limit: 200 }, (ok, msg, r) => {
            if (!ok) { panel.say(msg, false); return }
            rows = append ? rows.concat(r) : r
            summary = msg
            total = Number((msg.split("·")[0].split(":")[1] || "0").trim())
        })
    }
    onPanelChanged: if (panel) load(false)
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        RowLayout {
            Layout.fillWidth: true; spacing: 8
            Text { text: qsTr("Dosyalar"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
            TextField { id: search; implicitWidth: 220; placeholderText: qsTr("Ad ya da yükleyen ara…"); color: Theme.text; onAccepted: pg.load(false)
                background: Rectangle { radius: 8; color: Theme.bg2; border.width: 1; border.color: search.activeFocus ? Theme.accent : Theme.border } }
            PrimaryButton { variant: "secondary"; text: qsTr("Ara"); onClicked: pg.load(false) }
            PrimaryButton { variant: "danger"; text: qsTr("Eskileri temizle…"); enabled: panel.isOwner
                onClicked: panel.ask({ title: qsTr("Eski dosyaları temizle"), text: qsTr("Belirtilen günden eski oda dosyaları silinir (özel mesaj dosyaları hariç). Geri alınamaz."), okText: qsTr("Sil"), danger: true,
                                       fields: [{ key: "days", label: qsTr("Kaç günden eski?"), value: "90" }] },
                    v => panel.sure({ title: qsTr("Emin misin?"), confirmText: qsTr("Evet, sil"), text: qsTr("%n günden eski tüm oda dosyaları silinecek.", "", Number(v.days)) },
                        () => panel.run("files.purge", { days: v.days, confirm: 1 }, (ok, msg) => { panel.say(msg, ok); pg.load(false) }))) }
        }
        AdminTable {
            id: tbl
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.rows
            columns: [{ key: "name", title: qsTr("Dosya"), w: 4 }, { key: "size", title: qsTr("Boyut"), w: 1, fmt: (v) => panel.fmtBytes(v) },
                      { key: "uploader", title: qsTr("Yükleyen"), w: 1.5 }, { key: "room", title: qsTr("Oda"), w: 1.2 },
                      { key: "ts", title: qsTr("Tarih"), w: 1.8, fmt: (v) => panel.fmtTime(v) }, { key: "id", title: qsTr("No"), w: 0.7 }]
            onContext: m.popup()
        }
        RowLayout {
            Layout.fillWidth: true
            Text { Layout.fillWidth: true; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; text: pg.summary }
            PrimaryButton { variant: "ghost"; text: qsTr("Daha fazla"); visible: pg.rows.length < pg.total; onClicked: pg.load(true) }
        }
    }
    AppMenu {
        id: m
        AppMenuItem { iconName: "trash"; text: qsTr("Dosyayı sil"); danger: true; enabled: panel.isOwner
            onTriggered: { const r = tbl.currentRow; panel.sure({ title: qsTr("Dosyayı sil"), confirmText: qsTr("Sil"), text: qsTr("\"%1\" sunucudan kalıcı olarak silinecek.").arg(r.name) },
                () => panel.run("file.delete", { id: r.id }, (ok, msg) => { panel.say(msg, ok); pg.load(false) })) } }
    }
}
