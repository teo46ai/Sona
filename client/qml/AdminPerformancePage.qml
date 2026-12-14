import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Server performance: polled every 3 s only while this page is visible (stops when the panel closes/page changes).
Item {
    id: pg
    property var panel
    property var ov: ({})
    function refresh() {
        panel.run("overview", {}, (ok, msg, rows) => {
            if (!ok) return
            const m = {}
            for (const r of rows) m[r.key] = r.value
            ov = m
        })
    }
    onPanelChanged: if (panel) refresh()
    Timer { running: pg.visible && pg.panel && pg.panel.visible; interval: 3000; repeat: true; onTriggered: pg.refresh() }
    component Metric: Rectangle {
        property string title
        property string value
        property string unit: ""
        Layout.fillWidth: true; implicitHeight: 90; radius: 12; color: Theme.bg2; border.width: 1; border.color: Theme.border
        Column { anchors.centerIn: parent; spacing: 4
            Text { anchors.horizontalCenter: parent.horizontalCenter; text: title; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; font.weight: Font.Bold }
            Text { anchors.horizontalCenter: parent.horizontalCenter; text: value === "" ? "—" : value + unit; color: Theme.text; font.pixelSize: 22; font.weight: Font.Bold } }
    }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 12
        Text { text: qsTr("Performans"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
        GridLayout {
            Layout.fillWidth: true; columns: 3; columnSpacing: 12; rowSpacing: 12
            Metric { title: qsTr("SUNUCU CPU"); value: ov.cpu_pct || ""; unit: " %" }
            Metric { title: qsTr("SUNUCU RAM"); value: ov.rss_kb ? (Number(ov.rss_kb) / 1024).toFixed(0) : ""; unit: " MB" }
            Metric { title: qsTr("ÇEVRİMİÇİ"); value: ov.users_online || "" }
            Metric { title: qsTr("UDP GİRİŞ"); value: ov.udp_in_kbps ? (Number(ov.udp_in_kbps) / 1000).toFixed(2) : ""; unit: " Mbps" }
            Metric { title: qsTr("UDP ÇIKIŞ"); value: ov.udp_out_kbps ? (Number(ov.udp_out_kbps) / 1000).toFixed(2) : ""; unit: " Mbps" }
            Metric { title: qsTr("SESLİ / YAYIN"); value: (ov.voice_users || "0") + " / " + (ov.streams || "0") }
            Metric { title: qsTr("UDP TOPLAM GİRİŞ"); value: ov.udp_in_total_bytes ? panel.fmtBytes(ov.udp_in_total_bytes) : "" }
            Metric { title: qsTr("UDP TOPLAM ÇIKIŞ"); value: ov.udp_out_total_bytes ? panel.fmtBytes(ov.udp_out_total_bytes) : "" }
            Metric { title: qsTr("ÇALIŞMA SÜRESİ"); value: ov.uptime_s ? panel.fmtDur(ov.uptime_s) : "" }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fontSmall
            text: qsTr("Değerler sunucu işleminin kendi sayaçlarıdır (CPU: önceki ölçümden bu yana). Sunucu makinesinin tamamı ya da ağ arayüzü ölçülmez. Panel kapalıyken sorgu yapılmaz.")
        }
        Item { Layout.fillHeight: true }
    }
}
