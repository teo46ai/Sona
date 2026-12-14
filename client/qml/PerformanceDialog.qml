import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

// Performance and connection panel. Created only when opened (LazyPopup in Main.qml), released on close.
// While open PerfMonitor measures every 1 s and publishes the summary (no Timer in QML); on close the subscription (GPU included) is released.
// The measurement sections are OBSERVATION only. The "Adaptive engine" section only selects the mode and shows decisions; even in Active mode
// it does not change the user's persistent settings, only applies a temporary upper limit (default: Shadow, nothing applied).
Popup {
    id: dlg
    readonly property var pm: app.perf()
    property var s: ({})
    property bool details: false
    property bool attached: false
    // history (updated ≈1/s; only while the panel is open)
    property var hSys: []
    property var hNet: []
    property var hAud: []
    property var hVid: []
    property var hUi: []
    property var evs: []
    property var ad: ({})   // Adaptive Engine status (only while the panel is open; app.adaptiveStatus())
    property var hl: ({})   // Self-Healing status (only while the panel is open; app.healingStatus())
    property var rs: ({})   // Resource management status (only while the panel is open; app.resourceStatus())

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: 620
    height: Math.min(flick.contentHeight + padding * 2, (parent ? parent.height : 800) - 60)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle { color: Theme.modalDim }
    background: Rectangle { radius: Theme.radiusLg; color: Theme.bg2; border.width: 1; border.color: Theme.borderStrong }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.animFast } }

    function mval(m) { return (m && m.v !== null && m.v !== undefined) ? m.v : null }
    // Unmeasurable/passive value "—" (never 0)
    function num(m, d, unit) { const v = mval(m); return v === null ? "—" : v.toFixed(d) + (unit || "") }
    function healthText(h) {
        switch (h) {
        case "normal": return qsTr("Normal")
        case "busy": return qsTr("Yoğun")
        case "problem": return qsTr("Sorunlu")
        case "inactive": return qsTr("Pasif")
        default: return qsTr("Ölçülemiyor")
        }
    }
    function healthColor(h) {
        switch (h) {
        case "normal": return Theme.success
        case "busy": return Theme.warning
        case "problem": return Theme.danger
        default: return Theme.textMuted
        }
    }
    function connText(c) {
        switch (c) {
        case 0: return qsTr("Bağlı değil")
        case 1: return qsTr("Bağlanıyor")
        case 2: return qsTr("Bağlı")
        case 3: return qsTr("Yeniden bağlanıyor")
        default: return qsTr("Bilinmiyor")
        }
    }
    function domainText(d) {
        return { system: qsTr("Sistem"), network: qsTr("Ağ"), audio: qsTr("Ses"), video: qsTr("Görüntü"), ui: qsTr("Arayüz") }[d] || d
    }
    // Reason of a state change (interface events): triggering metric, measured value and threshold
    function evReason(e) {
        if (!e.metric) return ""
        const name = e.metric === "ui_main_block_ms" ? qsTr("ana iş parçacığı bloğu") : qsTr("render maliyeti p95")
        return " (" + name + " " + Math.round(e.measured) + " ms ≥ " + Math.round(e.threshold) + " ms, " + e.elevatedSamples + "/" + e.validSamples + ")"
    }
    function evText(e) {
        const d = domainText(e.domain)
        switch (e.code) {
        case "health_busy": return qsTr("%1 yoğun").arg(d) + evReason(e)
        case "health_problem": return qsTr("%1 sorunlu").arg(d) + evReason(e)
        case "health_recovered": return qsTr("%1 normale döndü").arg(d)
        case "reconnect_attempt": return qsTr("Yeniden bağlanma denendi (#%1)").arg(e.value)
        case "device_lost": return qsTr("Ses cihazı kayboldu")
        case "device_recovered": return qsTr("Ses cihazı yeniden açıldı")
        case "mic_missing": return qsTr("Seçili mikrofon bulunamadı")
        case "decoder_stalled": return qsTr("Görüntü çözücü ilerlemiyor")
        case "ui_block": return qsTr("Arayüz %1 ms takıldı").arg(Math.round(e.value))
        default: return e.code
        }
    }
    // Adaptive Engine reason/metric/phase texts (codes: AdaptivePolicy.h)
    function adReasonText(d) {
        switch (d.reason) {
        case 3: return qsTr("kodlayıcı aşırı yük")
        case 4: return qsTr("ses baskısı")
        case 5: return qsTr("GPU kodlama doygun")
        case 6: return qsTr("koşullar düzeldi")
        case 7: return qsTr("tavan uygulanamadı")
        case 8: return qsTr("yeni oturum")
        case 9: return qsTr("mod değişti")
        case 2: return qsTr("ölçüm yetersiz")
        default: return ""
        }
    }
    function adMetricText(d) {
        const n = [ "", qsTr("kodlama p95 / kare bütçesi"), qsTr("düşen kare/sn"), qsTr("yakalama→gönderim / bütçe"), qsTr("pacer gecikmesi / bütçe"),
                    qsTr("GPU kodlama %"), qsTr("ses aşımı/sn"), qsTr("ses aksaması/sn"), qsTr("DSP bütçesi %") ][d.metric] || ""
        return n === "" ? "" : " (" + n + " " + d.measured.toFixed(2) + " > " + d.threshold.toFixed(2) + ", " + d.sustained + " sn)"
    }
    function adDecisionText(d) {
        const lvl = d.from + "→" + d.to
        const lim = (d.ceilKbps > 0 ? Math.round(d.ceilKbps / 1000) + " Mbps" : "") + (d.ceilFps > 0 ? " · " + d.ceilFps + " fps" : "")
        switch (d.action) {
        case 1: return qsTr("Kalite sınırı düşürüldü %1 %2: %3").arg(lvl).arg(lim).arg(adReasonText(d)) + adMetricText(d)
        case 2: return qsTr("Kalite sınırı gevşetildi %1: %2").arg(lvl).arg(adReasonText(d))
        case 3: return qsTr("Karar uygulanamadı, geri alındı")
        case 4: return qsTr("Sıfırlandı: %1").arg(adReasonText(d))
        case 5: return qsTr("Ölçüm yetersiz")
        case 6: return qsTr("Ölçüm yeniden yeterli")
        default: return ""
        }
    }
    function adStateText(a) {
        if (a.mode === 0) return qsTr("Kapalı")
        if (!a.streaming) return qsTr("Yayın yok")
        if (a.insufficient) return qsTr("Ölçüm yetersiz")
        switch (a.phase) {
        case 2: return qsTr("Isınıyor")
        case 4: return qsTr("Şüpheli (doğrulanıyor)")
        case 5: return qsTr("Sınırlı")
        case 6: return qsTr("Düzelme doğrulanıyor")
        default: return qsTr("Normal")
        }
    }
    // Self-Healing (codes: RecoveryPolicy.h): fault kind / phase / event / block reason
    function hlFaultText(f) {
        return [ "", qsTr("ses cihazı açık değil"), qsTr("ses akışı durdu"), qsTr("UDP medya alımı ölü"),
                 qsTr("kodlayıcı hatası"), qsTr("çözücü ilerlemiyor") ][f] || ""
    }
    function hlPhaseText(p) {
        return [ "", qsTr("Sağlıklı"), qsTr("Şüpheli (doğrulanıyor)"), qsTr("Kurtarma doğrulanıyor"), qsTr("Bekleme"),
                 qsTr("Durduruldu (kullanıcı müdahalesi gerekiyor)") ][p] || ""
    }
    function hlEventText(e) {
        const f = hlFaultText(e.fault)
        switch (e.ev) {
        case 1: return qsTr("Şüphe: %1").arg(f)
        case 2: return qsTr("Geçici, düzeldi: %1").arg(f)
        case 3: return qsTr("Gölge: müdahale edilirdi (%1)").arg(f)
        case 4: return qsTr("Müdahale %1. deneme: %2").arg(e.attempt).arg(f)
        case 5: return qsTr("Kurtarma başarılı: %1 (%2 ms)").arg(f).arg(e.durationMs)
        case 6: return qsTr("Kurtarma başarısız: %1 (%2 ms)").arg(f).arg(e.durationMs)
        case 7: return qsTr("İptal edildi: %1").arg(f)
        case 8: return qsTr("Ertelendi (mevcut yeniden bağlanma sürüyor): %1").arg(f)
        case 9: return qsTr("Otomatik müdahale durduruldu: %1 · %2").arg(f)
                          .arg([ "", qsTr("deneme sınırı"), qsTr("bütçe doldu"), qsTr("kullanıcı eylemi gerekli") ][e.why] || "")
        case 10: return qsTr("Bütçe yenilendi: %1").arg(f)
        default: return ""
        }
    }
    function refresh() {
        ad = app.adaptiveStatus()
        hl = app.healingStatus()
        rs = app.resourceStatus()
        s = pm.summary
        hSys = pm.history("sysCpu")
        hNet = pm.history("rttMs")
        hAud = pm.history("dspBudget")
        hVid = pm.history("rxFps")
        hUi = pm.history("uiFrameP95Ms")
        evs = pm.events()
    }
    function copyReport() {
        app.copyText(pm.diagnosticsJson())
        app.toast(qsTr("Tanılama raporu panoya kopyalandı (kişisel veri içermez)"), false)
    }

    onAboutToShow: {
        pm.setDetailed(details)
        if (!attached) { attached = true; pm.attach() }
        refresh()
    }
    onDetailsChanged: if (attached) pm.setDetailed(details)
    onClosed: {
        if (attached) { attached = false; pm.detach() }
        s = ({}); hSys = []; hNet = []; hAud = []; hVid = []; hUi = []; evs = []; ad = ({}); rs = ({})
    }
    Component.onDestruction: if (attached) pm.detach()
    Connections {
        target: dlg.pm
        enabled: dlg.visible
        function onSummaryChanged() { dlg.refresh() }
    }

    FileDialog {
        id: saveDlg
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("JSON dosyası (*.json)")]
        currentFile: "file:///sona-tanilama.json"
        onAccepted: app.toast(dlg.pm.saveDiagnostics(selectedFile) ? qsTr("Tanılama raporu kaydedildi") : qsTr("Rapor kaydedilemedi"), false)
    }

    // ---- small components
    component KV: RowLayout {
        property string k
        property string v
        Layout.fillWidth: true
        spacing: Theme.sp2
        Text { text: parent.k; color: Theme.textMuted; font.pixelSize: Theme.fontSmall; Layout.fillWidth: true; elide: Text.ElideRight }
        Text { text: parent.v; color: Theme.textDim; font.pixelSize: Theme.fontSmall; horizontalAlignment: Text.AlignRight }
    }
    component Section: Rectangle {
        id: sec
        property string title
        property string health: "unmeasured"
        property string line
        property var hist: []
        property real maxHint: 100
        property Component detail
        Layout.fillWidth: true
        implicitHeight: secCol.implicitHeight + Theme.sp3 * 2
        radius: Theme.radiusMd
        color: Theme.bg3
        border.width: 1
        border.color: Theme.border
        ColumnLayout {
            id: secCol
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.sp3 }
            spacing: Theme.sp2
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.sp2
                Rectangle { width: 10; height: 10; radius: 5; color: dlg.healthColor(sec.health) }
                Text { text: sec.title; color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.Bold }
                Text { text: dlg.healthText(sec.health); color: dlg.healthColor(sec.health); font.pixelSize: Theme.fontCaption }
                Item { Layout.fillWidth: true }
            }
            Text {
                Layout.fillWidth: true
                text: sec.line
                color: Theme.textDim
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
            }
            Sparkline {
                Layout.fillWidth: true
                Layout.preferredHeight: 28
                values: sec.hist
                lineColor: dlg.healthColor(sec.health)
                maxHint: sec.maxHint
                visible: sec.hist.length > 1
            }
            Loader {
                Layout.fillWidth: true
                active: dlg.details && sec.detail !== null
                visible: active
                sourceComponent: sec.detail
            }
        }
    }

    contentItem: Flickable {
        id: flick
        clip: true
        contentWidth: width
        contentHeight: col.implicitHeight + Theme.sp4 * 2
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ThinScrollBar {}
        ColumnLayout {
            id: col
            x: Theme.sp4
            y: Theme.sp4
            width: flick.width - Theme.sp4 * 2
            spacing: Theme.sp3

            // The title on its own line; buttons inside a Flow (wraps to the next line in narrow width/long translations, no overflow or overlap)
            Text {
                text: qsTr("Performans ve bağlantı")
                color: Theme.text
                font.pixelSize: Theme.fontHeading
                font.weight: Font.Bold
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Flow {
                id: hdrBtns
                objectName: "perfHeaderButtons"
                Layout.fillWidth: true
                spacing: Theme.sp2
                PrimaryButton { variant: "ghost"; text: dlg.details ? qsTr("Ayrıntıları gizle") : qsTr("Ayrıntılar"); onClicked: dlg.details = !dlg.details }
                PrimaryButton { variant: "ghost"; text: qsTr("Kopyala"); onClicked: dlg.copyReport() }
                PrimaryButton { variant: "ghost"; text: qsTr("JSON kaydet"); onClicked: saveDlg.open() }
                PrimaryButton { variant: "ghost"; text: qsTr("Kapat"); onClicked: dlg.close() }
            }

            Section {
                title: qsTr("Sistem")
                health: dlg.s.health ? dlg.s.health.system : "unmeasured"
                line: qsTr("Sona CPU %1 · sistem CPU %2 · Sona RAM %3 · sistem RAM %4")
                      .arg(dlg.num(dlg.s.procCpu, 1, "%")).arg(dlg.num(dlg.s.sysCpu, 0, "%"))
                      .arg(dlg.num(dlg.s.workingSet, 0, " MB")).arg(dlg.num(dlg.s.ramPct, 0, "%"))
                      + (dlg.mval(dlg.s.gpuProc3D) !== null ? qsTr(" · Sona GPU 3D %1").arg(dlg.num(dlg.s.gpuProc3D, 0, "%")) : "")
                hist: dlg.hSys
                detail: Component {
                    ColumnLayout {
                        spacing: 2
                        KV { k: qsTr("Sona CPU (tek çekirdek eşdeğeri; çok iş parçacığında %100'ü aşabilir)"); v: dlg.num(dlg.s.procCpu, 1, "%") }
                        KV { k: qsTr("Sistem CPU (%1 mantıksal çekirdek)").arg(dlg.s.logicalCpus); v: dlg.num(dlg.s.sysCpu, 1, "%") }
                        KV { k: qsTr("Sona working set / private bytes"); v: dlg.num(dlg.s.workingSet, 1, " MB") + " / " + dlg.num(dlg.s.privateMB, 1, " MB") }
                        KV { k: qsTr("Sistem RAM kullanımı / boş"); v: dlg.num(dlg.s.ramPct, 0, "%") + " / " + dlg.num(dlg.s.ramAvail, 0, " MB") }
                        KV { k: qsTr("Güç"); v: dlg.mval(dlg.s.onAc) === null ? "—" : (dlg.s.onAc.v > 0.5 ? qsTr("şebeke") : qsTr("pil")) + (dlg.mval(dlg.s.battery) !== null ? " · " + dlg.num(dlg.s.battery, 0, "%") : "") }
                        KV { k: qsTr("Sona GPU: 3D / Copy / Video kodlama / Video çözme"); v: dlg.num(dlg.s.gpuProc3D, 0, "%") + " / " + dlg.num(dlg.s.gpuProcCopy, 0, "%") + " / " + dlg.num(dlg.s.gpuProcEncode, 0, "%") + " / " + dlg.num(dlg.s.gpuProcDecode, 0, "%") }
                        KV { k: qsTr("Sistem geneli GPU (en yoğun motor)"); v: dlg.num(dlg.s.gpuSys3D, 0, "%") + " / " + dlg.num(dlg.s.gpuSysCopy, 0, "%") + " / " + dlg.num(dlg.s.gpuSysEncode, 0, "%") + " / " + dlg.num(dlg.s.gpuSysDecode, 0, "%") }
                        KV { k: qsTr("Sona VRAM yerel / paylaşılan"); v: dlg.num(dlg.s.vramLocal, 0, " MB") + " / " + dlg.num(dlg.s.vramShared, 0, " MB") }
                    }
                }
            }

            Section {
                title: qsTr("Ağ ve bağlantı")
                health: dlg.s.health ? dlg.s.health.network : "unmeasured"
                line: dlg.connText(dlg.s.connState)
                      + (dlg.mval(dlg.s.rtt) !== null ? qsTr(" · RTT %1").arg(dlg.num(dlg.s.rtt, 0, " ms")) : "")
                      + (dlg.mval(dlg.s.pingLoss) !== null ? qsTr(" · UDP ping kaybı %1").arg(dlg.num(dlg.s.pingLoss, 0, "%")) : "")
                      + (dlg.mval(dlg.s.udpTx) !== null ? qsTr(" · ↑ %1 ↓ %2 kbps").arg(dlg.num(dlg.s.udpTx, 0)).arg(dlg.num(dlg.s.udpRx, 0)) : "")
                hist: dlg.hNet
                maxHint: 150
                detail: Component {
                    ColumnLayout {
                        spacing: 2
                        KV { k: qsTr("UDP ses yolu"); v: dlg.mval(dlg.s.udpOk) === null ? "—" : (dlg.s.udpOk.v > 0.5 ? qsTr("onaylandı") : qsTr("bekleniyor")) }
                        KV { k: qsTr("RTT / RTT değişimi (ses jitter'ı değildir)"); v: dlg.num(dlg.s.rtt, 0, " ms") + " / " + dlg.num(dlg.s.rttVar, 1, " ms") }
                        KV { k: qsTr("UDP ping kaybı (medya paketi kaybı değildir)"); v: dlg.num(dlg.s.pingLoss, 0, "%") }
                        KV { k: qsTr("UDP gönderim / alım"); v: dlg.num(dlg.s.udpTx, 0, " kbps") + " (" + dlg.num(dlg.s.udpTxPps, 0, " pkt/s") + ") / " + dlg.num(dlg.s.udpRx, 0, " kbps") + " (" + dlg.num(dlg.s.udpRxPps, 0, " pkt/s") + ")" }
                        KV { k: qsTr("TCP kontrol gönderim / alım"); v: dlg.num(dlg.s.tcpTx, 1, " kbps") + " / " + dlg.num(dlg.s.tcpRx, 1, " kbps") }
                        KV { k: qsTr("Dosya yükleme / indirme"); v: dlg.num(dlg.s.fileUp, 0, " kbps") + " / " + dlg.num(dlg.s.fileDown, 0, " kbps") }
                        KV { k: qsTr("Gönderim hatası"); v: dlg.num(dlg.s.sendFail, 1, " /sn") }
                        KV { k: qsTr("Yeniden bağlanma denemesi (oturum)"); v: String(dlg.s.reconnects) }
                    }
                }
            }

            Section {
                title: qsTr("Ses motoru")
                health: dlg.s.health ? dlg.s.health.audio : "unmeasured"
                line: dlg.mval(dlg.s.audioActive) !== null && dlg.s.audioActive.v < 0.5
                      ? qsTr("Ses kanalında değil")
                      : qsTr("DSP bütçesi %1 · %2 konuşmacı · gönderim %3 kbps · jitter tamponu %4")
                            .arg(dlg.num(dlg.s.dspBudget, 0, "%")).arg(dlg.s.speakers).arg(dlg.num(dlg.s.audioTx, 0))
                            .arg(dlg.num(dlg.s.jbDelayP95, 0, " ms"))
                hist: dlg.hAud
                detail: Component {
                    ColumnLayout {
                        spacing: 2
                        KV { k: qsTr("Yakalama geri çağrısı p50 / p95 / p99"); v: dlg.num(dlg.s.capP50, 0) + " / " + dlg.num(dlg.s.capP95, 0) + " / " + dlg.num(dlg.s.capP99, 0) + " µs" }
                        KV { k: qsTr("Çalma geri çağrısı p50 / p95 / p99"); v: dlg.num(dlg.s.playP50, 0) + " / " + dlg.num(dlg.s.playP95, 0) + " / " + dlg.num(dlg.s.playP99, 0) + " µs" }
                        KV { k: qsTr("DSP işleme p95 (10 ms bütçe)"); v: dlg.num(dlg.s.dspP95, 0, " µs") + " · " + dlg.num(dlg.s.dspBudget, 0, "%") }
                        KV { k: qsTr("Alım → çalma gecikmesi p95"); v: dlg.num(dlg.s.jbDelayP95, 1, " ms") }
                        KV { k: qsTr("Aksama (bütçe aşımı + taşma + PLC)"); v: dlg.num(dlg.s.glitch, 2, " /sn") }
                        KV { k: qsTr("Kayıp / geç / PLC / FEC ile kurtarılan"); v: dlg.num(dlg.s.jbLost, 1) + " / " + dlg.num(dlg.s.jbLate, 1) + " / " + dlg.num(dlg.s.jbPlc, 1) + " / " + dlg.num(dlg.s.jbFec, 1) + " /sn" }
                        KV { k: qsTr("Cihaz kaybı / kurtarma"); v: String(dlg.s.deviceLost) + " / " + String(dlg.s.deviceRecovered) }
                        KV { k: qsTr("Profil · bitrate"); v: [qsTr("normal"), qsTr("müzik"), qsTr("düşük gecikme")][dlg.s.audioProfile] + " · " + dlg.s.audioBitrate + " kbps" + (dlg.s.audioFec ? " · FEC" : "") }
                        KV { k: qsTr("AEC / gürültü bastırma"); v: (dlg.s.aec ? qsTr("açık") : qsTr("kapalı")) + " / " + (dlg.s.ns ? qsTr("açık") : qsTr("kapalı")) }
                        KV { k: qsTr("Mikrofon"); v: dlg.s.inputMissing ? qsTr("seçili cihaz yok") : (dlg.s.micMuted ? qsTr("susturuldu") : qsTr("açık")) }
                    }
                }
            }

            Section {
                title: qsTr("Görüntü motoru")
                health: dlg.s.health ? dlg.s.health.video : "unmeasured"
                line: {
                    const tx = dlg.mval(dlg.s.vtxActive) !== null && dlg.s.vtxActive.v > 0.5
                    const nrx = dlg.s.rx ? dlg.s.rx.length : 0
                    if (!tx && nrx === 0) return qsTr("Yayın yok")
                    let t = ""
                    if (tx) t += qsTr("Yayın %1×%2 · %3 fps · %4 kbps").arg(dlg.s.vtxW).arg(dlg.s.vtxH)
                                 .arg(dlg.num(dlg.s.vtxFps, 0)).arg(dlg.num(dlg.s.vtxKbps, 0))
                    if (nrx > 0) t += (t !== "" ? " · " : "") + qsTr("%n yayın izleniyor", "", nrx)
                    return t
                }
                hist: dlg.hVid
                maxHint: 30
                detail: Component {
                    ColumnLayout {
                        spacing: 2
                        KV { k: qsTr("Gönderim: kodlayıcı / yakalama"); v: (dlg.s.vtxEncoder || "—") + " / " + (dlg.s.vtxCapture || "—") + (dlg.s.vtxGpuPath ? qsTr(" · GPU yolu") : "") }
                        KV { k: qsTr("Hedef / gerçek fps"); v: dlg.num(dlg.s.vtxFpsTarget, 0) + " / " + dlg.num(dlg.s.vtxFps, 1) }
                        KV { k: qsTr("Hedef / gerçek bit hızı"); v: dlg.num(dlg.s.vtxKbpsTarget, 0) + " / " + dlg.num(dlg.s.vtxKbps, 0) + " kbps" }
                        KV { k: qsTr("Kodlama p95 / p99"); v: dlg.num(dlg.s.vtxEncodeP95, 0) + " / " + dlg.num(dlg.s.vtxEncodeP99, 0) + " µs" }
                        KV { k: qsTr("Yerel hat (yakalama → gönderim kuyruğu) p95 / p99"); v: dlg.num(dlg.s.vtxC2sP95, 0) + " / " + dlg.num(dlg.s.vtxC2sP99, 0) + " µs" }
                        KV { k: qsTr("Düşen kare / anahtar kare"); v: dlg.num(dlg.s.vtxDropped, 1, " /sn") + " / " + dlg.num(dlg.s.vtxKeyframes, 1, " /sn") }
                        Repeater {
                            model: dlg.s.rx ? dlg.s.rx.length : 0
                            delegate: ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                readonly property var r: dlg.s.rx[index]
                                Text { text: qsTr("İzlenen yayın %1").arg(index + 1); color: Theme.text; font.pixelSize: Theme.fontCaption; font.weight: Font.Bold; Layout.topMargin: Theme.sp1 }
                                KV { k: qsTr("Çözünürlük · çözücü"); v: r.w + "×" + r.h + " · " + (r.hw === 1 ? qsTr("donanım") : (r.hw === 0 ? qsTr("yazılım") : "—")) }
                                KV { k: qsTr("fps / bit hızı"); v: dlg.num(r.fps, 1) + " / " + dlg.num(r.kbps, 0, " kbps") }
                                KV { k: qsTr("Çözme p95 / p99 · kuyruk bekleme p95"); v: dlg.num(r.decodeP95, 0) + " / " + dlg.num(r.decodeP99, 0) + " µs · " + dlg.num(r.queueWaitP95, 0, " µs") }
                                KV { k: qsTr("Düşen / NACK / RTX / FEC / geç parça"); v: dlg.num(r.dropped, 1) + " / " + dlg.num(r.nack, 1) + " / " + dlg.num(r.rtx, 1) + " / " + dlg.num(r.fec, 1) + " / " + dlg.num(r.late, 1) + " /sn" }
                                KV { k: qsTr("Çözücü ilerliyor mu"); v: dlg.mval(r.stalled) === null ? "—" : (r.stalled.v > 0.5 ? qsTr("hayır (veri geliyor, kare çözülmüyor)") : qsTr("evet")) }
                            }
                        }
                    }
                }
            }

            Section {
                title: qsTr("Arayüz")
                health: dlg.s.health ? dlg.s.health.ui : "unmeasured"
                line: dlg.mval(dlg.s.uiVisible) !== null && dlg.s.uiVisible.v < 0.5
                      ? qsTr("Pencere gizli — kare ölçümü yok")
                      : (dlg.mval(dlg.s.uiIdle) !== null && dlg.s.uiIdle.v > 0.5
                         ? qsTr("Boşta (arayüz yalnızca değişimde çizer) · render p95 %1 · en uzun takılma %2")
                               .arg(dlg.num(dlg.s.uiRenderP95, 1, " ms")).arg(dlg.num(dlg.s.uiBusyMax, 0, " ms"))
                         : qsTr("Aktif · kare aralığı p95 %1 · render p95 %2 · en uzun takılma %3")
                               .arg(dlg.num(dlg.s.uiFrameP95, 1, " ms")).arg(dlg.num(dlg.s.uiRenderP95, 1, " ms"))
                               .arg(dlg.num(dlg.s.uiBusyMax, 0, " ms")))
                hist: dlg.hUi
                maxHint: 33
                detail: Component {
                    ColumnLayout {
                        spacing: 2
                        KV { k: qsTr("Durum / aktif kare/sn / boşta bekleme boşluğu/sn"); v: (dlg.mval(dlg.s.uiIdle) === null ? "—" : (dlg.s.uiIdle.v > 0.5 ? qsTr("boşta") : qsTr("aktif"))) + " / " + dlg.num(dlg.s.uiActiveFps, 0) + " / " + dlg.num(dlg.s.uiIdleGaps, 1) }
                        KV { k: qsTr("Aktif kare aralığı p50 / p95 / p99 (boşta bekleme hariç; tanılama)"); v: dlg.num(dlg.s.uiFrameP50, 1) + " / " + dlg.num(dlg.s.uiFrameP95, 1) + " / " + dlg.num(dlg.s.uiFrameP99, 1) + " ms" }
                        KV { k: qsTr("Render süresi p95"); v: dlg.num(dlg.s.uiRenderP95, 1, " ms") }
                        KV { k: qsTr("Kare/sn · uzun kare (>33 ms)/sn"); v: dlg.num(dlg.s.uiFps, 0) + " · " + dlg.num(dlg.s.uiLongFrames, 1) }
                        KV { k: qsTr("En uzun ana iş parçacığı bloğu"); v: dlg.num(dlg.s.uiBusyMax, 1, " ms") }
                        KV { k: qsTr("Bloklar >50 ms / >100 ms (aralıkta)"); v: dlg.num(dlg.s.uiBlocks50, 0) + " / " + dlg.num(dlg.s.uiBlocks100, 0) }
                        KV { k: qsTr("İzleyici maliyeti (önceki ölçüm)"); v: dlg.num(dlg.s.monitorCost, 0, " µs") }
                    }
                }
            }

            // Adaptive engine (decision layer): the existing network adaptation works unchanged; the engine only proposes/applies a temporary upper limit
            Rectangle {
                objectName: "perfAdaptive"
                Layout.fillWidth: true
                implicitHeight: adCol.implicitHeight + Theme.sp3 * 2
                radius: Theme.radiusMd
                color: Theme.bg3
                border.width: 1
                border.color: Theme.border
                ColumnLayout {
                    id: adCol
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.sp3 }
                    spacing: 4
                    Text { text: qsTr("Uyarlamalı motor"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.Bold }
                    Flow {
                        Layout.fillWidth: true
                        spacing: Theme.sp2
                        PrimaryButton { variant: dlg.ad.mode === 0 ? "primary" : "ghost"; text: qsTr("Kapalı"); enabled: !dlg.ad.forced; onClicked: { app.setAdaptiveMode(0); dlg.refresh() } }
                        PrimaryButton { variant: dlg.ad.mode === 1 ? "primary" : "ghost"; text: qsTr("Gölge (yalnızca kayıt)"); enabled: !dlg.ad.forced; onClicked: { app.setAdaptiveMode(1); dlg.refresh() } }
                        PrimaryButton { variant: dlg.ad.mode === 2 ? "primary" : "ghost"; text: qsTr("Aktif (deneysel)"); enabled: !dlg.ad.forced; onClicked: { app.setAdaptiveMode(2); dlg.refresh() } }
                    }
                    KV { k: qsTr("Durum"); v: dlg.adStateText(dlg.ad) + (dlg.ad.suppressed ? qsTr(" · uygulanamadığı için bu oturumda gölge") : "") + (dlg.ad.forced ? qsTr(" · ortam değişkeniyle sabit") : "") }
                    KV {
                        visible: !!dlg.ad.streaming
                        k: qsTr("Kullanıcı hedefi")
                        v: Math.round((dlg.ad.userKbps || 0) / 1000) + " Mbps · " + (dlg.ad.userFps || 0) + " fps"
                    }
                    KV {
                        visible: !!dlg.ad.streaming
                        k: dlg.ad.mode === 2 ? qsTr("Etkin motor sınırı") : qsTr("Önerilen sınır (uygulanmıyor)")
                        v: (dlg.ad.mode === 2 ? (dlg.ad.ceilKbps > 0 || dlg.ad.ceilFps > 0) : (dlg.ad.propKbps > 0 || dlg.ad.propFps > 0))
                           ? (dlg.ad.mode === 2 ? Math.round(dlg.ad.ceilKbps / 1000) + " Mbps" + (dlg.ad.ceilFps > 0 ? " · " + dlg.ad.ceilFps + " fps" : "")
                                                 : Math.round(dlg.ad.propKbps / 1000) + " Mbps" + (dlg.ad.propFps > 0 ? " · " + dlg.ad.propFps + " fps" : ""))
                           : qsTr("yok")
                    }
                    KV {
                        visible: !!dlg.ad.streaming
                        k: qsTr("Ağ algoritmasının hedefi (uygulanan)")
                        v: Math.round((dlg.ad.netKbps || 0) / 1000) + " Mbps · " + (dlg.ad.netFps || 0) + " fps"
                    }
                    Text {
                        visible: !!dlg.ad.restorePending
                        text: qsTr("Kalite geri yükseltmesi bekleniyor (kararlı iyileşme doğrulanıyor)")
                        color: Theme.textMuted; font.pixelSize: Theme.fontSmall; wrapMode: Text.WordWrap; Layout.fillWidth: true
                    }
                    Text {
                        visible: !dlg.ad.decisions || dlg.ad.decisions.length === 0
                        text: qsTr("Henüz karar yok")
                        color: Theme.textMuted; font.pixelSize: Theme.fontSmall
                    }
                    Repeater {
                        model: dlg.ad.decisions ? dlg.ad.decisions.length : 0
                        delegate: KV { k: qsTr("%1 sn önce").arg(dlg.ad.decisions[index].ago); v: dlg.adDecisionText(dlg.ad.decisions[index]) }
                    }
                }
            }

            // Self healing: triggers the existing safe recovery paths only on CERTAIN faults; in Shadow only records
            Rectangle {
                objectName: "perfHealing"
                Layout.fillWidth: true
                implicitHeight: hlCol.implicitHeight + Theme.sp3 * 2
                radius: Theme.radiusMd
                color: Theme.bg3
                border.width: 1
                border.color: Theme.border
                ColumnLayout {
                    id: hlCol
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.sp3 }
                    spacing: 4
                    Text { text: qsTr("Kendi kendini onarma"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.Bold }
                    Flow {
                        Layout.fillWidth: true
                        spacing: Theme.sp2
                        PrimaryButton { variant: dlg.hl.mode === 0 ? "primary" : "ghost"; text: qsTr("Kapalı"); enabled: !dlg.hl.forced; onClicked: { app.setHealingMode(0); dlg.refresh() } }
                        PrimaryButton { variant: dlg.hl.mode === 1 ? "primary" : "ghost"; text: qsTr("Gölge (yalnızca kayıt)"); enabled: !dlg.hl.forced; onClicked: { app.setHealingMode(1); dlg.refresh() } }
                        PrimaryButton { variant: dlg.hl.mode === 2 ? "primary" : "ghost"; text: qsTr("Aktif (deneysel)"); enabled: !dlg.hl.forced; onClicked: { app.setHealingMode(2); dlg.refresh() } }
                    }
                    KV {
                        k: qsTr("Durum")
                        v: (dlg.hl.mode === 0 ? qsTr("Kapalı") : (dlg.hl.userAction ? qsTr("Kullanıcı müdahalesi gerekiyor")
                              : (dlg.hl.faults && dlg.hl.faults.length > 0 ? qsTr("İzleniyor") : qsTr("Sağlıklı"))))
                           + (dlg.hl.forced ? qsTr(" · ortam değişkeniyle sabit") : "")
                    }
                    Repeater {
                        model: dlg.hl.faults ? dlg.hl.faults.length : 0
                        delegate: KV {
                            k: dlg.hlFaultText(dlg.hl.faults[index].fault)
                            v: dlg.hlPhaseText(dlg.hl.faults[index].phase) + (dlg.hl.faults[index].cooldown > 0 ? qsTr(" · %1 sn").arg(dlg.hl.faults[index].cooldown) : "")
                        }
                    }
                    KV {
                        visible: dlg.hl.mode !== 0
                        k: qsTr("Müdahale / başarılı / başarısız")
                        v: (dlg.hl.acted || 0) + " / " + (dlg.hl.success || 0) + " / " + (dlg.hl.failed || 0)
                    }
                    Text {
                        visible: !dlg.hl.events || dlg.hl.events.length === 0
                        text: qsTr("Henüz kayıt yok")
                        color: Theme.textMuted; font.pixelSize: Theme.fontSmall
                    }
                    Repeater {
                        model: dlg.hl.events ? dlg.hl.events.length : 0
                        delegate: KV { k: qsTr("%1 sn önce").arg(dlg.hl.events[index].ago); v: dlg.hlEventText(dlg.hl.events[index]) }
                    }
                }
            }

            Rectangle {
                objectName: "perfResource"
                Layout.fillWidth: true
                implicitHeight: rsCol.implicitHeight + Theme.sp3 * 2
                radius: Theme.radiusMd
                color: Theme.bg3
                border.width: 1
                border.color: Theme.border
                ColumnLayout {
                    id: rsCol
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.sp3 }
                    spacing: 4
                    Text { text: qsTr("Kaynak yönetimi"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.Bold }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Pencere küçültülünce veya yayın sahnesi görünmezken gereksiz işi kaldırır: görünmeyen yayının sunumu ve ekran aktarımı, gizli arayüz güncellemeleri. Ses ve yayın kalitesi değişmez.")
                        color: Theme.textMuted; font.pixelSize: Theme.fontSmall; wrapMode: Text.WordWrap
                    }
                    Flow {
                        Layout.fillWidth: true
                        spacing: Theme.sp2
                        PrimaryButton { variant: dlg.rs.mode === 0 ? "primary" : "ghost"; text: qsTr("Kapalı"); enabled: !dlg.rs.forced; onClicked: { app.setResourceMode(0); dlg.refresh() } }
                        PrimaryButton { variant: dlg.rs.mode === 1 ? "primary" : "ghost"; text: qsTr("Gölge (yalnızca kayıt)"); enabled: !dlg.rs.forced; onClicked: { app.setResourceMode(1); dlg.refresh() } }
                        PrimaryButton { variant: dlg.rs.mode === 2 ? "primary" : "ghost"; text: qsTr("Aktif"); enabled: !dlg.rs.forced; onClicked: { app.setResourceMode(2); dlg.refresh() } }
                    }
                    KV {
                        k: qsTr("Uygulanan")
                        v: (dlg.rs.applied & 1 ? qsTr("sunum duraklatıldı") + " · " : "") + (dlg.rs.applied & 2 ? qsTr("aktarım seyreltildi") + " · " : "")
                           + (dlg.rs.applied & 4 ? qsTr("gizli arayüz sessiz") : "")
                           + (!dlg.rs.applied ? qsTr("hiçbiri") : "") + (dlg.rs.forced ? qsTr(" · ortam değişkeniyle sabit") : "")
                    }
                    KV {
                        visible: dlg.rs.mode === 1 && dlg.rs.flags !== 0
                        k: qsTr("Gölge önerisi (uygulanmıyor)")
                        v: (dlg.rs.flags & 1 ? qsTr("sunum duraklat") + " · " : "") + (dlg.rs.flags & 2 ? qsTr("aktarım seyrelt") + " · " : "") + (dlg.rs.flags & 4 ? qsTr("arayüz sessiz") : "")
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: evCol.implicitHeight + Theme.sp3 * 2
                radius: Theme.radiusMd
                color: Theme.bg3
                border.width: 1
                border.color: Theme.border
                ColumnLayout {
                    id: evCol
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.sp3 }
                    spacing: 2
                    Text { text: qsTr("Son teknik uyarılar"); color: Theme.text; font.pixelSize: Theme.fontBodyLg; font.weight: Font.Bold }
                    Text {
                        visible: dlg.evs.length === 0
                        text: qsTr("Kayıtlı uyarı yok")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSmall
                    }
                    Repeater {
                        model: Math.min(6, dlg.evs.length)
                        delegate: KV { k: Qt.formatTime(new Date(dlg.evs[index].t), "HH:mm:ss"); v: dlg.evText(dlg.evs[index]) }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                text: qsTr("Geçmiş kapsamı %1 sn. Ölçümler yalnızca bu bilgisayarda tutulur; hiçbir yere gönderilmez.")
                      .arg(dlg.s.historySpanSec !== undefined ? Math.round(dlg.s.historySpanSec) : 0)
                color: Theme.textMuted
                font.pixelSize: Theme.fontSmall
                wrapMode: Text.WordWrap
            }
        }
    }
}
