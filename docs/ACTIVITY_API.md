# Etkinlik API'si ve Eklenti Mimarisi

> Kaynak: `client/src/app/ActivityManager.{h,cpp}`, `client/src/app/ActivityFiles.cpp`, `server/src/Activities.h`,
> `server/src/Server.cpp:handleActivity`, `server/activities/README.md`.
> **Yetkili geliştirici kılavuzu:** kökteki `ETKINLIK-KILAVUZU.md` (44 KB) — etkinlik yazacaksan onu oku.
> Bu dosya mimari özeti ve iş akışıdır; alan adlarını doğrulamak için kılavuz + `ActivityManager.h` esas alınır.

## 1. Ne bu?
Sunucuda barındırılan **QML/JS paketleri**. Uygulama yeniden derlenmeden eklenir/güncellenir. Sunucuda aynı anda
**tek** etkinlik oturumu çalışır. Katılan istemci paketi SHA-256 doğrulamalı önbelleğe indirir ve kendi QML motoru
bağlamında çalıştırır.

```
server: <veri>/activities/<kimlik>/activity.conf + main.qml + …  (ActivityRegistry, 5 sn'de yeniden tarama)
                        │ ActivityManifest (SHA-256) → ActivityFileChunk (128 KiB parçalar)
istemci: <AppData>/activities/@<sunucu>_<port>/<kimlik>/<sürüm>/  (sürüm değişmedikçe yeniden indirmez)
                        │ ayrı QQmlContext: activity (ActivityApi) + app (ActivityAppProxy)
                        └─ ActivityTile/StreamStage içindeki kutuya yerleşir (görünmezse arka planda yaşamaya devam eder)
```

## 2. Paket yapısı
```
kimlik/                  klasör adı = kimlik: ^[a-z0-9_-]{1,32}$ (küçük harf, Türkçe karakter yok)
├── activity.conf        zorunlu
├── main.qml             zorunlu giriş (kök: Item)
├── *.json / *.txt       veri
├── Ek.qml               ek bileşenler
├── yardimci.js          JS kitaplığı (import "yardimci.js" as Y)
└── ses/ *.wav *.png …
```
`activity.conf` alanları (`ActivityRegistry::readConf`): `name` (≤64), `description` (≤400), `icon` (≤48),
`entry` (varsayılan `main.qml`), `min_players`/`max_players` (1–64). `api`, `version`, `author`, `min_host`,
`capabilities` alanlarını **sunucu okumaz**; istemci paketten okur (`ActivityPackage.cpp`, bkz. `sdk/API.md`).

Sınırlar: **256 dosya**, dosya başına **8 MB**, paket toplam **32 MB**; `.` ile başlayan dosyalar alınmaz.
Sürüm = tüm dosyaların `path + sha256` özetinden türetilen 16 karakter; bir dosya değişince yalnızca değişen indirilir.
Sunucuda bu sınırlar aşılırsa paket **listede görünmez** (hata loglanmaz); `sona-admin etkinlikler` ile denetle.

## 3. Kısıtlı ortam (sandbox değil) ve yaşam döngüsü (istemci)
| Aşama | Ne olur | Kod |
|---|---|---|
| Katalog | `ActivityList` → `ActivityCatalog`, `ActivityPanel.qml` listeler | `ActivityManager::refreshCatalog` |
| Başlat / Katıl | `ActivityStart` / `ActivityJoin` → `ActivityStatus` + `ActivitySnapshot` | `handleStatus`, `handleSnapshot` |
| İndirme | `phase=1`: manifest → dosya dosya `ActivityFileReq` (128 KiB) → SHA-256 doğrulama | `prepare`, `nextFile`, `requestMore`, `finishDownload` |
| Onay | `phase=4`: sunucu paketi yeni içerikte onay bekler | `ActivityManager::approve` |
| Yükleme | `phase=2`: ayrı `QQmlEngine` + pencere; `activity` + `app` (yalnızca avatar) | `loadView`, `ActivityHost` |
| Çalışma | Paylaşılan durum (`ActivityStateKey`) + anlık olay (`ActivityEvent`) | `handleStateKey`, `handleEvent` |
| Ev sahibi devri | Sunucu `participants` sırasından yeni ev sahibi; istemci `hostChanged` alır | `Server::activityRemove` |
| Ayrılma | `ActivityLeave` → görünüm ve motor yıkılır, aktarımlar iptal (`kalici/` diske yazımı oturum bitince) | `teardown` |
| Bitiş | Tüm katılımcılar ayrılınca oturum biter, etkinlik dosyaları silinir | `Server::endActivity` |
| Yeniden bağlanma | `ActivityManager::onMessage` gelen `ActivityStatus` içinde `sessionKey_ == rejoinKey_` ise otomatik katılır | `ActivityManager.cpp:577` |
| Test kipi | Klasörden, sunucusuz, tek kişilik; dosya kaydedilince otomatik yeniden yükleme | `startLocal`, `watchLocal`, `loadLocalCopy` |

`ActivityManager.cpp:817` — `activity.conf` içindeki `api > kActivityApiVersion` ise kullanıcıya
"Bu etkinlik Sona'nın daha yeni bir sürümünü istiyor" denir ve görünüm açılmaz.

## 4. `activity` API'si (sürüm 4; yetenekler ve sınırlar: `sdk/API.md`)

### 4.1 Özellikler (`ActivityApi`)
`id, name, version, me, host, isHost, starter, participants, maxPlayers, store, baseUrl, apiVersion, visible, testMode`.

