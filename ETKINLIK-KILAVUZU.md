# Sona Etkinlik Geliştirme Kılavuzu

**Sürüm:** Sona 2.11 ve sonrası · **Etkinlik API sürümü:** 3 · **Arayüz dili:** QML/JavaScript (Qt 6.8)

Bu belge iki kişi için yazıldı:

1. **Sen (sunucu sahibi):** Bu belgeyi istediğin etkinliğin açıklamasıyla birlikte bir yapay zekâya (ChatGPT, Claude,
   Gemini…) verirsin. Yapay zekâ etkinliğin bütün dosyalarını yazar. Sen önce kendi bilgisayarında test edersin, sonra tek
   komutla sunucuya yüklersin. Arkadaşların **uygulamayı güncellemeden** etkinliği listede görür ve katılır; gereken
   dosyalar katılınca otomatik iner.
2. **Yapay zekâ (kodu yazacak olan):** Bölüm 2'den itibaren her şey senin için. Kurallara harfiyen uy; bu belgede
   olmayan bir API'yi uydurma.

---

## 0. Hızlı başlangıç (insan için)

**Yapay zekâya şöyle yaz:**

> Ekteki "Sona Etkinlik Geliştirme Kılavuzu"na harfiyen uyarak bir Sona etkinliği yaz.
> Etkinlik: *(buraya istediğini anlat: ne oynanacak, kaç kişi, kurallar, puanlama, süre, görünüm…)*
> Kimlik (klasör adı): *kelime-tahmin*
> Çıktıyı kılavuzun 11. bölümündeki biçimde ver.

**Sonra:**

1. Yapay zekânın verdiği dosyaları bilgisayarında bir klasöre kaydet, ör. `C:\Etkinlikler\kelime-tahmin\`
   (klasör adı = kimlik; içinde `activity.conf` ve `main.qml` olmalı). Dosyaları **UTF-8** olarak kaydet (Not Defteri'nde
   "Farklı kaydet → Kodlama: UTF-8").
2. **Kendi bilgisayarında dene:** Sona → başlıktaki oyun kolu düğmesi → en alttaki **Klasör seç** → klasörü seç.
   Etkinlik sahnede "TEST" etiketiyle açılır. Dosyayı her kaydettiğinde kendiliğinden yeniden yüklenir.
   Hata olursa kutucuktaki **⚠ konsol** düğmesi → **Kopyala** → yapay zekâya "şu hatayı düzelt" diye yapıştır.
3. **Sunucuya yükle** (PowerShell, proje klasöründe):
   ```powershell
   Set-ExecutionPolicy -Scope Process Bypass
   .\scripts\etkinlik-yukle.ps1 C:\Etkinlikler\kelime-tahmin
   ```
   Sunucunun ssh (root) şifresini bir kez sorar. "TAMAM … kuruldu" yazısını görünce bitti.
4. Herkes: oyun kolu düğmesi → listede yeni etkinlik → **Başlat** / **Katıl**.

Güncellemek için 3. adımı yeniden çalıştırman yeterli. Etkinlik o sırada açıksa kutucuktaki ⟳ düğmesi yeni sürümü indirir.

---

## 1. Sunucu bilgileri

| | |
|---|---|
| Sunucu IP adresi | `192.0.2.10` |
| Alan adı | `sona.example.com` |
| Sona portu | `7777` (TCP + UDP) |
| SSH | `root@192.0.2.10`, port `22` |
| Etkinlik klasörü | `/var/lib/telsiz/activities/<kimlik>/` (sahibi `telsiz` kullanıcısı) |
| Kalıcı etkinlik verisi | `/var/lib/telsiz/activity-data/<kimlik>.tsv` |
| Yönetim komutu | `sudo sona-admin …` (aşağıda) |
| Uygulamanın etkinlik önbelleği | `%APPDATA%\Telsiz\Telsiz\activities\` (Windows) |

Sunucu komutları (PuTTY'de ya da `ssh root@192.0.2.10 "<komut>"` ile):

```bash
sona-admin etkinlikler                       # kurulu etkinlikleri listele
sona-admin etkinlik-kur /root/paket.tar.gz   # kur / güncelle (klasör, .tar.gz ya da .zip)
sona-admin etkinlik-kur /root/paket.zip kimlik   # arşivde klasör yoksa kimliği ver
sona-admin etkinlik-sil kimlik               # kaldır
sona-admin etkinlik-veri-sil kimlik          # kalıcı verisini (rekorlar vb.) sıfırla
sona-admin kayit 100                         # sunucu günlüğü (etkinlik başlatma/bitirme satırları)
```

Sunucuyu yeniden başlatmak **gerekmez**: sunucu klasörü en fazla 5 saniyede bir tarar.

---

## 2. Etkinlik sistemi nasıl çalışır (yapay zekâ için özet)

- Sona; sesli sohbet, yazışma ve ekran paylaşımı uygulamasıdır. **Etkinlik**, sunucuda barındırılan küçük bir
  QML/JavaScript uygulamasıdır (oyun, yarışma, anket, ortak tahta…).
- Sunucuda aynı anda **tek bir etkinlik oturumu** çalışır. Biri listeden **Başlat** der; diğerleri **Katıl** der.
  Katılan herkes **katılımcıdır**; ayrı bir "izleyici" rolü yoktur (izleyici kavramı gerekiyorsa kendin tasarla).
- Katılınca uygulama paketin bütün dosyalarını sunucudan indirip önbelleğe koyar (SHA-256 doğrulamalı), sonra
  `main.qml`'i oluşturup sahnede, ekran paylaşımı kutucuğu gibi gösterir. Kutucuk küçük de olabilir (≈ 400×250)
  büyük de (tam ekran 4K). Kişi "Ayrıl" demedikçe etkinlik **arka planda çalışmaya devam eder**: sahne gizli olsa da
  zamanlayıcılar ve sinyaller çalışır.
- Katılımcılar arasında **iki iletişim yolu** vardır:
  1. **Paylaşılan durum (store):** Sunucuda tutulan anahtar → JSON değer deposu. Değişiklikler bütün katılımcılara
     yayılır. **Sonradan katılan ya da bağlantısı kopup dönen kişi durumun tamamını alır.** Oyunun asıl durumu burada
     olmalıdır.
  2. **Anlık olaylar (events):** Saklanmayan mesajlar. Yalnızca o an katılımcı olanlara gider. Hızlı ve sık şeyler
     için (fare izi, çizgi parçası, "tıkladım" efekti, sohbet baloncuğu).
- **Ev sahibi (host):** Başlatan kişidir. Ev sahibi ayrılırsa ev sahipliği katılma sırasındaki bir sonraki kişiye geçer.
  Herkes ayrılınca oturum biter ve durum silinir (`kalici/` anahtarları hariç).
- Sunucu oyun mantığı **çalıştırmaz**; yalnızca durumu saklar ve iletir. Mantık istemcilerde çalışır. Hakemlik
  gereken işleri (zamanlayıcı, tur geçişi, puan hesaplama) **yalnızca ev sahibi** yapar ve sonucu duruma yazar.
- Herkesin istemcisi aynı kodu çalıştırır; durumu herkes okuyabilir. Gizli bilgi (ör. kartlar) gerekiyorsa
  olayları `to` ile kişiye özel gönder.

---

## 3. Paket yapısı

```
kelime-tahmin/               ← klasör adı = kimlik: yalnızca a-z 0-9 - _ (en fazla 32, küçük harf)
├── activity.conf            ← zorunlu
├── main.qml                 ← zorunlu giriş dosyası (kökü bir Item)
├── kelimeler.json           ← isteğe bağlı veri dosyaları
├── KartBileseni.qml         ← isteğe bağlı ek bileşenler (aynı klasördeki .qml dosyaları otomatik tip olur)
├── yardimci.js              ← isteğe bağlı JS kitaplığı
└── ses/dogru.wav            ← resim/ses (png, jpg, svg, wav, mp3…)
```

Sınırlar: en fazla **256 dosya**, dosya başına **8 MB**, toplam **32 MB**. Nokta ile başlayan dosya/klasörler pakete
girmez. Türkçe karakterli dosya adı kullanma (içerikte Türkçe serbest).

### activity.conf

```ini
# Sona etkinlik paketi (yorumlar ayrı satırda, # ile başlar)
# listede görünen ad (en fazla 64 karakter)
name = Kelime Tahmin
# kısa açıklama (en fazla 400 karakter)
description = Bir kişi anlatır, diğerleri tahmin eder. Hızlı bilen daha çok puan alır.
# bir emoji ya da Sona simge adı (ör. trophy)
icon = 💬
entry = main.qml
min_players = 2
# 1–64
max_players = 12
# gereken en düşük etkinlik API sürümü: dosya yükleme/indirme kullanıyorsan 3, kullanmıyorsan 2
api = 2
```

`icon` için bir emoji (`🎯`, `🃏`, `🧠`…) ya da Sona simge adı (`trophy`, `gamepad`, `palette`, `grid`, `star`,
`rocket`…; tam liste Bölüm 5.6'da) yaz.

---

## 4. main.qml kuralları

### 4.1 İskelet (bunu temel al)

```qml
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Telsiz                     // Sona teması ve bileşenleri: Theme, Avatar, PrimaryButton, IconButton, Icon, TextInputField

