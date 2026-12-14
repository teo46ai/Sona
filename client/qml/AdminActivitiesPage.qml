import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

// Activities / plugins. Three separate concepts: active SESSION (running now), installed PACKAGE (files on the server),
// stored DATA (persistent keys the package keeps on the server). Authorization and all validation on the server; this page only forwards
// requests and shows the server's real data (unknown field "—"). A new/updated package is installed disabled.
Item {
    id: pg
    property var panel
    property var rows: []
    property string info: ""
    property var staged: null           // verification stage on the server (act.staged)
    property string filter: "all"       // all | on | off
    property var detail: null
    readonly property var shown: rows.filter(r => filter === "all" || (filter === "on") === (r.allowed === "1"))

    function load() {
        panel.run("act.list", {}, (ok, msg, r) => { if (ok) { rows = r; info = msg } else panel.say(msg, false) })
        if (panel.isOwner) loadStaged()
    }
    function loadStaged() {
        panel.run("act.staged", {}, (ok, msg, r) => {
            staged = ok && r.length ? r[0] : null
            pollTimer.running = !!staged && staged.state === "validating"
        })
    }
    onPanelChanged: if (panel) load()

    function originText(o) { return o === "builtin" ? qsTr("varsayılan") : o === "uploaded" ? qsTr("panelden yüklendi") : qsTr("sunucu klasörü") }
    function orDash(v) { return v && v !== "" ? v : "—" }
    function startUpload(path) {
        const err = admin.uploadPackage(path)
        if (err !== "") panel.say(err, false)
        else panel.say(qsTr("Paket yükleniyor..."), true)
    }

    // Verification is polled only while running (bounded; no timer when idle)
    Timer { id: pollTimer; interval: 400; repeat: true; onTriggered: pg.loadStaged() }
    Connections {
        target: admin
        function onPackageUploaded() { panel.say(qsTr("Paket alındı, sunucuda doğrulanıyor..."), true); pg.loadStaged() }
        function onPackageUploadFailed(e) { panel.say(e, false) }
    }

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 18; spacing: 10
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text { text: qsTr("Etkinlikler"); color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold; Layout.fillWidth: true }
            Repeater {
                model: [{ k: "all", t: qsTr("Tümü") }, { k: "on", t: qsTr("Açık") }, { k: "off", t: qsTr("Kapalı") }]
                delegate: PrimaryButton { variant: pg.filter === modelData.k ? "secondary" : "ghost"; text: modelData.t; onClicked: pg.filter = modelData.k }
            }
            PrimaryButton {
                text: qsTr("Eklenti Yükle"); icon: "plus"
                visible: panel.isOwner
                enabled: admin.packageProgress < 0 && !(pg.staged && pg.staged.state === "validating")
                onClicked: uploadMenu.popup()
            }
            PrimaryButton { variant: "danger"; text: qsTr("Etkin oturumu durdur"); enabled: pg.info !== ""
                onClicked: panel.run("act.stop", {}, (ok, msg) => { panel.say(msg, ok); pg.load() }) }
        }
        Text { visible: pg.info !== ""; text: pg.info; color: Theme.warning; font.pixelSize: Theme.fontBody }

        // upload progress
        RowLayout {
            Layout.fillWidth: true
            visible: admin.packageProgress >= 0
            spacing: 10
            Text { text: qsTr("Yükleniyor"); color: Theme.textDim; font.pixelSize: Theme.fontBody }
            ProgressBar { Layout.fillWidth: true; from: 0; to: 1; value: Math.max(0, admin.packageProgress) }
            Text { text: Math.round(Math.max(0, admin.packageProgress) * 100) + "%"; color: Theme.textDim; font.pixelSize: Theme.fontBody }
            PrimaryButton { variant: "ghost"; text: qsTr("İptal"); onClicked: admin.cancelPackageUpload() }
        }

        // verification stage: summary and approval
        Rectangle {
            Layout.fillWidth: true
            visible: !!pg.staged
            implicitHeight: stCol.implicitHeight + 24
            radius: Theme.radius
            color: Theme.bg2
            border.width: 1
            border.color: pg.staged && pg.staged.state === "failed" ? Theme.danger : Theme.border
            ColumnLayout {
                id: stCol
                anchors.fill: parent; anchors.margins: 12; spacing: 6
                Text {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    color: pg.staged && pg.staged.state === "failed" ? Theme.danger : Theme.text
                    font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold
                    text: !pg.staged ? "" : pg.staged.state === "validating" ? qsTr("Paket sunucuda doğrulanıyor...")
                        : pg.staged.state === "failed" ? qsTr("Paket reddedildi: %1").arg(pg.staged.error)
                        : pg.staged.update === "1" ? qsTr("Güncelleme hazır: %1 (%2 → %3)").arg(pg.staged.name).arg(pg.orDash(pg.staged.old_label)).arg(pg.orDash(pg.staged.label))
                        : qsTr("Yeni paket hazır: %1").arg(pg.staged.name)
                }
                Text {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    visible: !!pg.staged && pg.staged.state === "ready"
                    color: Theme.textDim; font.pixelSize: Theme.fontSmall
                    text: !pg.staged ? "" : qsTr("Kimlik: %1 · Sürüm: %2 · Geliştirici: %3 · SDK api: %4 · %5 dosya, %6 · İçerik özeti: %7%8\nArşiv SHA-256: %9")
                        .arg(pg.staged.id).arg(pg.orDash(pg.staged.label)).arg(pg.orDash(pg.staged.author)).arg(pg.orDash(pg.staged.api))
                        .arg(pg.staged.files).arg(panel.fmtBytes(pg.staged.size)).arg(pg.staged.version)
                        .arg(pg.staged.update === "1" ? qsTr(" (eski: %1)").arg(pg.staged.old_version) : "").arg(pg.staged.archive_sha256)
                }
                Text {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    visible: !!pg.staged && pg.staged.state === "ready"
                    color: pg.staged && pg.staged.running === "1" ? Theme.warning : Theme.textMuted; font.pixelSize: Theme.fontSmall
                    text: pg.staged && pg.staged.running === "1"
                        ? qsTr("Bu etkinliğin oturumu sürüyor: güncellemeden önce oturumu durdurun.")
                        : qsTr("Kurulum kapalı olarak yapılır; kullanıcılara açmak ayrı bir adımdır. Kullanıcıların uygulaması yeni içerik özeti için yeniden güven onayı ister. Sunucu paketteki kodu çalıştırmaz.")
                }
                RowLayout {
                    spacing: 8
                    PrimaryButton {
                        visible: !!pg.staged && pg.staged.state === "ready"
                        text: pg.staged && pg.staged.update === "1" ? qsTr("Güncelle (kapalı)") : qsTr("Kur (kapalı)")
                        onClicked: { const st = pg.staged
                            panel.sure({ title: st.update === "1" ? qsTr("Paketi güncelle") : qsTr("Paketi kur"), confirmText: qsTr("Kur"),
                                         text: qsTr("\"%1\" (%2) sunucuya kurulacak ve kullanıcılara KAPALI başlayacak.").arg(st.name).arg(st.id) },
                                () => panel.run("act.install", { confirm: 1 }, (ok, msg) => { panel.say(msg, ok); pg.load() })) }
                    }
                    PrimaryButton {
                        visible: !!pg.staged && pg.staged.state !== "validating"
                        variant: "ghost"; text: pg.staged && pg.staged.state === "failed" ? qsTr("Kapat") : qsTr("Vazgeç")
                        onClicked: panel.run("act.discard", {}, (ok, msg) => { if (!ok) panel.say(msg, false); pg.loadStaged() })
                    }
                }
            }
        }

        AdminTable {
            id: tbl
            Layout.fillWidth: true; Layout.fillHeight: true
            rows: pg.shown
            emptyText: qsTr("Bu süzgeçte etkinlik yok")
            columns: [{ key: "name", title: qsTr("Etkinlik"), w: 2.2 },
                      { key: "label", title: qsTr("Sürüm"), w: 0.9, fmt: (v) => pg.orDash(v) },
                      { key: "author", title: qsTr("Geliştirici"), w: 1.2, fmt: (v) => pg.orDash(v) },
                      { key: "origin", title: qsTr("Kaynak"), w: 1.3, fmt: (v) => pg.originText(v) },
                      { key: "allowed", title: qsTr("Kullanıcılara"), w: 1, fmt: (v) => v === "1" ? qsTr("açık") : qsTr("kapalı") },
                      { key: "participants", title: qsTr("Oturum"), w: 0.9, fmt: (v) => Number(v) > 0 ? qsTr("● %n kişi", "", Number(v)) : "" },
                      { key: "size", title: qsTr("Paket"), w: 0.9, fmt: (v) => panel.fmtBytes(v) },
                      { key: "data_bytes", title: qsTr("Kayıtlı veri"), w: 1, fmt: (v) => panel.fmtBytes(v) }]
            onActivated: (r) => pg.detail = r
            onContext: m.popup()
        }
        Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: Theme.fontSmall
            text: qsTr("Çift tık: ayrıntılar. Sağ tık: aç/kapat, güncelle, kaldır, kayıtlı veriyi temizle. Varsayılanlar (Çizim, Sunum) kaldırılamaz; kapatılabilir. Sunucu klasörüne elle konan eski paketler panelden açılamaz.") }
    }

    AppMenu {
        id: uploadMenu
        AppMenuItem { iconName: "download"; text: qsTr("ZIP dosyası seç..."); onTriggered: zipDlg.open() }
        AppMenuItem { iconName: "folder"; text: qsTr("Paket klasörü seç..."); onTriggered: dirDlg.open() }
    }
    FileDialog {
        id: zipDlg
        title: qsTr("Eklenti paketi (.zip)")
        nameFilters: [qsTr("Etkinlik paketi (*.zip)")]
        onAccepted: pg.startUpload(selectedFile.toString())
    }
    FolderDialog {
        id: dirDlg
        title: qsTr("Eklenti paket klasörü (activity.conf içeren)")
        onAccepted: pg.startUpload(selectedFolder.toString())
    }

    AppMenu {
        id: m
        readonly property var r: tbl.currentRow
        AppMenuItem { iconName: "eye"; text: qsTr("Ayrıntılar"); enabled: !!m.r; onTriggered: pg.detail = m.r }
        AppMenuItem { iconName: "check"; text: !!m.r && m.r.allowed === "1" ? qsTr("Kullanıcılara kapat") : qsTr("Kullanıcılara aç")
            enabled: panel.isOwner && !!m.r && (m.r.allowed === "1" || m.r.trusted === "1")
            onTriggered: { const r = m.r; panel.run(r.allowed === "1" ? "act.disable" : "act.enable", { id: r.id }, (ok, msg) => { panel.say(msg, ok); pg.load() }) } }
        AppMenuItem { iconName: "refresh"; text: qsTr("Güncelle (yeni paket yükle)..."); enabled: panel.isOwner && admin.packageProgress < 0; onTriggered: uploadMenu.popup() }
        AppMenuItem { iconName: "trash"; text: qsTr("Paketi kaldır..."); danger: true
            enabled: panel.isOwner && !!m.r && m.r.origin !== "builtin" && m.r.active !== "1"
            onTriggered: { const r = m.r
                panel.sure({ title: qsTr("Paketi kaldır"), confirmText: qsTr("Kaldır"),
                             text: qsTr("\"%1\" paketi sunucudan kaldırılacak; yeni oturum açılamaz. Kayıtlı verisi KORUNUR (ayrıca silinebilir).").arg(r.name) },
                    () => panel.run("act.remove", { id: r.id, confirm: 1 }, (ok, msg) => { panel.say(msg, ok); pg.load() })) } }
        AppMenuItem { iconName: "trash"; text: qsTr("Kayıtlı veriyi temizle..."); danger: true; enabled: panel.isOwner && !!m.r
            onTriggered: { const r = tbl.currentRow; panel.sure({ title: qsTr("Etkinlik verisini temizle"), confirmText: qsTr("Temizle"), text: qsTr("\"%1\" etkinliğinin sunucuda saklanan verisi kalıcı olarak silinecek.").arg(r.name) },
                () => panel.run("act.cleardata", { id: r.id, confirm: 1 }, (ok, msg) => { panel.say(msg, ok); pg.load() })) } }
    }

    // Details
    Popup {
        id: detailPop
        parent: pg
        anchors.centerIn: parent
        width: Math.min(560, pg.width - 40)
        visible: !!pg.detail
        onClosed: pg.detail = null
        modal: true
        padding: 18
        background: Rectangle { radius: Theme.radiusLg; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
        contentItem: ColumnLayout {
            spacing: 6
            Text { text: pg.detail ? pg.detail.name : ""; color: Theme.text; font.pixelSize: Theme.fontHeading; font.weight: Font.Bold }
            Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: Theme.fontBody; text: pg.detail ? pg.orDash(pg.detail.description) : "" }
            Repeater {
                model: !pg.detail ? [] : [
                    [qsTr("Kimlik"), pg.detail.id], [qsTr("Sürüm"), pg.orDash(pg.detail.label)], [qsTr("Geliştirici"), pg.orDash(pg.detail.author)],
                    [qsTr("SDK api"), pg.orDash(pg.detail.api)], [qsTr("İçerik özeti"), pg.detail.version],
                    [qsTr("Dosyalar"), qsTr("%n dosya, %1", "", Number(pg.detail.files)).arg(panel.fmtBytes(pg.detail.size))],
                    [qsTr("Kaynak"), pg.originText(pg.detail.origin)], [qsTr("Güven"), pg.detail.trusted === "1" ? qsTr("panelden açılabilir") : qsTr("panelden açılamaz")],
                    [qsTr("Kullanıcılara"), pg.detail.allowed === "1" ? qsTr("açık") : qsTr("kapalı")],
                    [qsTr("Etkin oturum"), pg.detail.active === "1" ? qsTr("%1 katılımcı").arg(pg.detail.participants) : qsTr("yok")],
                    [qsTr("Kayıtlı veri"), panel.fmtBytes(pg.detail.data_bytes)],
                    [qsTr("Kurulum"), pg.detail.installed_at !== "" ? panel.fmtTime(pg.detail.installed_at) + " · " + pg.orDash(pg.detail.installed_by) : "—"]]
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    Text { text: modelData[0]; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; Layout.preferredWidth: 120 }
                    Text { text: modelData[1]; color: Theme.text; font.pixelSize: Theme.fontSmall; Layout.fillWidth: true; wrapMode: Text.WrapAnywhere }
                }
            }
            PrimaryButton { Layout.alignment: Qt.AlignRight; variant: "ghost"; text: qsTr("Kapat"); onClicked: detailPop.close() }
        }
    }
}