### 4.2 Yöntemler
| Yöntem | Not |
|---|---|
| `set(key, value)` / `remove(key)` / `get(key, fallback)` / `keys(prefix)` / `store` | Paylaşılan durum; `set` **eşzamansız**; `store` her okunuşta kopya |
| `send(type, data, to?)` | Anlık olay, saklanmaz; gönderen dahil (ya da `to` kişi) |
| `now()` | Sunucuyla eşitlenmiş ms (Ping/Pong ofseti) |
| `readJson / readText / fileUrl` | Paket dosyaları |
| `saveLocal / loadLocal` | Bu bilgisayarda, etkinliğe özel kalıcı |
| `log / toast` | Konsol satırı / alt bildirim |
| `isMe(name) / avatarFor(name)` | Ad karşılaştırma (büyük/küçük harf duyarsız) |
| `leave()` | Etkinlikten ayrıl |
| `pickAndUpload(options)` | Dosya seçtir + yükle (API 3) |
| `downloadFile(id) / localFileUrl(id) / deleteFile(id)` | Etkinlik dosyaları (API 3) |
| `removePrefix(prefix)` | Öneki tutan anahtarları tek mesajla sil |

### 4.3 Sinyaller
`eventReceived(from, type, data)`, `stateChanged(key, value, by)`, `storeChanged()`, `participantJoined/Left`,
`participantsChanged()`, `hostChanged()`, `visibleChanged()`,
`uploadProgress(tag, f)`, `uploadFinished(tag, id)`, `uploadFailed(tag, err)`, `uploadCanceled(tag)`,
`downloadProgress(id, f)`, `fileReady(id, url)`, `downloadFailed(id, err)`.

### 4.4 Sınırlar (sunucu uygular)
| Sınır | Değer | Kaynak |
|---|---|---|
| `set`+`send` | kişi başı 60/sn, istemci `false` döndürür; sunucu fazlasını sessizce düşürür | `Server::handleActivity` `rateOk` |
| Anahtar | ≤128 ad, `_` ile başlayamaz (sunucu anahtarları) | `ActivitySet` |
| Değer | ≤60 000 bayt (JSON) | `kActivityValueMax` |
| Durum toplamı | ≤1024 anahtar, ≤2 MB | `ActivitySet` |
| Olay türü | ≤64 karakter | `ActivitySend` |
| Etkinlik dosyası | ≤200 MB, yalnızca katılımcılar | `Server::handleReady` `UploadBegin` |
| Dönüştürme | pptx/ppt/pps/ppsx/pptm/odp/key/pdf, ≤300 sayfa, `pdftoppm` 1920 genişlik JPEG q88 | `runConversion` |
| Silme yetkisi | yükleyen, başlatan ya da ev sahibi | `ActivityDeleteFile` |
| Oturum bitince | tüm etkinlik dosyaları + `_dosya/…` anahtarları silinir | `actClearFiles` |

### 4.5 `kalici/` öneki
`kalici/<ad>` anahtarları oturum bitince **silinmez**; `<veri>/activity-data/<kimlik>.tsv` dosyasına yazılır ve
etkinlik yeniden başlatılınca `ActivitySnapshot` ile geri yüklenir. Tüm zamanların skoru/rekoru için kullan.
Silme: `sona-admin etkinlik-veri-sil <kimlik>`.

## 5. Yeni etkinlik geliştirme iş akışı
1. **Kılavuzu oku:** `ETKINLIK-KILAVUZU.md` (API tablosu, 14 zorunlu QML kuralı, tasarım kalıpları, tam örnek).
2. Klasör oluştur → `activity.conf` + `main.qml` (+ veri dosyaları). Kimlik küçük harf.
3. Test: Sona → oyun kolu → **Klasör seç** (sunucusuz, tek kişi). Konsol düğmesi QML/JS hatasını gösterir.
4. Yükle: `.\scripts\etkinlik-yukle.ps1 C:\Etkinlikler\<kimlik>` (ssh + `sona-admin etkinlik-kur`).
5. Doğrula: `sona-admin etkinlikler`, `sona-admin kayit 30`. Güncelleme = aynı komutu yeniden çalıştır.

Kod tarafında değişiklik **gerekmez**. Yeni API yeteneği ekliyorsan: `kActivityApiVersion` artır →
`ActivityApi`/`ActivityManager` → `docs/PROTOCOL.md` (gerekirse yeni mesaj) → `ETKINLIK-KILAVUZU.md`.

## 6. Sık yapılan hatalar (kılavuzdan, doğrulanmış)
| Belirti | Neden |
|---|---|
| `Cannot override FINAL property` | Kök `Item` özelliğiyle ad çakışması (`left`, `top`, `data`, `state`…) |
| `Unexpected token reserved word` | `final`, `enum`, `interface`… JS ayrılmış sözcüğü |
| `module "X" is not installed` | İzin verilmeyen modül (`XMLHttpRequest`/`fetch` yok) |
| Sonradan gelen boş ekran | Kritik bilgi `send` ile gönderilmiş; `set` ile duruma taşı |
| Ev sahibi çıkınca oyun durur | Hakem mantığı `isHost`/`store` yerine yerel değişkene bağlı |
| `set` sonrası değer eski | Eşzamansız; `onStateChanged` bekle ya da yerel değişken kullan |
| Liste değişmiyor | `store.x.push()` kopyayı değiştirir; `set("x", yeniDizi)` |
| Listede görünmüyor | Sınır aşıldı / geçersiz kimlik / `activity.conf` yok / giriş dosyası eksik |