Item {
    id: root
    // Boyutu Sona verir (kutucuğun içi). Kökte width/height/anchors AYARLAMA.

    // Paylaşılan durumu bağlamalarda activity.store üzerinden oku (değişince yeniden hesaplanır)
    readonly property var st: activity.store
    readonly property string asama: st.asama || "lobi"

    Rectangle { anchors.fill: parent; color: Theme.bg1 }       // arka plan

    ColumnLayout {
        anchors.centerIn: parent
        spacing: 12
        Text { text: qsTr("Merhaba %1").arg(activity.me); color: Theme.text; font.pixelSize: 22 }
        PrimaryButton {
            visible: activity.isHost
            text: qsTr("Başlat")
            onClicked: activity.set("asama", "oyun")
        }
    }

    Connections {
        target: activity
        function onEventReceived(from, type, data) { /* anlık olaylar */ }
        function onParticipantLeft(name) { /* ayrılan oyuncuyu oyundan düş */ }
    }
}
```

### 4.2 Zorunlu kurallar

1. Kök öğe `Item` olmalı (Window, ApplicationWindow, Dialog **olamaz**). Kökün boyutunu/çapasını ayarlama.
2. **Şu adları özellik (`property`) adı olarak KULLANMA** — Item'ın kendi özellikleridir, çakışınca etkinlik açılmaz
   ("Cannot override FINAL property") ya da sessizce bozulur:
   `x y z width height left right top bottom horizontalCenter verticalCenter baseline data children resources parent
   state states transitions visible enabled opacity scale rotation clip focus anchors palette transform smooth
   antialiasing layer implicitWidth implicitHeight objectName`.
   Bunun yerine Türkçe ya da önekli adlar kullan: `skor`, `kalan`, `oyunDurumu`, `ustBosluk`…
   (Sinyal işleyicisi parametresi olarak `data` gibi adlar sorun değil.)
3. JS'te `final`, `enum`, `implements`, `package`, `interface` gibi ayrılmış sözcükleri değişken/parametre adı yapma.
4. Ağ erişimi yok: `XMLHttpRequest`, `fetch`, `WebSocket`, `Qt.openUrlExternally` kullanma. Bütün iletişim `activity`
   üzerinden. Paket dosyalarını `activity.readJson()` / `readText()` ile ya da göreli yolla (`Image { source: "resim.png" }`) oku.
5. Yalnızca şu modülleri içe aktar: `QtQuick`, `QtQuick.Controls`, `QtQuick.Layouts`, `QtQuick.Shapes`,
   `QtQuick.Particles`, `QtQuick.Effects` (MultiEffect), `QtQuick.Window`,
   `QtQml.Models`, `Telsiz`, ve paket içindeki dosyalar (`import "yardimci.js" as Y`). Başka modül (ör. `QtMultimedia`) kullanılamaz; etkinlik açılmaz. Ses için `activity.playSound()`.
   Sürüm numarası yazma (`import QtQuick 2.15` değil `import QtQuick`).
6. Qt 6.8 sözdizimi: sinyal işleyicilerinde parametreleri `function onX(a, b) { }` biçiminde ya da `onClicked: (mouse) => {}`
   ile al. `Connections { function onEventReceived(from, type, data) {} }` biçimini kullan (eski `onEventReceived:` değil).
7. Değerler JSON olarak taşınır: sayı, metin, bool, null, dizi, düz nesne. `undefined`, fonksiyon, Date, QML nesnesi
   **gönderme** (Date yerine `activity.now()` sayısı). Tamsayılar karşı tarafa `double` olarak gelir (JS'te fark etmez).
8. `activity.store` her okunduğunda **kopya**dır: `activity.store.x.push(1)` hiçbir şeyi değiştirmez. Değiştirmek için
   yeni değeri hazırlayıp `activity.set("x", yeniDeger)` çağır.
9. `set()` / `send()` **eşzamansızdır**: çağrıdan hemen sonra `activity.store` henüz eski değeri gösterir; değişiklik
   sunucudan döndüğünde (`onStateChanged`, `onStoreChanged`) gelir. Arka arkaya hesap yapacaksan yerel değişkende tut.
10. Saniyede **en fazla 60** `set`+`send` (kişi başı); fazlasında çağrı `false` döner ve `limited()` sinyali gelir. Fare hareketi gibi akışları biriktirip
    ~20 Hz'de gönder. Tek değer en fazla ~60 KB, anahtar en fazla 128 karakter, en fazla 1024 anahtar, toplam 2 MB.
11. Yazı ve renkler için `Theme` kullan (açık/koyu tema otomatik uyar). Sabit renk gerekiyorsa her iki temada okunur seç.
12. Kutucuk boyutu değişebilir: düzeni `width`/`height`'e göre uyarla (Layout'lar, `Math.min(width, height)` ile ölçek).
    En küçük durumda (≈ 400×250) de kullanılabilir olsun; gerekirse `Flickable` ile kaydır.
13. Klavye kullanan oyunlarda tıklayınca odağı al: `MouseArea { onClicked: oyunAlani.forceActiveFocus() }` ve
    `Item { id: oyunAlani; focus: true; Keys.onPressed: (e) => { … } }`. Metin kutuları için `TextInputField` kullan.
14. Kullanıcıya görünen bütün metinler Türkçe olsun ve `qsTr("…")` içinde yazılsın.

---

## 5. `activity` API'si (tam başvuru)

> **API 4 (deneysel):** yetenek listesi (`capabilities`), `set/remove/removePrefix/saveLocal` artık `bool` döner,
> `playSound`, `saveLocal` kotası (256 anahtar, 256 KB). Sunucudan gelen paket ilk çalıştırmada ve her içerik
> değişiminde kullanıcıdan onay ister. Etkinlik ortamı kısıtlıdır ama **sandbox değildir**. Güncel başvuru:
> `sdk/API.md` (İngilizce).

Etkinlik kodunda iki global nesne vardır: **`activity`** (aşağıda) ve avatarların çalışması için kısıtlı bir **`app`**
(doğrudan kullanma). Uygulamanın başka nesnesine erişim yoktur.

### 5.1 Özellikler

| Özellik | Tür | Açıklama |
|---|---|---|
| `activity.me` | string | Benim adım (katılımcı listesindeki yazımıyla). |
| `activity.participants` | string[] | Katılımcılar, katılma sırasıyla. Değişince `participantsChanged`. |
| `activity.host` | string | Ev sahibi. Ayrılırsa sıradakine geçer (`hostChanged`). |
| `activity.isHost` | bool | Ev sahibi ben miyim. Bağlamalarda kullanılabilir. |
| `activity.starter` | string | Etkinliği başlatan kişi. |
| `activity.maxPlayers` | int | activity.conf'taki üst sınır. |
| `activity.store` | object | Paylaşılan durumun tamamı (kopya). Her değişiklikte yenilenir; **bağlamalarda bunu kullan**. |
| `activity.visible` | bool | Kutucuk şu an ekranda mı (sahne gizli / pencere küçültülmüş ise false). Ağır animasyonları durdurmak için. |
| `activity.testMode` | bool | Klasörden test kipinde mi (tek kişi, sunucusuz). |
| `activity.apiVersion` | int | Uygulamanın etkinlik API sürümü (şu an 4). |
| `activity.id`, `name`, `version` | string | Paket kimliği, adı, sürüm özeti. |
| `activity.baseUrl` | string | Paketin önbellekteki klasörünün `file:///…/` adresi. |

