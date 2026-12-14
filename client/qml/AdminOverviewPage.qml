import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Overview: a single request only when the page opens / "Refresh" is pressed (no continuous polling). Unmeasured values are not shown.
Item {
    id: pg
    property var panel
    property var ov: ({})
    function refresh() {
        panel.run("overview", {}, (ok, msg, rows) => {
            if (!ok) { panel.say(msg, false); return }
            const m = {}
            for (const r of rows) m[r.key] = r.value
            ov = m
        })
    }
    onPanelChanged: if (panel) refresh()
    readonly property int tlsDays: ov.tls_not_after ? Math.floor((Date.parse(ov.tls_not_after) - Date.now()) / 86400000) : -9999

    component Card: Rectangle {
        property string title
        property alias content: col.data
        Layout.fillWidth: true
        implicitHeight: col.implicitHeight + 28
        radius: 12; color: Theme.bg2; border.width: 1; border.color: Theme.border
        ColumnLayout { id: col; anchors.fill: parent; anchors.margins: 14; spacing: 4
            Text { text: title; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold; font.letterSpacing: 0.6 } }
    }
    component Line: RowLayout {
        property string k
        property string v
        property color vc: Theme.text
        Layout.fillWidth: true
        Text { text: k; color: Theme.textDim; font.pixelSize: Theme.fontBody; Layout.fillWidth: true }
        Text { text: v === "" ? "—" : v; color: vc; font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold; textFormat: Text.PlainText }
    }

    ScrollView {
        anchors.fill: parent
        anchors.margins: 18
        contentWidth: availableWidth
        clip: true
        ColumnLayout {
            width: parent.width
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                Text { text: qsTr("Genel Bakış"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
                PrimaryButton { variant: "secondary"; text: qsTr("Yenile"); icon: "refresh"; onClicked: pg.refresh() }
            }
            GridLayout {
                Layout.fillWidth: true
                columns: 2; columnSpacing: 12; rowSpacing: 12
                Card { title: qsTr("SUNUCU")
                    content: [ Line { k: qsTr("Ad"); v: ov.server_name || "" }, Line { k: qsTr("Sürüm"); v: ov.version || "" },
                               Line { k: qsTr("Protokol"); v: ov.protocol ? "v" + ov.protocol : "" },
                               Line { k: qsTr("Çalışma süresi"); v: ov.uptime_s ? panel.fmtDur(ov.uptime_s) : "" } ] }
                Card { title: qsTr("KULLANICILAR VE ODALAR")
                    content: [ Line { k: qsTr("Çevrimiçi / kayıtlı"); v: (ov.users_online || "0") + " / " + (ov.accounts_total || "0") },
                               Line { k: qsTr("Oda sayısı"); v: ov.rooms || "" }, Line { k: qsTr("Sesli kullanıcı"); v: ov.voice_users || "" },
                               Line { k: qsTr("Aktif ekran paylaşımı"); v: ov.streams || "" } ] }
                Card { title: qsTr("DEPOLAMA")
                    content: [ Line { k: qsTr("Arka uç"); v: ov.storage_backend === "dosya" ? qsTr("dosya") : ov.storage_backend || "" },
                               Line { k: qsTr("Dosyalar"); v: ov.files_count ? ov.files_count + " · " + panel.fmtBytes(ov.files_bytes) + " / " + panel.fmtBytes(ov.files_quota_bytes) : "" },
                               Line { k: qsTr("Disk boş / toplam"); v: ov.disk_free_bytes ? panel.fmtBytes(ov.disk_free_bytes) + " / " + panel.fmtBytes(ov.disk_total_bytes) : "" } ] }
                Card { title: qsTr("TLS SERTİFİKASI")
                    content: [ Line { k: qsTr("Bitiş"); v: ov.tls_not_after || qsTr("okunamadı") },
                               Line { k: qsTr("Kalan"); v: tlsDays > -9999 ? (tlsDays < 0 ? qsTr("SÜRESİ DOLMUŞ") : tlsDays + qsTr(" gün")) : "";
                                      vc: tlsDays < 7 ? Theme.danger : tlsDays < 21 ? Theme.warning : Theme.success } ] }
                Card { title: qsTr("ETKİNLİK VE SUNUM")
                    content: [ Line { k: qsTr("Etkin etkinlik"); v: ov.activity_active || qsTr("yok") }, Line { k: qsTr("Sunum yalıtımı"); v: ov.convert_sandbox || "" } ] }
            }
        }
    }
}
