import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Telsiz
import "cizim.js" as C

// Presentation Review — review a presentation together and draw on it
//
// Shared state:
//   sunum                 { doc, by }        current presentation (doc = file id on the server)
//   yukleme               { by, yuzde }      the presenter is uploading a new presentation
//   _dosya/<doc>          written by the server: { status: donusturuluyor|hazir|hata, pages: [{id,size}], width, height, ... }
//   poz/<person>          { d, p }           presentation and page the person is looking at (avatars in the sidebar)
//   renk/<person>         "#rrggbb"          the person's color
//   c/<doc>/<person>/<page> [item...]        the person's drawings on that page (written only by themselves)
// Live events:
//   canli  { d, p, it, ek }   item being drawn (ek: points to add; else the whole item)
//   bitti  { i }              drawing saved, remove the live copy
//   lazer  { d, p, x, y } | { d, p, kapat: true }
//   duyuru { metin }
Item {
    id: root
    focus: true

    // ================================================================ durum
    property int rev: 0                  // presentation/file info changed
    property int annRev: 0               // drawings changed
    property int pozRev: 0               // positions changed
    property int yerelRev: 0             // downloaded pages changed
    property int canliRev: 0             // live drawings / lasers changed
    property int canliKumeRev: 0         // live item added/removed (the copy underneath is hidden)

    property var sunum: activity.get("sunum", null) || null
    property var yukleme: activity.get("yukleme", null) || null
    readonly property string sunan: activity.participants.indexOf(activity.starter) >= 0 ? activity.starter : activity.host
    readonly property bool benSunanim: activity.isMe(sunan)
    readonly property double docId: sunum ? sunum.doc : 0
    readonly property var belge: { rev; return docId ? activity.get("_dosya/" + docId, null) : null }
    readonly property bool hazir: belge !== null && belge.status === "hazir" && belge.pages.length > 0
    readonly property int sayfaSayisi: hazir ? belge.pages.length : 0
    readonly property real oran: belge && belge.width > 0 ? belge.height / belge.width : 9 / 16
    readonly property string ben: activity.me.toLowerCase()

    property var ann: ({})               // "person/page" -> items (current presentation only)
    property var poz: ({})               // person -> { d, p }
    property var renkler: ({})           // person -> color
    property var yerel: ({})             // page order -> local file address
    property var canli: ({})             // "person|item" -> { p, it, ts }
    property var lazerler: ({})          // person -> { p, x, y, ts, ad }
    property var onaylar: ({})           // presentation id -> download approved
    property string indirmeHatasi: ""

    property int sayfa: 0
    property bool takip: true            // follow the presenter's page
    property string arac: "kalem"
    property int kalinlik: 1             // 0 thin, 1 medium, 2 thick
    property string benimRengim: activity.loadLocal("renk", C.kisiRengi(activity.me))
    property string renk: benimRengim

    property var geriYigin: []
    property var ileriYigin: []
    property var secili: null            // my own selected item
    property int yuklemeEtiketi: 0

    function kisiRengi(ad) { pozRev; return renkler[String(ad).toLowerCase()] || C.kisiRengi(ad) }
    function anahtar(kisi, s) { return "c/" + docId + "/" + kisi + "/" + s }
    function ogeler(kisi, s) { return ann[kisi + "/" + s] || [] }
    function sayfaOgeleri(s) {
        const out = []
        for (const k in ann) if (k.endsWith("/" + s)) for (const it of ann[k]) out.push(it)
        return out
    }
    function sayfaCizenleri(s) {
        annRev
        const out = []
        for (const k in ann) if (k.endsWith("/" + s) && ann[k].length > 0) out.push(k.slice(0, k.lastIndexOf("/")))
        return out
    }
    function sayfadakiler(s) {
        pozRev
        const out = []
        for (const ad of activity.participants) {
            const q = poz[ad.toLowerCase()]
            if (q && q.d === docId && q.p === s) out.push(ad)
        }
        return out
    }
    function kalinlikDegeri(t) {
        if (t === "metin") return [18, 28, 44][kalinlik]
        return [2, 4, 8][kalinlik]
    }

    // ================================================================ load and watch the state
    Component.onCompleted: {
        for (const k of activity.keys("poz/")) poz[k.slice(4)] = activity.get(k)
        for (const k of activity.keys("renk/")) renkler[k.slice(5)] = activity.get(k)
        yukleCizimler()
        activity.set("renk/" + ben, benimRengim)
        pozYayinla.restart()
        if (benSunanim && !sunum && !yukleme) ilkSecim.start()
        if (hazir && belge.uploader && activity.isMe(belge.uploader)) Qt.callLater(onayla)
    }
    Timer { id: ilkSecim; interval: 600; onTriggered: if (root.benSunanim && !root.sunum && !root.yukleme) root.yeniSunum() }

    function yukleCizimler() {
        const yeni = {}
        if (docId) {
            const on = "c/" + docId + "/"
            for (const k of activity.keys(on)) yeni[k.slice(on.length)] = activity.get(k, [])
        }
        ann = yeni
        annRev++
    }

    onDocIdChanged: {
        sayfa = 0
        secili = null
        geriYigin = []
        ileriYigin = []
        yerel = ({})
        yerelRev++
        canli = ({})
        canliRev++
        indirmeHatasi = ""
        yukleCizimler()
        pozYayinla.restart()
    }
    onHazirChanged: if (hazir && (onaylar[docId] || (belge.uploader && activity.isMe(belge.uploader)))) Qt.callLater(onayla)

    Connections {
        target: activity
        function onStateChanged(key, value, by) {
            if (key === "sunum") { root.sunum = value || null; return }
            if (key === "yukleme") { root.yukleme = value || null; return }
            if (key.startsWith("_dosya/")) { root.rev++; return }
            if (key.startsWith("poz/")) {
                if (value) root.poz[key.slice(4)] = value; else delete root.poz[key.slice(4)]
                root.pozRev++
                root.takibiUygula()
                return
            }
            if (key.startsWith("renk/")) {
                if (value) root.renkler[key.slice(5)] = value; else delete root.renkler[key.slice(5)]
                root.pozRev++
                return
            }
            const on = "c/" + root.docId + "/"
            if (key.startsWith(on)) {
                const k = key.slice(on.length)
                if (value && value.length) root.ann[k] = value; else delete root.ann[k]
                root.annRev++
            }
        }
        function onEventReceived(from, type, veri) {
            const kim = from.toLowerCase()
            if (type === "canli") {
                if (activity.isMe(from) || veri.d !== root.docId) return
                const ak = kim + "|" + veri.it.i
                const eski = root.canli[ak]
                if (veri.ek && eski) {
                    for (const v of veri.ek) eski.it.p.push(v)
                    eski.ts = Date.now()
                } else {
                    if (!eski) root.canliKumeRev++
                    root.canli[ak] = { p: veri.p, it: veri.it, ts: Date.now() }
                }
                root.canliRev++
            } else if (type === "bitti") {
                if (root.canli[kim + "|" + veri.i]) root.canliKumeRev++
                delete root.canli[kim + "|" + veri.i]
                root.canliRev++
            } else if (type === "lazer") {
                if (activity.isMe(from)) return
                if (veri.kapat) delete root.lazerler[kim]
                else root.lazerler[kim] = { p: veri.p, d: veri.d, x: veri.x, y: veri.y, ts: Date.now(), ad: from }
                root.canliRev++
            } else if (type === "duyuru") {
                if (!activity.isMe(from)) activity.toast(veri.metin)
            }
        }
        function onFileReady(fileId, url) {
            if (!root.hazir) return
            const i = root.belge.pages.findIndex(pg => pg.id === fileId)
            if (i < 0) return
            root.yerel[i] = url
            root.yerelRev++
        }
        function onDownloadFailed(fileId, error) {
            if (root.hazir && root.belge.pages.some(pg => pg.id === fileId)) root.indirmeHatasi = error
        }
        function onUploadProgress(tag, fraction) {
            if (tag !== root.yuklemeEtiketi) return
            const yuzde = Math.round(fraction * 100)
            if (!root.yukleme || yuzde - (root.yukleme.yuzde || 0) >= 10 || yuzde === 100)
                activity.set("yukleme", { by: activity.me, yuzde: yuzde })
        }
        function onUploadFinished(tag, fileId) {
            if (tag !== root.yuklemeEtiketi) return
            const eski = root.docId
            root.onaylar[fileId] = true
            activity.set("sunum", { doc: fileId, by: activity.me })
            activity.remove("yukleme")
            if (eski && eski !== fileId) {   // the old presentation is deleted from the server and from everyone
                activity.deleteFile(eski)
                activity.removePrefix("c/" + eski + "/")
            }
        }
        function onUploadFailed(tag, error) {
            if (tag !== root.yuklemeEtiketi) return
            activity.remove("yukleme")
            activity.toast(qsTr("Sunum yüklenemedi: %1").arg(error))
        }
        function onUploadCanceled(tag) {
            if (tag !== root.yuklemeEtiketi) return
            root.yuklemeEtiketi = 0
            activity.remove("yukleme")
        }
        function onParticipantLeft(name) {
            delete root.lazerler[name.toLowerCase()]
            root.canliRev++
            root.pozRev++
        }
    }

    // remove stale live drawings / lasers (the sender dropped)
    Timer {
        interval: 1000; repeat: true; running: true
        onTriggered: {
            const simdi = Date.now()
            let degisti = false
            for (const k in root.canli) if (simdi - root.canli[k].ts > 5000) { delete root.canli[k]; degisti = true; root.canliKumeRev++ }
            for (const k in root.lazerler) if (simdi - root.lazerler[k].ts > 2000) { delete root.lazerler[k]; degisti = true }
            if (degisti) root.canliRev++
        }
    }

    // ================================================================ presentation upload / download
    function yeniSunum() {
        yuklemeEtiketi = activity.pickAndUpload({
            title: qsTr("Sunum seç"),
            filters: [qsTr("Sunumlar (*.pptx *.ppt *.pps *.ppsx *.pptm *.odp *.pdf)"), qsTr("Tüm dosyalar (*)")],
            convert: "slides"
        })
        if (yuklemeEtiketi) activity.set("yukleme", { by: activity.me, yuzde: 0 })
    }

    property int onayRev: 0
    function onayla() {
        onaylar[docId] = true
        onayRev++
        indirmeHatasi = ""
        if (!hazir) return
        // the viewed page first, then in order
        const sira = []
        for (let i = 0; i < sayfaSayisi; ++i) sira.push((sayfa + i) % sayfaSayisi)
        for (const i of sira) {
            if (yerel[i]) continue
            const pg = belge.pages[i]
            const url = activity.localFileUrl(pg.id)
            if (url) { yerel[i] = url; yerelRev++ }
            else activity.downloadFile(pg.id)
        }
    }
    readonly property bool onayli: { onayRev; return docId !== 0 && onaylar[docId] === true }
    readonly property int inenSayfa: { yerelRev; let n = 0; for (const k in yerel) n++; return n }
    readonly property double toplamBoyut: { if (!hazir) return 0; let t = 0; for (const pg of belge.pages) t += pg.size; return t }

    // ================================================================ navigation and position
    function sayfayaGit(i, elle) {
        if (sayfaSayisi === 0) return
        i = Math.max(0, Math.min(sayfaSayisi - 1, i))
        if (elle && !benSunanim) takip = false
        if (i === sayfa) return
        sayfa = i
        secili = null
        pozYayinla.restart()
    }
    function takibiUygula() {
        if (!takip || benSunanim) return
        const q = poz[sunan.toLowerCase()]
        if (q && q.d === docId && q.p !== sayfa && q.p < sayfaSayisi) { sayfa = q.p; secili = null; pozYayinla.restart() }
    }
    onTakipChanged: takibiUygula()
    onSayfaChanged: thumbs.positionViewAtIndex(sayfa, ListView.Contain)
    Timer { id: pozYayinla; interval: 150; onTriggered: if (root.docId) activity.set("poz/" + root.ben, { d: root.docId, p: root.sayfa }) }

    Keys.onPressed: (e) => {
        if (metinKutusu.visible) return
        const ctrl = e.modifiers & Qt.ControlModifier
        if (ctrl && e.key === Qt.Key_Z) { geriAl(); e.accepted = true }
        else if (ctrl && (e.key === Qt.Key_Y || (e.key === Qt.Key_Z && (e.modifiers & Qt.ShiftModifier)))) { yinele(); e.accepted = true }
        else if (e.key === Qt.Key_Delete || e.key === Qt.Key_Backspace) { seciliyiSil(); e.accepted = true }
        else if (e.key === Qt.Key_Escape) { secili = null; e.accepted = true }
        else if (e.key === Qt.Key_Right || e.key === Qt.Key_PageDown || e.key === Qt.Key_Down) { sayfayaGit(sayfa + 1, true); e.accepted = true }
        else if (e.key === Qt.Key_Left || e.key === Qt.Key_PageUp || e.key === Qt.Key_Up) { sayfayaGit(sayfa - 1, true); e.accepted = true }
    }

    // ================================================================ drawing records (my own key only)
    function kaydet(s, yeniOgeler, geriAlinabilir) {
        const k = anahtar(ben, s)
        const once = ogeler(ben, s)
        if (yeniOgeler.length > 0) {
            if (!activity.set(k, yeniOgeler)) {
                activity.toast(qsTr("Bu slaytta çok fazla çizimin var; bazılarını sil"))
                return false
            }
            ann[ben + "/" + s] = yeniOgeler
        } else {
            activity.remove(k)
            delete ann[ben + "/" + s]
        }
        annRev++
        if (geriAlinabilir !== false) {
            geriYigin = geriYigin.concat([{ s: s, once: once, sonra: yeniOgeler }]).slice(-60)
            ileriYigin = []
        }
        return true
    }
    function geriAl() {
        if (geriYigin.length === 0) return
        const a = geriYigin[geriYigin.length - 1]
        geriYigin = geriYigin.slice(0, -1)
        ileriYigin = ileriYigin.concat([a])
        kaydet(a.s, a.once, false)
        if (a.s !== sayfa) sayfayaGit(a.s, true)
        secili = null
    }
    function yinele() {
        if (ileriYigin.length === 0) return
        const a = ileriYigin[ileriYigin.length - 1]
        ileriYigin = ileriYigin.slice(0, -1)
        geriYigin = geriYigin.concat([a])
        kaydet(a.s, a.sonra, false)
        if (a.s !== sayfa) sayfayaGit(a.s, true)
        secili = null
    }
    function ekle(it) {
        kaydet(sayfa, ogeler(ben, sayfa).concat([it]))
        activity.send("bitti", { i: it.i })
    }
    function degistir(it) {
        kaydet(sayfa, ogeler(ben, sayfa).map(o => o.i === it.i ? it : o))
        activity.send("bitti", { i: it.i })
    }
    function seciliyiSil() {
        if (!secili) return
        const id = secili.i
        secili = null
        kaydet(sayfa, ogeler(ben, sayfa).filter(o => o.i !== id))
    }
    function renkSec(r) {
        renk = r
        if (secili) {
            const n = JSON.parse(JSON.stringify(secili))
            n.c = r
            secili = n
            degistir(n)
        }
    }
    function benimRengimiYap(r) {
        benimRengim = r
        activity.saveLocal("renk", r)
        activity.set("renk/" + ben, r)
        renkSec(r)
    }

    // ---- temizleme
    function temizle(neyi) {
        if (neyi === "sayfam") {
            kaydet(sayfa, [])
        } else if (neyi === "hepsim") {
            activity.removePrefix("c/" + docId + "/" + ben + "/")
            for (const k in ann) if (k.startsWith(ben + "/")) delete ann[k]
            annRev++
            geriYigin = []; ileriYigin = []
        } else if (neyi === "sayfa" && benSunanim) {
            for (const kisi of sayfaCizenleri(sayfa)) activity.remove(anahtar(kisi, sayfa))
            activity.send("duyuru", { metin: qsTr("%1, %2. slayttaki bütün çizimleri temizledi").arg(activity.me).arg(sayfa + 1) })
        } else if (neyi === "hepsi" && benSunanim) {
            activity.removePrefix("c/" + docId + "/")
            activity.send("duyuru", { metin: qsTr("%1 bütün slaytlardaki çizimleri temizledi").arg(activity.me) })
        }
        secili = null
    }

    // ================================================================ view
    Rectangle { anchors.fill: parent; color: Theme.bg0 }

    // ---------------------------------------------------------------- waiting / approval screens
    Rectangle {
        anchors.fill: parent
        visible: !root.hazir || !root.onayli
        color: Theme.bg1
        z: 5

        ColumnLayout {
            anchors.centerIn: parent
            width: Math.min(parent.width - 40, 440)
            spacing: 14

            Text {
                Layout.alignment: Qt.AlignHCenter
                text: root.belge && root.belge.status === "hata" ? "⚠️" : "📽️"
                font.family: Theme.emojiFont
                font.pixelSize: root.height < 320 ? 36 : 56
            }
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: Theme.text
                font.pixelSize: 20
                font.weight: Font.Bold
                text: {
                    if (root.yukleme && !root.sunum)
                        return activity.isMe(root.yukleme.by) ? qsTr("Sunum yükleniyor… %1%").arg(root.yukleme.yuzde || 0)
                                                               : qsTr("%1 sunum yüklüyor… %2%").arg(root.yukleme.by).arg(root.yukleme.yuzde || 0)
                    if (!root.sunum) return root.benSunanim ? qsTr("İncelenecek sunumu yükle") : qsTr("Sunum bekleniyor")
                    if (!root.belge || root.belge.status === "donusturuluyor") return qsTr("Sunum hazırlanıyor…")
                    if (root.belge.status === "hata") return qsTr("Sunum açılamadı")
                    return root.belge.name
                }
            }
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: root.belge && root.belge.status === "hata" ? Theme.danger : Theme.textDim
                font.pixelSize: 14
                text: {
                    if (root.yukleme && !root.sunum) return qsTr("Yükleme bitince slaytlara dönüştürülecek.")
                    if (!root.sunum)
                        return root.benSunanim ? qsTr("PowerPoint (.pptx, .ppt), OpenDocument (.odp) ya da PDF seçebilirsin. Sunum yalnızca bu etkinlik süresince sunucuda tutulur.")
                                               : qsTr("%1 incelenecek sunumu seçiyor.").arg(root.sunan)
                    if (!root.belge || root.belge.status === "donusturuluyor")
                        return qsTr("%1 slaytlara dönüştürülüyor, birkaç saniye sürebilir.").arg(root.belge ? root.belge.name : qsTr("Sunum"))
                    if (root.belge.status === "hata") return root.belge.error
                    return qsTr("Bu etkinliğe katılmak için sunum dosyasını indirmen gerekiyor (%1 slayt, %2). İndirilsin mi?")
                        .arg(root.sayfaSayisi).arg(root.boyutYazi(root.toplamBoyut))
                }
            }
            // upload progress
            Rectangle {
                visible: root.yukleme !== null && !root.sunum
                Layout.fillWidth: true
                height: 6; radius: 3
                color: Theme.bg3
                Rectangle {
                    width: parent.width * ((root.yukleme ? root.yukleme.yuzde : 0) || 0) / 100
                    height: parent.height; radius: 3
                    color: Theme.accent
                    Behavior on width { NumberAnimation { duration: 200 } }
                }
            }
            Donen {
                Layout.alignment: Qt.AlignHCenter
                visible: root.sunum !== null && (!root.belge || root.belge.status === "donusturuluyor")
                boyut: 28
            }
            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                spacing: 10
                PrimaryButton {
                    visible: root.benSunanim && !root.yukleme && (!root.sunum || (root.belge && root.belge.status === "hata"))
                    icon: "upload"
                    text: root.sunum ? qsTr("Başka dosya seç") : qsTr("Sunum seç")
                    onClicked: root.yeniSunum()
                }
                PrimaryButton {
                    visible: root.hazir && !root.onayli
                    icon: "download"
                    text: qsTr("İndir ve katıl")
                    onClicked: root.onayla()
                }
                PrimaryButton {
                    visible: root.hazir && !root.onayli
                    variant: "secondary"
                    text: qsTr("Vazgeç")
                    onClicked: activity.leave()
                }
            }
        }
    }

    function boyutYazi(b) {
        if (b < 1024 * 1024) return qsTr("%1 KB").arg(Math.max(1, Math.round(b / 1024)))
        return qsTr("%1 MB").arg((b / 1048576).toFixed(1))
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        visible: root.hazir && root.onayli

        // ------------------------------------------------------------ toolbar (wraps to the next line in a narrow tile)
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: aracSirasi.implicitHeight + 10
            color: Theme.bg1
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }

            Flow {
                id: aracSirasi
                x: 8
                y: 5
                width: parent.width - 16
                spacing: 2
                Repeater {
                    model: [
                        { t: "sec", ic: "pointer", ad: qsTr("Seç / taşı (kendi çizimlerin)") },
                        { t: "kalem", ic: "pen", ad: qsTr("Kalem") },
                        { t: "fosfor", ic: "highlighter", ad: qsTr("Fosforlu kalem") },
                        { t: "cizgi", ic: "minus", ad: qsTr("Çizgi") },
                        { t: "ok", ic: "arrowUpRight", ad: qsTr("Ok") },
                        { t: "dikdortgen", ic: "square", ad: qsTr("Dikdörtgen") },
                        { t: "elips", ic: "circle", ad: qsTr("Elips") },
                        { t: "metin", ic: "text", ad: qsTr("Yazı") },
                        { t: "silgi", ic: "eraser", ad: qsTr("Silgi (kendi çizimlerin)") },
                        { t: "lazer", ic: "zap", ad: qsTr("Lazer işaretçi") }
                    ]
                    delegate: AracDugmesi {
                        required property var modelData
                        simge: modelData.ic
                        ipucu: modelData.ad
                        secik: root.arac === modelData.t
                        onTiklandi: { root.arac = modelData.t; if (modelData.t !== "sec") root.secili = null; root.forceActiveFocus() }
                    }
                }
                Ayrac {}
                // renkler: ilki kendi rengim
                Repeater {
                    model: C.PALET
                    delegate: Item {
                        required property string modelData
                        width: 26; height: 32
                        Rectangle {
                        anchors.centerIn: parent
                        width: 22; height: 22; radius: 11
                        color: parent.modelData
                        border.width: Qt.colorEqual(root.renk, parent.modelData) ? 3 : 1
                        border.color: Qt.colorEqual(root.renk, parent.modelData) ? Theme.accent : Theme.borderStrong
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onClicked: (m) => { if (m.button === Qt.RightButton) root.benimRengimiYap(parent.modelData); else root.renkSec(parent.modelData) }
                            hoverEnabled: true
                            ToolTip.visible: containsMouse
                            ToolTip.delay: 600
                            ToolTip.text: qsTr("Sol tık: bu renkle çiz · Sağ tık: kendi rengim yap")
                        }
                    }
                }
                Ayrac {}
                Repeater {
                    model: 3
                    delegate: AracDugmesi {
                        required property int index
                        ipucu: [qsTr("İnce"), qsTr("Orta"), qsTr("Kalın")][index]
                        secik: root.kalinlik === index
                        onTiklandi: root.kalinlik = index
                        Rectangle {
                            anchors.centerIn: parent
                            width: [5, 9, 14][parent.index]; height: width; radius: width / 2
                            color: root.renk
                            border.width: 1
                            border.color: Theme.borderStrong
                        }
                    }
                }
                Ayrac {}
                AracDugmesi { simge: "undo"; ipucu: qsTr("Geri al (Ctrl+Z)"); etkin: root.geriYigin.length > 0; onTiklandi: root.geriAl() }
                AracDugmesi { simge: "redo"; ipucu: qsTr("Yinele (Ctrl+Y)"); etkin: root.ileriYigin.length > 0; onTiklandi: root.yinele() }
                AracDugmesi {
                    simge: "trash"
                    ipucu: qsTr("Temizle")
                    onTiklandi: temizleMenu.popup()
                    Menu {
                        id: temizleMenu
                        MenuItem { text: qsTr("Bu slayttaki çizimlerimi sil"); onTriggered: root.temizle("sayfam") }
                        MenuItem { text: qsTr("Tüm slaytlardaki çizimlerimi sil"); onTriggered: onayKutusu.sor(qsTr("Bütün slaytlardaki kendi çizimlerin silinsin mi?"), "hepsim") }
                        MenuSeparator { visible: root.benSunanim }
                        MenuItem { visible: root.benSunanim; height: visible ? implicitHeight : 0; text: qsTr("Bu slaytı herkes için temizle"); onTriggered: onayKutusu.sor(qsTr("Bu slayttaki herkesin çizimleri silinsin mi?"), "sayfa") }
                        MenuItem { visible: root.benSunanim; height: visible ? implicitHeight : 0; text: qsTr("Tüm slaytları herkes için temizle"); onTriggered: onayKutusu.sor(qsTr("Bütün slaytlardaki herkesin çizimleri silinsin mi?"), "hepsi") }
                    }
                }
                Ayrac {}
                AracDugmesi { simge: "chevronUp"; ipucu: qsTr("Önceki slayt"); etkin: root.sayfa > 0; onTiklandi: root.sayfayaGit(root.sayfa - 1, true) }
                Text {
                    text: (root.sayfa + 1) + " / " + root.sayfaSayisi
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    height: 32
                    width: implicitWidth + 8
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                AracDugmesi { simge: "chevronDown"; ipucu: qsTr("Sonraki slayt"); etkin: root.sayfa < root.sayfaSayisi - 1; onTiklandi: root.sayfayaGit(root.sayfa + 1, true) }
                Ayrac {}
                PrimaryButton {
                    visible: !root.benSunanim
                    y: 1
                    implicitHeight: 30
                    implicitWidth: takipYazi.implicitWidth + 24
                    variant: root.takip ? "primary" : "secondary"
                    text: ""
                    onClicked: root.takip = !root.takip
                    Text {
                        id: takipYazi
                        anchors.centerIn: parent
                        text: root.takip ? qsTr("%1 izleniyor").arg(root.sunan) : qsTr("Sunanı izle")
                        color: root.takip ? "white" : Theme.text
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                    }
                }
                PrimaryButton {
                    visible: root.benSunanim
                    implicitHeight: 30
                    implicitWidth: 130
                    variant: "secondary"
                    icon: "upload"
                    text: qsTr("Yeni sunum")
                    enabled: !root.yukleme
                    onClicked: onayKutusu.sor(qsTr("Yeni sunum açılsın mı? Şu anki sunum ve üzerindeki bütün çizimler herkesten ve sunucudan silinir."), "yeni")
                }
            }
        }

        // new presentation uploading strip
        Rectangle {
            Layout.fillWidth: true
            visible: root.yukleme !== null
            implicitHeight: 26
            color: Theme.accentSoft
            Text {
                anchors.centerIn: parent
                text: root.yukleme ? qsTr("%1 yeni sunum yüklüyor… %2%").arg(root.yukleme.by).arg(root.yukleme.yuzde || 0) : ""
                color: Theme.accentText
                font.pixelSize: 12
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // -------------------------------------------------------- sidebar: slides + who is where
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: root.width < 640 ? 110 : 168
                color: Theme.bg1
                Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.border }

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0
                    Text {
                        visible: root.inenSayfa < root.sayfaSayisi
                        Layout.fillWidth: true
                        Layout.margins: 6
                        horizontalAlignment: Text.AlignHCenter
                        text: root.indirmeHatasi !== "" ? qsTr("İndirme hatası — tıkla")
                                                        : qsTr("İndiriliyor %1/%2").arg(root.inenSayfa).arg(root.sayfaSayisi)
                        color: root.indirmeHatasi !== "" ? Theme.danger : Theme.textMuted
                        font.pixelSize: 11
                        MouseArea { anchors.fill: parent; enabled: root.indirmeHatasi !== ""; onClicked: root.onayla() }
                    }
                    ListView {
                        id: thumbs
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 8
                        topMargin: 8
                        bottomMargin: 8
                        model: root.sayfaSayisi
                        ScrollBar.vertical: ThinScrollBar {}
                        delegate: Item {
                            id: kart
                            required property int index
                            width: thumbs.width
                            height: resimKutu.height + 4
                            readonly property var kisiler: root.sayfadakiler(index)
                            readonly property bool cizimVar: { root.annRev; return root.sayfaCizenleri(index).length > 0 }

                            Text {
                                x: 6
                                anchors.top: resimKutu.top
                                text: kart.index + 1
                                color: root.sayfa === kart.index ? Theme.accentText : Theme.textMuted
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                            }
                            Rectangle {
                                id: resimKutu
                                x: 22
                                width: parent.width - 22 - 26
                                height: width * root.oran
                                radius: 4
                                color: "#2a2d34"
                                border.width: root.sayfa === kart.index ? 2 : 1
                                border.color: root.sayfa === kart.index ? Theme.accent : Theme.border
                                Image {
                                    anchors.fill: parent
                                    anchors.margins: parent.border.width
                                    source: { root.yerelRev; return root.yerel[kart.index] || "" }
                                    sourceSize.width: 320
                                    asynchronous: true
                                    fillMode: Image.PreserveAspectFit
                                    cache: false
                                }
                                Donen {
                                    anchors.centerIn: parent
                                    boyut: 16
                                    visible: { root.yerelRev; return !root.yerel[kart.index] }
                                }
                                // has-drawing mark
                                Rectangle {
                                    visible: kart.cizimVar
                                    anchors.left: parent.left
                                    anchors.bottom: parent.bottom
                                    anchors.margins: 4
                                    width: 16; height: 16; radius: 8
                                    color: Qt.rgba(0, 0, 0, 0.55)
                                    Icon { anchors.centerIn: parent; name: "edit"; size: 10; color: "white" }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: { root.sayfayaGit(kart.index, true); root.forceActiveFocus() }
                                }
                            }
                            // people on this slide (avatars top to bottom)
                            Column {
                                anchors.left: resimKutu.right
                                anchors.leftMargin: 4
                                anchors.top: resimKutu.top
                                spacing: 2
                                Repeater {
                                    model: kart.kisiler.slice(0, 4)
                                    delegate: Rectangle {
                                        required property string modelData
                                        width: 20; height: 20; radius: 10
                                        color: root.kisiRengi(modelData)
                                        Avatar {
                                            anchors.centerIn: parent
                                            size: 16
                                            name: parent.modelData
                                            desc: activity.avatarFor(parent.modelData)
                                            showRing: false
                                        }
                                        MouseArea { id: avMa; anchors.fill: parent; hoverEnabled: true }
                                        ToolTip.visible: avMa.containsMouse
                                        ToolTip.text: modelData
                                        ToolTip.delay: 300
                                    }
                                }
                                Text {
                                    visible: kart.kisiler.length > 4
                                    text: "+" + (kart.kisiler.length - 4)
                                    color: Theme.textMuted
                                    font.pixelSize: 10
                                }
                            }
                        }
                    }
                }
            }

            // -------------------------------------------------------- slide + drawing area
            Item {
                id: alan
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                readonly property real kenar: 14
                readonly property real sw: Math.max(10, Math.min(width - 2 * kenar, (height - 2 * kenar) / root.oran))
                readonly property real sh: sw * root.oran

                Item {
                    id: slayt
                    width: alan.sw
                    height: alan.sh
                    anchors.centerIn: parent

                    Rectangle {   // shadow
                        anchors.fill: parent
                        anchors.margins: -1
                        color: "transparent"
                        border.width: 1
                        border.color: Theme.borderStrong
                    }
                    Rectangle { anchors.fill: parent; color: "white" }
                    Image {
                        id: slaytResmi
                        anchors.fill: parent
                        source: { root.yerelRev; return root.yerel[root.sayfa] || "" }
                        sourceSize.width: Math.min(1920, Math.ceil(width * 1.5))
                        asynchronous: true
                        fillMode: Image.PreserveAspectFit
                        smooth: true
                        mipmap: true
                    }
                    Donen { anchors.centerIn: parent; boyut: 28; renk: "#888c96"; visible: slaytResmi.status !== Image.Ready }

                    // saved drawings
                    Canvas {
                        id: altKatman
                        anchors.fill: parent
                        property int surum: root.annRev + root.sayfa * 100000 + root.canliKumeRev * 7
                        onSurumChanged: requestPaint()
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            const gizli = {}
                            for (const k in root.canli) gizli[root.canli[k].it.i] = true   // someone else is editing
                            if (root.surukle) gizli[root.surukle.i] = true
                            for (const id in root.silinecek) gizli[id] = true
                            C.cizHepsi(ctx, root.sayfaOgeleri(root.sayfa), width, height, gizli)
                        }
                    }
                    // live drawings (others + my draft)
                    Canvas {
                        id: ustKatman
                        anchors.fill: parent
                        property int surum: root.canliRev
                        onSurumChanged: requestPaint()
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            for (const k in root.canli) {
                                const c = root.canli[k]
                                if (c.p === root.sayfa) C.ciz(ctx, c.it, width, height)
                            }
                            if (root.taslak) C.ciz(ctx, root.taslak, width, height)
                            if (root.surukle) C.ciz(ctx, root.surukle, width, height)
                        }
                    }

                    // selected item frame
                    Rectangle {
                        readonly property var b: root.secili ? C.kutu(root.surukle || root.secili, root.oran) : null
                        visible: b !== null && root.arac === "sec"
                        x: b ? b.x1 / 10000 * slayt.width - 6 : 0
                        y: b ? b.y1 / 10000 * slayt.height - 6 : 0
                        width: b ? (b.x2 - b.x1) / 10000 * slayt.width + 12 : 0
                        height: b ? (b.y2 - b.y1) / 10000 * slayt.height + 12 : 0
                        color: "transparent"
                        border.width: 1.5
                        border.color: Theme.accent
                        radius: 3
                        Rectangle {
                            anchors.left: parent.right
                            anchors.bottom: parent.top
                            anchors.margins: -10
                            width: 22; height: 22; radius: 11
                            color: Theme.danger
                            Icon { anchors.centerIn: parent; name: "trash"; size: 12; color: "white" }
                            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.seciliyiSil() }
                        }
                    }

                    // lazerler
                    Repeater {
                        model: {
                            root.canliRev
                            const out = []
                            for (const k in root.lazerler) {
                                const l = root.lazerler[k]
                                if (l.d === root.docId && l.p === root.sayfa) out.push(l)
                            }
                            return out
                        }
                        delegate: Item {
                            required property var modelData
                            x: modelData.x / 10000 * slayt.width
                            y: modelData.y / 10000 * slayt.height
                            Rectangle {
                                anchors.centerIn: parent
                                width: 26; height: 26; radius: 13
                                color: Qt.rgba(1, 0.1, 0.1, 0.25)
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 12; height: 12; radius: 6
                                    color: root.kisiRengi(modelData.ad)
                                    border.width: 2
                                    border.color: "white"
                                }
                            }
                            Rectangle {
                                x: 10; y: 10
                                width: lzAd.implicitWidth + 10; height: 18; radius: 9
                                color: root.kisiRengi(modelData.ad)
                                Text { id: lzAd; anchors.centerIn: parent; text: modelData.ad; color: "white"; font.pixelSize: 11; font.weight: Font.DemiBold; style: Text.Outline; styleColor: Qt.rgba(0, 0, 0, 0.35) }
                            }
                        }
                    }

                    // text input box
                    Rectangle {
                        id: metinKutusu
                        visible: false
                        property real nx: 0
                        property real ny: 0
                        property var duzenlenen: null
                        x: nx / 10000 * slayt.width - 4
                        y: ny / 10000 * slayt.height - 4
                        width: Math.max(160, metinGirdi.contentWidth + 16)
                        height: metinGirdi.contentHeight + 8
                        color: Qt.rgba(1, 1, 1, 0.85)
                        border.width: 1
                        border.color: Theme.accent
                        radius: 4
                        TextEdit {
                            id: metinGirdi
                            anchors.fill: parent
                            anchors.margins: 4
                            color: root.renk
                            font.pixelSize: Math.max(10, root.kalinlikDegeri("metin") * slayt.width / 1000)
                            font.weight: Font.DemiBold
                            wrapMode: TextEdit.NoWrap
                            selectByMouse: true
                            Keys.onPressed: (e) => {
                                if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && !(e.modifiers & Qt.ShiftModifier)) { root.metniBitir(true); e.accepted = true }
                                else if (e.key === Qt.Key_Escape) { root.metniBitir(false); e.accepted = true }
                            }
                        }
                        Text {
                            anchors.top: parent.bottom
                            anchors.topMargin: 3
                            text: qsTr("Enter: ekle · Shift+Enter: yeni satır · Esc: vazgeç")
                            color: Theme.textMuted
                            font.pixelSize: 10
                            style: Text.Outline
                            styleColor: Theme.bg0
                        }
                    }

                    // mouse: tools
                    MouseArea {
                        id: fare
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton
                        cursorShape: root.arac === "sec" ? Qt.ArrowCursor : root.arac === "metin" ? Qt.IBeamCursor
                                   : root.arac === "lazer" ? Qt.BlankCursor : Qt.CrossCursor
                        function nx(m) { return Math.round(Math.max(0, Math.min(10000, m.x / width * 10000))) }
                        function ny(m) { return Math.round(Math.max(0, Math.min(10000, m.y / height * 10000))) }
                        onPressed: (m) => { root.forceActiveFocus(); root.basla(nx(m), ny(m)) }
                        onPositionChanged: (m) => root.hareket(nx(m), ny(m), pressed)
                        onReleased: (m) => root.birak(nx(m), ny(m))
                        onDoubleClicked: (m) => root.ciftTik(nx(m), ny(m))
                        onExited: if (root.arac === "lazer") root.lazerKapat()
                    }
                    // kendi lazerim
                    Rectangle {
                        visible: root.arac === "lazer" && fare.containsMouse
                        x: fare.mouseX - 7; y: fare.mouseY - 7
                        width: 14; height: 14; radius: 7
                        color: root.renk
                        border.width: 2
                        border.color: "white"
                    }
                }

                // presenter's position / return button
                Rectangle {
                    visible: !root.benSunanim && !root.takip
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 10
                    width: donRow.implicitWidth + 20
                    height: 30
                    radius: 15
                    color: Theme.popupBg
                    border.width: 1
                    border.color: Theme.borderStrong
                    Row {
                        id: donRow
                        anchors.centerIn: parent
                        spacing: 6
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: { root.pozRev; const q = root.poz[root.sunan.toLowerCase()]; return q ? qsTr("%1, %2. slaytta").arg(root.sunan).arg(q.p + 1) : root.sunan }
                            color: Theme.textDim
                            font.pixelSize: 12
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Sunana dön")
                            color: Theme.accentText
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                    }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.takip = true }
                }
            }
        }
    }

    // ================================================================ mouse logic
    property var taslak: null            // my item being drawn
    property var surukle: null           // new state of my moved item
    property var silinecek: ({})         // item ids marked by the eraser
    property var bekleyen: []            // pen points not sent yet
    property bool ilkGonderim: true
    property real tasiX: 0
    property real tasiY: 0
    property double sonLazer: 0
    property bool uyarildi: false

    property bool canliKirli: false
    function canliGonder(tamami) {
        const it = taslak || surukle
        if (!it || !canliKirli) return
        canliKirli = false
        if (!tamami && !ilkGonderim) {
            if (bekleyen.length === 0) return
            activity.send("canli", { d: docId, p: sayfa, it: { i: it.i }, ek: bekleyen })
        } else {
            activity.send("canli", { d: docId, p: sayfa, it: it })
            ilkGonderim = false
        }
        bekleyen = []
    }
    Timer { id: canliZamanlayici; interval: 45; repeat: true; running: root.taslak !== null || root.surukle !== null; onTriggered: root.canliGonder(root.arac !== "kalem" && root.arac !== "fosfor") }

    function basla(x, y) {
        if (metinKutusu.visible) { metniBitir(true); return }
        const t = arac
        if (t === "kalem" || t === "fosfor") {
            taslak = { i: C.yeniKimlik(), t: t, c: renk, w: kalinlikDegeri(t), p: [x, y] }
            ilkGonderim = true
            canliKirli = true
            bekleyen = []
        } else if (t === "cizgi" || t === "ok" || t === "dikdortgen" || t === "elips") {
            taslak = { i: C.yeniKimlik(), t: t, c: renk, w: kalinlikDegeri(t), p: [x, y, x, y] }
            ilkGonderim = true
            canliKirli = true
        } else if (t === "metin") {
            metniAc(x, y, null)
        } else if (t === "silgi") {
            silinecek = ({})
            silgiyle(x, y)
        } else if (t === "sec") {
            const it = C.bul(ogeler(ben, sayfa), x, y, 120, oran)
            secili = it
            if (it) {
                tasiX = x; tasiY = y
                surukle = null
            } else if (!uyarildi && C.bul(sayfaOgeleri(sayfa), x, y, 120, oran)) {
                uyarildi = true
                activity.toast(qsTr("Yalnızca kendi çizimlerini düzenleyebilirsin"))
            }
        } else if (t === "lazer") {
            lazerGonder(x, y)
        }
        canliRev++
    }
    function hareket(x, y, basili) {
        const t = arac
        if (t === "lazer") { lazerGonder(x, y); return }
        if (!basili) return
        if (taslak && (t === "kalem" || t === "fosfor")) {
            const p = taslak.p
            if (Math.abs(p[p.length - 2] - x) + Math.abs(p[p.length - 1] - y) < 12) return
            p.push(x, y)
            bekleyen.push(x, y)
            canliKirli = true
            canliRev++
        } else if (taslak) {
            if (t === "dikdortgen" || t === "elips") {
                const ax = taslak.p[0], ay = taslak.p[1]
                // no Shift; no separate shortcut needed for square/circle
                taslak.p = [ax, ay, x, y]
            } else {
                taslak.p = [taslak.p[0], taslak.p[1], x, y]
            }
            canliKirli = true
            canliRev++
        } else if (t === "silgi") {
            silgiyle(x, y)
        } else if (t === "sec" && secili) {
            if (!surukle) ilkGonderim = true
            surukle = C.tasi(secili, x - tasiX, y - tasiY)
            canliKirli = true
            canliRev++
            annRev++
        }
    }
    function birak(x, y) {
        const t = arac
        if (taslak) {
            const it = taslak
            taslak = null
            if (t === "kalem" || t === "fosfor") {
                it.p = C.sadelestir(it.p, 18)
                ekle(it)
            } else {
                const kucuk = Math.abs(it.p[2] - it.p[0]) + Math.abs(it.p[3] - it.p[1]) < 60
                if (!kucuk) ekle(it)
                else activity.send("bitti", { i: it.i })
            }
        } else if (t === "silgi") {
            const ids = silinecek
            silinecek = ({})
            if (Object.keys(ids).length > 0) kaydet(sayfa, ogeler(ben, sayfa).filter(o => !ids[o.i]))
            annRev++
        } else if (t === "sec" && surukle) {
            const n = surukle
            surukle = null
            secili = n
            degistir(n)
        } else if (t === "lazer") {
            return
        }
        bekleyen = []
        canliRev++
    }
    function ciftTik(x, y) {
        if (arac !== "sec" && arac !== "metin") return
        const it = C.bul(ogeler(ben, sayfa), x, y, 120, oran)
        if (it && it.t === "metin") metniAc(it.p[0], it.p[1], it)
    }
    function silgiyle(x, y) {
        let degisti = false
        for (const it of ogeler(ben, sayfa)) {
            if (!silinecek[it.i] && C.vurus(it, x, y, 140, oran)) { silinecek[it.i] = true; degisti = true }
        }
        if (degisti) annRev++
    }
    function lazerGonder(x, y) {
        const simdi = Date.now()
        if (simdi - sonLazer < 50) return
        sonLazer = simdi
        activity.send("lazer", { d: docId, p: sayfa, x: x, y: y })
    }
    function lazerKapat() { activity.send("lazer", { d: docId, p: sayfa, kapat: true }) }
    onAracChanged: { if (metinKutusu.visible) metniBitir(true); lazerKapat() }

    function metniAc(x, y, mevcut) {
        metinKutusu.nx = x
        metinKutusu.ny = y
        metinKutusu.duzenlenen = mevcut
        metinGirdi.text = mevcut ? mevcut.s : ""
        if (mevcut) { renk = mevcut.c; secili = null }
        metinKutusu.visible = true
        metinGirdi.forceActiveFocus()
    }
    function metniBitir(kaydetsin) {
        if (!metinKutusu.visible) return
        metinKutusu.visible = false
        const s = metinGirdi.text.replace(/\s+$/, "")
        const eski = metinKutusu.duzenlenen
        root.forceActiveFocus()
        if (!kaydetsin) return
        if (eski) {
            if (s === "") { kaydet(sayfa, ogeler(ben, sayfa).filter(o => o.i !== eski.i)); return }
            const n = JSON.parse(JSON.stringify(eski))
            n.s = s
            n.c = renk
            degistir(n)
        } else if (s !== "") {
            ekle({ i: C.yeniKimlik(), t: "metin", c: renk, w: kalinlikDegeri("metin"), p: [metinKutusu.nx, metinKutusu.ny], s: s.slice(0, 2000) })
        }
    }

    // ================================================================ onay kutusu
    Popup {
        id: onayKutusu
        property string ne: ""
        property string soru: ""
        function sor(metin, neyi) { soru = metin; ne = neyi; open() }
        anchors.centerIn: parent
        width: Math.min(root.width - 40, 380)
        modal: true
        padding: 18
        background: Rectangle { radius: 12; color: Theme.popupBg; border.width: 1; border.color: Theme.borderStrong }
        contentItem: ColumnLayout {
            spacing: 14
            Text { Layout.fillWidth: true; text: onayKutusu.soru; wrapMode: Text.Wrap; color: Theme.text; font.pixelSize: 14 }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                PrimaryButton { implicitHeight: 34; variant: "secondary"; text: qsTr("Vazgeç"); onClicked: onayKutusu.close() }
                PrimaryButton {
                    implicitHeight: 34
                    variant: onayKutusu.ne === "yeni" ? "primary" : "danger"
                    text: onayKutusu.ne === "yeni" ? qsTr("Sunum seç") : qsTr("Sil")
                    onClicked: {
                        onayKutusu.close()
                        if (onayKutusu.ne === "yeni") root.yeniSunum()
                        else root.temizle(onayKutusu.ne)
                    }
                }
            }
        }
    }

    // ================================================================ components
    component AracDugmesi: Rectangle {
        id: ad
        property string simge: ""
        property string ipucu: ""
        property bool secik: false
        property bool etkin: true
        signal tiklandi()
        implicitWidth: 32
        implicitHeight: 32
        radius: 7
        color: secik ? Theme.accentSoft : adMa.containsMouse && etkin ? Theme.bg3 : "transparent"
        border.width: secik ? 1 : 0
        border.color: Theme.accent
        opacity: etkin ? 1 : 0.4
        Icon {
            visible: ad.simge !== ""
            anchors.centerIn: parent
            name: ad.simge
            size: 17
            color: ad.secik ? Theme.accentText : Theme.text
        }
        MouseArea {
            id: adMa
            anchors.fill: parent
            hoverEnabled: true
            enabled: ad.etkin
            cursorShape: Qt.PointingHandCursor
            onClicked: ad.tiklandi()
        }
        ToolTip.visible: adMa.containsMouse && ipucu !== ""
        ToolTip.text: ipucu
        ToolTip.delay: 500
    }
    component Donen: Icon {
        property int boyut: 20
        property color renk: Theme.textMuted
        name: "refresh"
        size: boyut
        color: renk
        RotationAnimation on rotation { from: 0; to: 360; duration: 1000; loops: Animation.Infinite; running: visible }
    }
    component Ayrac: Item {
        width: 13
        height: 32
        Rectangle { anchors.centerIn: parent; width: 1; height: 22; color: Theme.border }
    }
}