### 5.2 Yöntemler

```js
// --- paylaşılan durum (sunucuda; herkese yayılır, sonradan gelenlere de gider)
activity.set(anahtar, değer)          // değer: JSON uyumlu her şey. true döner (sınır aşılırsa false)
activity.remove(anahtar)
activity.get(anahtar, varsayılan)     // anlık okuma (bağlamalarda değil, fonksiyon içinde kullan)
activity.keys("onek/")                // önekle başlayan anahtarlar (sıralı)
activity.store.anahtar                // bağlamalarda okuma (ör. text: activity.store.skor || 0)

// --- anlık olaylar (saklanmaz)
activity.send(tür, veri)              // bütün katılımcılara, GÖNDEREN DAHİL
activity.send(tür, veri, "ayse")      // yalnızca ayse'ye (büyük/küçük harf fark etmez)
//   tür: en fazla 64 karakter metin; veri: JSON uyumlu

// --- zaman
activity.now()                        // sunucuyla eşitlenmiş saat (ms, Unix). Herkeste ±birkaç ms aynı.
                                      // Geri sayım: bitiş = activity.now() + 30000 durumda saklanır,
                                      // herkes kalan = bitiş - activity.now() hesaplar.

// --- paket dosyaları
activity.readJson("sorular.json")     // nesne/dizi; hata olursa undefined (hata konsola düşer)
activity.readText("kelimeler.txt")    // metin (UTF-8)
activity.fileUrl("ses/dogru.wav")     // tam adres (genelde göreli yol yeterli: source: "ses/dogru.wav")

// --- bu bilgisayarda kalıcı (kişisel; başkası görmez) — ör. kişisel rekor, ses ayarı
activity.saveLocal("rekor", 1200)
activity.loadLocal("rekor", 0)

// --- diğer
activity.isMe(ad)                     // ad benim adım mı (büyük/küçük harf duyarsız) — ad karşılaştırmada BUNU kullan
activity.avatarFor(ad)                // Avatar { name: ad; desc: activity.avatarFor(ad) }
activity.toast("Metin")               // Sona'nın alt bildirim baloncuğu (kısa bilgi)
activity.log("ayıklama satırı")       // kutucuktaki konsola yazar (console.log da konsola düşer)
activity.leave()                      // etkinlikten ayrıl (kutucuk kapanır)
```

### 5.3 Sinyaller

```qml
Connections {
    target: activity
    function onEventReceived(from, type, data) { }   // send() ile gelen olay (from: gönderen adı)
    function onStateChanged(key, value, by) { }      // bir anahtar değişti (value null ise silindi; by: değiştiren)
    function onStoreChanged() { }                    // durum değişti (herhangi bir anahtar)
    function onParticipantJoined(name) { }
    function onParticipantLeft(name) { }
    function onParticipantsChanged() { }
    function onHostChanged() { }                     // ev sahibi değişti (activity.isHost'a bak)
    function onVisibleChanged() { }
}
```

### 5.4 Dosyalar (API 3): kullanıcıdan dosya al, herkese dağıt

Etkinlikler kullanıcının bilgisayarından dosya isteyebilir (sunum, resim, PDF, ses…). Dosya sunucuya yüklenir,
**yalnızca o etkinlik oturumu boyunca** saklanır ve katılımcılar indirebilir. Oturum bitince (herkes ayrılınca) ya da
`deleteFile` ile sunucudan silinir; uygulamalar da indirdikleri kopyaları siler.

```js
// 1) Dosya seçtir ve yükle (seçici uygulamanın kendisi açar; etkinlik kodu bilgisayardaki dosyaları göremez)
const etiket = activity.pickAndUpload({
    title: qsTr("Sunum seç"),
    filters: [qsTr("Sunumlar (*.pptx *.ppt *.odp *.pdf)"), qsTr("Tüm dosyalar (*)")],
    convert: "slides"       // "slides": sunucu PowerPoint/ODP/PDF'i sayfa resimlerine çevirir; "" ya da yok: olduğu gibi
})
// 0 dönerse katılımcı değilsin. Sinyaller: uploadProgress(etiket, 0..1), uploadFinished(etiket, dosyaKimliği),
// uploadFailed(etiket, hata), uploadCanceled(etiket)  (kullanıcı seçiciyi kapattı)

// 2) Sunucu dosyayı "_dosya/<kimlik>" ortak durum anahtarıyla herkese duyurur (bu anahtarı yalnızca sunucu yazar):
//    { id, name, size, uploader, kind: "slides" | "raw", status: "donusturuluyor" | "hazir" | "hata", error,
//      width, height,               // slides: sayfa resmi boyutu (px, genişlik 1920)
//      pages: [{ id, size }, ...] }  // slides: her sayfa ayrı dosya (JPEG); raw: tek öğe, id = dosyanın kendisi
//    Dosya kimliğini paylaşmak için yükleyen bunu kendi anahtarına yazar: activity.set("sunum", { doc: dosyaKimliği })

// 3) İndir (önbelleğe). Hazırsa hemen fileReady gelir.
activity.downloadFile(sayfa.id)          // sinyaller: downloadProgress(id, 0..1), fileReady(id, url), downloadFailed(id, hata)
activity.localFileUrl(sayfa.id)          // indirilmişse "file:///..." adresi, yoksa ""
Image { source: url }                    // indirilen resmi göster

// 4) Sil (yükleyen, başlatan ya da ev sahibi): sunucudan ve herkesten kalkar, "_dosya/<kimlik>" anahtarı silinir
activity.deleteFile(dosyaKimliği)

// Toplu temizlik: öneki tutan bütün anahtarları TEK mesajla sil (döngüde remove() saniye sınırına takılır)
activity.removePrefix("c/" + belgeKimligi + "/")
```

Kurallar: dosya en fazla **200 MB**; dosya kimlikleri büyük sayılardır (JS `number` olarak güvenle taşınır, anahtar
yaparken `String(kimlik)`); `_` ile başlayan anahtarları etkinlik yazamaz. Dönüştürme birkaç saniye sürer, en fazla
300 sayfa. Sayfa resmini gösterirken `Image { sourceSize.width: ...; asynchronous: true }` kullan.
Kullanıcıya indirmeden önce sormak gerekiyorsa (ör. büyük dosya) toplam boyutu `pages[].size` toplamından hesapla.
Test kipinde (klasörden) yalnızca dönüştürmesiz (`convert: ""`) yükleme taklit edilir.

### 5.5 Kalıcı anahtarlar (`kalici/` öneki)

`kalici/` ile başlayan anahtarlar (ör. `kalici/rekorlar`, `kalici/gecmis`) etkinlik bitince **silinmez**; sunucu
diske yazar ve etkinlik bir dahaki sefer başlatıldığında durumla birlikte geri yükler. Tüm zamanların puan tablosu,
son oyunlar, istatistikler için kullan. Diğer bütün anahtarlar oturum bitince silinir.
Sıfırlamak: `sona-admin etkinlik-veri-sil <kimlik>`.

### 5.6 Sona bileşenleri (`import Telsiz`)

| Bileşen | Kullanım |
|---|---|
| `Theme` (tekil) | Renkler: `bg0` (en koyu) `bg1` (etkinlik zemini) `bg2` `bg3` `bg4` (kart/düğme tonları), `border`, `borderStrong`, `text`, `textDim`, `textMuted`, `accent`, `accentSoft`, `accentText`, `success`, `danger`, `dangerSoft`, `warning`, `live`. Ayrıca `isLight` (açık tema mı), `emojiFont` (emoji metinleri için `font.family`), `radius` (10), `animFast` (120), `animNormal` (220). |
| `PrimaryButton` | `text`, `icon` (simge adı), `variant`: `"primary" \| "secondary" \| "danger" \| "ghost"`, `busy`, `enabled`; sinyal `clicked()`. Varsayılan boyut 110×42; `implicitHeight`/`implicitWidth` ile küçült. |
| `IconButton` | `icon`, `iconSize`, `iconColor`, `highlighted`, `tooltip`; sinyal `clicked()`. Boyut: `implicitWidth`/`implicitHeight`. |
| `Icon` | `name`, `size`, `color`. Çizgi simge. |
| `Avatar` | `name`, `desc: activity.avatarFor(name)`, `size`, `showRing: false`. Kişinin profil resmi/emojisi/baş harfi. |
| `TextInputField` | Tema uyumlu metin kutusu: `text`, `placeholder`, `label`, `password`, sinyal `accepted()`; iç `TextField`'e `field` ile eriş (`field.maximumLength: 40`, `field.forceActiveFocus()`). |
| `ThinScrollBar` | `ScrollBar.vertical: ThinScrollBar {}` |

Simge adları (`Icon`, `PrimaryButton.icon`, `IconButton.icon`, `activity.conf` icon):
`mic micOff headphones headphonesOff settings monitor screenShare screenStop window logout phoneDown hash at volume
volumeOff copy external minus grip more bell music sparkle droplet search command plus x send maximize minimize grid
focus eye eyeOff users user server trash chevronDown chevronRight chevronUp panelRight signal lock check checkCheck
radio wave keyboard info alert activity edit message paperclip smile file download upload pause play folder image
refresh gamepad film book code coffee star heart flame rocket trophy briefcase megaphone globe home palette bot zap
shield calendar sun moon camera square circle text eraser undo redo arrowUpRight pointer highlighter pen presentation`
(son 11 simge API 3 ile geldi)

QtQuick.Controls öğeleri (Slider, ComboBox, CheckBox…) "Basic" stilindedir; renklerini `Theme` ile ayarla ya da Sona
bileşenlerini tercih et.

---

## 6. Tasarım kalıpları (doğru çalışan çok oyunculu etkinlik için)

**6.1 Aşamalar durumda dursun.** `asama: "lobi" | "oyun" | "sonuc"` gibi tek bir anahtar; ekran ona göre değişir.
Sonradan katılan kişi doğru ekranı otomatik görür.

**6.2 Hakem = ev sahibi.** Zamanlayıcı, tur geçişi, puan hesabı, rastgele seçim yalnızca `activity.isHost` olan istemcide
çalışır ve sonucu duruma yazar. Örnek:

```qml
Timer {
    interval: 250; repeat: true
    running: activity.isHost && root.asama === "oyun"
    onTriggered: if (activity.now() >= root.st.bitis) root.turuBitir()
}
```

Ev sahibi ayrılınca yeni ev sahibinin `isHost`'u true olur ve aynı Timer onda çalışmaya başlar; durum sunucuda olduğu
için oyun kaldığı yerden sürer. Hakem kodun, durumun "yarım" kalabileceğini hesaba katsın (ör. tur bitmiş ama puan
yazılmamış) — tek bir `set` ile atomik yaz.

**6.3 Herkes kendi anahtarına yazsın.** Cevap/oy/hamle: `activity.set("cevap/" + activity.me.toLowerCase(), {...})`.
Böylece iki kişinin aynı anda yazması birbirini ezmez. Hakem `activity.participants` üzerinden toplar.

**6.4 Tur kimliği kullan.** Her yeni tur/oyunda `tur: activity.now()` gibi benzersiz bir sayı yaz; oyuncu cevaplarına
da ekle. Böylece önceki turdan kalan cevaplar yanlışlıkla sayılmaz.

**6.5 Sırayla oynanan oyunlarda tek anahtar.** Tahta + sıra + kazanan aynı nesnede: `activity.set("oyun", yeniOyun)`.
Yalnızca sırası gelen yazar.

**6.6 Süreler `activity.now()` ile.** Bitiş anını (sunucu ms) durumda sakla; herkes kalan süreyi kendisi hesaplar ve
250 ms'lik bir Timer ile ekranı tazeler. `Date.now()` kullanma (bilgisayar saatleri farklı olabilir).

**6.7 Hızlı akışlar olayla.** Çizim, imleç, sürükleme: `send` ile ~20 Hz. Sonradan katılanın geçmişi görmesi
gerekiyorsa: yeni gelen `send("merhaba", {})` gönderir, ev sahibi `send("gecmis", veri, from)` ile yanıtlar
(60 KB'tan büyükse parçala).

**6.8 Ayrılanları düşün.** `onParticipantLeft` ile sırası gelen kişi ayrıldıysa sırayı atla; puan tablosunda ayrılanları
soluk göster. Oyuncu sayısı `min_players` altına düşerse lobiye dön.

**6.9 İzleyiciler.** `max_players` küçük bir oyun (ör. 2 kişilik) bile olsa daha fazla kişi katılabilsin isteniyorsa
`max_players`'ı büyük tut ve "oyuncu koltukları"nı durumda yönet (`oyun.oyuncular`); diğerleri izler.

**6.10 Ses.** `activity.playSound("ses/dogru.wav")` (paket içindeki `.wav`, en çok 16 farklı dosya).
Kısa WAV kullan. Sesi yalnızca `activity.visible` iken çal ya da kullanıcıya kapatma düğmesi ver
(`activity.saveLocal("ses", false)`).

**6.11 Performans.** `activity.store` her okunuşta bütün durumu JS nesnesine çevirir; anahtar sayısı yüzleri bulan
etkinliklerde (ör. sayfa başına çizim) `store` yerine `onStateChanged(key, value)` ile kendi JS sözlüğünü güncelle ve
başlangıçta `activity.keys("onek/")` + `activity.get()` ile doldur (bkz. `sunum`). Canvas kullanıyorsan iki katman
kullan: kaydedilmişler (seyrek yeniden çizilir) ve canlı/taslak (sık).

**6.12 Dosya isteyen etkinlik.** Başlatan için ilk ekran "Dosya seç" olsun (`Component.onCompleted`'da seçiciyi
otomatik aç); yükleme sürerken `activity.set("yukleme", { by, yuzde })` ile diğerlerine ilerleme göster;
`uploadFinished` gelince dosya kimliğini duruma yaz; `_dosya/<kimlik>` "hazir" olunca diğerlerine "İndirilsin mi?"
sor; eski dosyayı değiştirirken önce yenisini yükle, sonra `deleteFile(eski)` + `removePrefix` ile eskiye ait
anahtarları temizle.

---

## 7. Tam örnek: Hızlı Anket (yalnız bu kılavuzdaki örnek; sunucuyla paket olarak gelmez)

Paylaşılan durum, kişiye özel anahtarlar, `activity.now()` ile geri sayım, ev sahibi devri ve `kalici/` geçmişi
gösterir.

`anket/activity.conf`
```ini
# Sona etkinlik paketi — rehberdeki örnek
name = Hızlı Anket
description = Soru sor, seçenekleri yaz, herkes oylasın. Sonuçlar canlı güncellenir, son anketler saklanır.
icon = 📊
entry = main.qml
min_players = 1
max_players = 64
api = 2
```

`anket/main.qml`
```qml
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Telsiz

// Hızlı Anket — Sona etkinlik örneği (ETKINLIK-KILAVUZU.md'deki başvuru örneği)
//
// Paylaşılan durum:
//   soru            { n, metin, secenekler: [..], bitis: sunucu ms, sahip: ad, bitti: bool }
//   oy/<küçük ad>   { n, s }         kişinin oyu (herkes yalnızca kendi anahtarına yazar)
//   kalici/gecmis   [ { metin, secenekler, oylar: [..], tarih } ]   son 10 anket — etkinlik kapansa da saklanır
Item {
    id: root

    // ------------------------------------------------------------ durum
    readonly property var st: activity.store
    readonly property var soru: st.soru || null
    readonly property bool acik: soru !== null && !soru.bitti
    readonly property var gecmis: st["kalici/gecmis"] || []
    property double simdi: activity.now()
    Timer { interval: 250; running: true; repeat: true; onTriggered: root.simdi = activity.now() }
    readonly property int kalan: acik ? Math.max(0, Math.ceil((soru.bitis - simdi) / 1000)) : 0

    function oyOf(ad) {
        const o = st["oy/" + ad.toLowerCase()]
        return o && soru && o.n === soru.n ? o.s : -1
    }
    readonly property int benimOyum: soru ? oyOf(activity.me) : -1
    readonly property var sayilar: {
        const c = soru ? soru.secenekler.map(() => 0) : []
        for (const p of activity.participants) {
            const s = oyOf(p)
            if (s >= 0 && s < c.length) c[s]++
        }
        return c
    }
    readonly property int toplam: sayilar.reduce((a, b) => a + b, 0)

    // ------------------------------------------------------------ işlemler
    function baslat(metin, secenekler, saniye) {
        activity.set("soru", {
            n: Date.now(), metin: metin, secenekler: secenekler,
            bitis: activity.now() + saniye * 1000, sahip: activity.me, bitti: false
        })
    }
    function oyVer(i) {
        if (!acik) return
        activity.set("oy/" + activity.me.toLowerCase(), { n: soru.n, s: i })
    }
    function bitir() {
        if (!acik) return
        const g = gecmis.slice(0, 9)
        g.unshift({ metin: soru.metin, secenekler: soru.secenekler, oylar: sayilar, tarih: activity.now() })
        activity.set("kalici/gecmis", g)
        activity.set("soru", Object.assign({}, soru, { bitti: true }))
    }
    // Süre dolunca anketi bir kez kapat: sahibi, sahibi ayrıldıysa ev sahibi
    Timer {
        interval: 500; repeat: true
        running: root.acik && (activity.isMe(root.soru.sahip)
                 || (activity.participants.indexOf(root.soru.sahip) < 0 && activity.isHost))
        onTriggered: if (root.simdi >= root.soru.bitis) root.bitir()
    }

    // ------------------------------------------------------------ görünüm
    Rectangle { anchors.fill: parent; color: Theme.bg1 }

    Flickable {
        anchors.fill: parent
        anchors.margins: 16
        contentHeight: col.implicitHeight
        clip: true
        ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: col
            width: Math.min(parent.width, 640)
            x: (parent.width - width) / 2
            spacing: 12

            // --- açık anket
            ColumnLayout {
                visible: root.acik
                Layout.fillWidth: true
                spacing: 10
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: root.soru ? root.soru.metin : ""
                        color: Theme.text
                        font.pixelSize: 22
                        font.weight: Font.Bold
                        wrapMode: Text.Wrap
                    }
                    Rectangle {
                        width: 52; height: 52; radius: 26
                        color: root.kalan <= 5 ? Theme.dangerSoft : Theme.accentSoft
                        Text { anchors.centerIn: parent; text: root.kalan; color: Theme.text; font.pixelSize: 18; font.weight: Font.Bold }
                    }
                }
                Text {
                    text: qsTr("%1 sordu · %2 oy · oyunu süre bitene kadar değiştirebilirsin").arg(root.soru ? root.soru.sahip : "").arg(root.toplam)
                    color: Theme.textMuted
                    font.pixelSize: 12
                }
                Repeater {
                    model: root.soru ? root.soru.secenekler : []
                    delegate: SecenekCubugu {
                        required property int index
                        required property string modelData
                        Layout.fillWidth: true
                        metin: modelData
                        sayi: root.sayilar[index] || 0
                        oran: root.toplam > 0 ? (root.sayilar[index] || 0) / root.toplam : 0
                        secili: root.benimOyum === index
                        tiklanabilir: true
                        onTiklandi: root.oyVer(index)
                    }
                }
                PrimaryButton {
                    visible: activity.isMe(root.soru ? root.soru.sahip : "") || activity.isHost
                    Layout.alignment: Qt.AlignRight
                    implicitHeight: 32
                    variant: "secondary"
                    text: qsTr("Şimdi bitir")
                    onClicked: root.bitir()
                }
            }

            // --- yeni anket formu
            ColumnLayout {
                id: formu
                visible: !root.acik
                Layout.fillWidth: true
                spacing: 8
                Text { text: qsTr("Yeni anket"); color: Theme.text; font.pixelSize: 20; font.weight: Font.Bold }
                TextInputField {            // Sona'nın tema uyumlu metin kutusu
                    id: soruAlani
                    Layout.fillWidth: true
                    placeholder: qsTr("Soru (ör. Bu akşam ne oynayalım?)")
                    field.maximumLength: 200
                }
                property int adet: 3            // görünen seçenek alanı sayısı (en fazla 6)
                Repeater {
                    id: secenekAlanlari
                    model: 6
                    delegate: TextInputField {
                        required property int index
                        visible: index < formu.adet
                        Layout.fillWidth: true
                        placeholder: qsTr("Seçenek %1").arg(index + 1)
                        field.maximumLength: 80
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    PrimaryButton {
                        implicitHeight: 30; implicitWidth: 120
                        variant: "ghost"
                        text: qsTr("+ Seçenek")
                        enabled: formu.adet < 6
                        onClicked: formu.adet++
                    }
                    Item { Layout.fillWidth: true }
                    Repeater {
                        model: [30, 60, 120]
                        delegate: PrimaryButton {
                            required property int modelData
                            implicitHeight: 30; implicitWidth: 74
                            variant: sure.deger === modelData ? "primary" : "secondary"
                            text: qsTr("%1 sn").arg(modelData)
                            onClicked: sure.deger = modelData
                        }
                    }
                    QtObject { id: sure; property int deger: 60 }
                }
                PrimaryButton {
                    Layout.fillWidth: true
                    icon: "play"
                    text: qsTr("Anketi başlat")
                    onClicked: {
                        const secenekler = []
                        for (let i = 0; i < formu.adet; ++i) {
                            const t = secenekAlanlari.itemAt(i).text.trim()
                            if (t !== "") secenekler.push(t)
                        }
                        if (soruAlani.text.trim() === "" || secenekler.length < 2) {
                            activity.toast(qsTr("Bir soru ve en az iki seçenek yaz"))
                            return
                        }
                        root.baslat(soruAlani.text.trim(), secenekler, sure.deger)
                        soruAlani.text = ""
                        for (let i = 0; i < secenekAlanlari.count; ++i) secenekAlanlari.itemAt(i).text = ""
                        formu.adet = 3
                    }
                }
            }

            // --- geçmiş (kalıcı)
            Text {
                visible: root.gecmis.length > 0
                Layout.topMargin: 10
                text: qsTr("SON ANKETLER")
                color: Theme.textMuted
                font.pixelSize: 11
                font.weight: Font.Bold
                font.letterSpacing: 0.6
            }
            Repeater {
                model: root.gecmis
                delegate: Rectangle {
                    id: kart
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: gCol.implicitHeight + 20
                    radius: 10
                    color: Theme.bg2
                    border.width: 1
                    border.color: Theme.border
                    ColumnLayout {
                        id: gCol
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 6
                        Text { text: modelData.metin; color: Theme.text; font.pixelSize: 14; font.weight: Font.DemiBold; wrapMode: Text.Wrap; Layout.fillWidth: true }
                        Repeater {
                            model: modelData.secenekler
                            delegate: SecenekCubugu {
                                required property int index
                                required property string modelData
                                readonly property var oylar: kart.modelData.oylar
                                readonly property int toplamOy: oylar.reduce((a, b) => a + b, 0)
                                Layout.fillWidth: true
                                kompakt: true
                                metin: modelData
                                sayi: oylar[index] || 0
                                oran: toplamOy > 0 ? (oylar[index] || 0) / toplamOy : 0
                            }
                        }
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------ bileşen
    component SecenekCubugu: Rectangle {
        id: sc
        property string metin
        property int sayi: 0
        property real oran: 0
        property bool secili: false
        property bool tiklanabilir: false
        property bool kompakt: false
        signal tiklandi()
        implicitHeight: kompakt ? 28 : 46
        radius: 8
        color: Theme.bg2
        border.width: secili ? 2 : 1
        border.color: secili ? Theme.accent : Theme.border
        clip: true
        Rectangle {
            width: parent.width * sc.oran
            height: parent.height
            radius: 8
            color: sc.secili ? Theme.accentSoft : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.07)
            Behavior on width { NumberAnimation { duration: 250; easing.type: Easing.OutCubic } }
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            Text { text: sc.metin; color: Theme.text; font.pixelSize: sc.kompakt ? 12 : 15; elide: Text.ElideRight; Layout.fillWidth: true }
            Text { text: sc.sayi + " · %" + Math.round(sc.oran * 100); color: Theme.textDim; font.pixelSize: sc.kompakt ? 11 : 13 }
        }
        MouseArea {
            anchors.fill: parent
            enabled: sc.tiklanabilir
            cursorShape: Qt.PointingHandCursor
            onClicked: sc.tiklandi()
        }
    }
}
```

Çalışan ikinci bir örnek: `server/activities/cizim` (ortak beyaz tahta; Canvas, yüksek frekanslı olaylar, sonradan gelene geçmiş gönderme).

---

## 8. Test etme

**Kendi bilgisayarında (sunucuya yüklemeden):** Sona → oyun kolu düğmesi → **Klasör seç**.
- Tek kişilik, sunucusuz bir oturum açılır: `participants = [ben]`, `isHost = true`, `set` ve `send` yalnızca sana döner.
- Klasördeki bir dosyayı kaydettiğinde etkinlik **kendiliğinden yeniden yüklenir** (durum korunur; sıfırlamak için
  kutucuktaki ✕ ile kapatıp yeniden aç).
- Kutucuktaki **konsol** düğmesi (hata varsa kırmızı ⚠ ve sayı): QML hataları, JS hataları (`TypeError`,
  `ReferenceError`), `console.log` ve `activity.log` satırları. **Kopyala** → yapay zekâya yapıştır.
- Sunucuda bir etkinliğe katılmışken test açılmaz (önce ayrıl).

**Çok kişili test:** Sunucuya yükle (Bölüm 9), bir arkadaşınla birlikte başlat/katıl. Konsol orada da çalışır.

---

## 9. Sunucuya yükleme

### A) Tek komut (önerilen) — Windows PowerShell

Proje klasöründe (`YOUR_PROJECT_DIR`):

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\scripts\etkinlik-yukle.ps1 C:\Etkinlikler\kelime-tahmin
```

Betik: klasörü denetler (activity.conf, giriş dosyası, sınırlar, sık yapılan QML hataları için uyarı) → paketler →
`root@192.0.2.10`'e ssh ile gönderir → sunucuda `sona-admin etkinlik-kur` çalıştırır. ssh şifresi bir kez sorulur.

Seçenekler: `-SadeceDenetle` (yüklemeden denetle), `-Kimlik baska-ad`, `-Sunucu kullanici@adres`, `-Port 22`,
`-Sil` (ör. `.\scripts\etkinlik-yukle.ps1 -Sil -Kimlik kelime-tahmin`).

### B) Elle — scp + ssh

```powershell
cd C:\Etkinlikler
tar -czf "$env:TEMP\kelime-tahmin.tar.gz" kelime-tahmin
scp "$env:TEMP\kelime-tahmin.tar.gz" root@192.0.2.10:/root/
ssh root@192.0.2.10 "sona-admin etkinlik-kur /root/kelime-tahmin.tar.gz"
```

### C) WinSCP / FileZilla ile

1. `root@192.0.2.10` (SFTP, port 22) ile bağlan.
2. Klasörü `/root/` altına kopyala.
3. PuTTY'de: `sona-admin etkinlik-kur /root/kelime-tahmin`

### Doğrulama

```bash
sona-admin etkinlikler          # listede görünmeli
sona-admin kayit 30             # "etkinlik paketleri: N" ve başlatma satırları
```

Güncelleme = aynı komutu yeniden çalıştır (eski sürümün yerine geçer, kalıcı verisi korunur). İstemciler bir dahaki
katılışta yeni sürümü indirir; açık oturumdakiler kutucuktaki ⟳ ile alır.

---

## 10. Sorun giderme

| Belirti | Neden / çözüm |
|---|---|
| Listede görünmüyor | `activity.conf` yok ya da klasör adı geçersiz (büyük harf, boşluk, Türkçe karakter); giriş dosyası eksik; sınırlar aşıldı. `sona-admin etkinlik-kur` hata iletisini yazar. |
| "Etkinlik açılamadı: main.qml:12 Cannot override FINAL property" | Kural 4.2-2: özellik adı Item'ınkiyle çakışıyor (`left`, `top`, `data`…). |
| "Unexpected token reserved word" | Ayrılmış sözcük (`final` vb.) değişken/parametre adı olmuş. |
| "module "X" is not installed" | İzin verilmeyen modül içe aktarılmış (Kural 4.2-5). |
| "Bu etkinlik Sona'nın daha yeni bir sürümünü istiyor" | activity.conf'taki `api` bu uygulamadan büyük. Dosya API'si kullanmıyorsan `api = 2` yap; kullanıyorsan herkes Sona 2.11+ kullanmalı. |
| `_dosya/...` "hata": "LibreOffice kurulu değil" | Sunum dönüştürme isteğe bağlıdır: `sudo SONA_ENABLE_PRESENTATION=1 bash server/install.sh`. `sona-admin etkinlikler` dönüştürücünün durumunu yazar. |
| Yükleme "Etkinliğe katılmadınız" | Yükleme yalnızca etkinliğe katılmışken yapılabilir. |
| Hiçbir şey olmuyor, konsolda `TypeError … undefined` | `activity.store.x` henüz yokken `.uzunluk` gibi erişim: `(activity.store.x || [])` kullan. |
| `set` sonrası değer eski | `set` eşzamansız (Kural 4.2-9). |
| Diğerleri değişikliği görmüyor | Durumu `store` dizisini yerinde değiştirerek güncellemeye çalışmak (Kural 4.2-8); ya da saniyede 60 sınırı aşıldı. |
| Sonradan gelen boş ekran görüyor | Önemli bilgi olayla gönderilmiş; duruma (`set`) taşı. |
| Ev sahibi çıkınca oyun durdu | Hakem mantığı `isHost`'a bağlı değil ya da yerel değişkende tutulan bilgiye dayanıyor; durumdan okuyacak şekilde yaz. |
| Yazı/renk okunmuyor | `Theme` renklerini kullan; Controls öğelerinin rengini elle ayarla. |

---

## 11. Yapay zekâ: çıktı biçimi ve teslim öncesi kontrol listesi

**Çıktını tam olarak şöyle ver:**

1. Bir cümlelik özet ve **kimlik** (klasör adı).
2. Klasör ağacı.
3. **Her dosyanın tam içeriği**, ayrı kod bloklarında, başlığında dosya yolu (`kelime-tahmin/main.qml`). "…burası
   aynı kalır" gibi kısaltma YAPMA; ikili dosya (resim/ses) gerekiyorsa adını ve nasıl edinileceğini yaz ya da
   Shapes/Canvas ile çiz.
4. Paylaşılan durum şeması: hangi anahtar, hangi biçim, kim yazar.
5. Olay listesi: tür, veri, kime.
6. Test adımları (Bölüm 8) ve yükleme komutu:
   `.\scripts\etkinlik-yukle.ps1 C:\Etkinlikler\<kimlik>`

**Teslim etmeden önce kendini kontrol et:**

- [ ] Kök `Item`; boyut/anchors ayarlanmamış; `import Telsiz` var; sürümsüz importlar; izinli modüller.
- [ ] Hiçbir `property` adı Kural 4.2-2 listesinde değil; `final` vb. kullanılmamış.
- [ ] Bütün oyun durumu `activity.set` ile; bağlamalar `activity.store` üzerinden ve `|| varsayılan` korumalı.
- [ ] Hakem işleri yalnızca `activity.isHost` iken; ev sahibi değişince sürüyor.
- [ ] Kişiye özel yazımlar `"<onek>/" + activity.me.toLowerCase()` anahtarlarında; ad karşılaştırması `activity.isMe`.
- [ ] Süreler `activity.now()` ile; `Date.now()` yalnızca benzersiz kimlik üretmek için.
- [ ] Saniyede 60 mesaj sınırı aşılmıyor; döngü içinde `set` yok.
- [ ] Sonradan katılan doğru ekranı görüyor; ayrılan oyuncu oyunu kilitlemiyor; 1 kişiyle de (test kipi) açılıyor.
- [ ] Küçük kutucukta (400×250) ve tam ekranda düzen bozulmuyor.
- [ ] Ağ erişimi yok; dosyalar göreli yolla ya da `readJson`/`readText` ile.
- [ ] Metinler Türkçe ve `qsTr()` içinde; renkler `Theme`'den.
- [ ] `activity.conf`'ta `name`, `description`, `icon`, `min_players`, `max_players`, `api = 2` (dosya API'si varsa `api = 3`).
- [ ] Dosya kullanıyorsan: yükleme ilerlemesi, dönüştürme bekleme, hata ve indirme onayı ekranları var; eski dosya silinirken
      ona ait anahtarlar `removePrefix` ile temizleniyor.
