# Sona Tehdit Modeli (İterasyon 15)

> Satır numaraları `it14-base` (`ed99c50`) içindir. "Önlem" sütunu **hedeftir**; hangisinin uygulandığı
> `docs/ITERATION_15_RESUME.md` ve `docs/ENGINEERING_AUDIT.md` üzerinden izlenir. Tasarım:
> `docs/SECURE_COMMUNICATIONS_PLAN.md`.

## 1. Varlıklar
Sunucu parolası; cihaz kimliği (hesap sahipliği); oturum ve dosya jetonları; sohbet, DM, dosya, profil
içeriği; ses ve görüntü; etkinlik paketleri ve durumu; sunucu TLS anahtarı; istemcideki yerel dosyalar.

## 2. Güven sınırları
| Sınır | Taşıma (v4) |
|---|---|
| İstemci - sunucu kontrol kanalı | düz TCP, `[u32 len][u16 type]` |
| İstemci - sunucu dosya bağlantısı | aynı porta ayrı düz TCP |
| İstemci - sunucu medya | düz UDP, 8 B başlık |
| Sunucu - disk | düz dosya veya SQLite; ikisi de şifresiz |
| İstemci - disk | QSettings INI; kayıtlı parola Windows'ta DPAPI, diğerlerinde XOR gizleme |
| Sunucu paketi - istemci süreci | etkinlik QML'i istemci sürecinde çalışır (sandbox yok) |

## 3. Saldırgan modelleri
- **M1, güvenilmeyen ağ:** trafiği dinler, değiştirir, tekrar oynatır, sahte kaynak adresli UDP gönderir,
  sahte sunucu kurar. Sunucu ve istemci dürüsttür. İterasyon 15 bunu hedefler.
- **M2, güvenilmeyen veya ele geçirilmiş sunucu:** taşıma şifrelemesi **koruma sağlamaz**; sunucu sohbeti,
  DM'leri, dosyaları ve medyayı görür, göndericiyi değiştirebilir, kötü niyetli etkinlik paketi sunabilir.
  Çözümü uçtan uca şifrelemedir (bu iterasyonda yok).
- **M3, kötü niyetli katılımcı:** geçerli parolaya sahiptir; yalnız protokol mesajı gönderir.
- Kapsam dışı: aynı kullanıcı yetkisiyle istemci makinesinde çalışan kötü amaçlı yazılım, sunucuda root.

## 4. Riskler
| # | Saldırı | Mevcut durum (kanıt) | Önlem | Kalan risk |
|---|---|---|---|---|
| T1 | Trafik dinleme | Her şey düz metin | TLS 1.3; UDP AES-256-GCM | IP, boyut, zamanlama görünür; Opus VBR boyutu içerik sızdırabilir |
| T2 | MITM / sahte sunucu | Sunucu kimlik kanıtlamaz (`Server.cpp:474-648`) | CA doğrulaması veya zorunlu SPKI parmak izi | Parmak izi güvenilir kanaldan alınmalı |
| T3 | Oturum ele geçirme | `udpToken` düz gider; UDP ve dosya bağlantısını açar (`Server.cpp:491-502`, `:1838-1846`) | Jeton yalnız TLS içinde; ayrı 256 bit dosya jetonu | M2 |
| T4 | Hesap taklidi (cihaz kimliği tekrar kullanımı) | `deviceId` sabit taşıyıcı sır, düz gider (`ControlClient.cpp:163-174`) | Yalnız TLS içinde | Yerel süreç `MachineGuid` okuyup türetebilir |
| T5 | Çevrimdışı parola tahmini | `SHA256(nonce‖SHA256(pw))` dinlenebilir (`Sha256.h:109`) | Yalnız pinlenmiş TLS içinde | Zayıf parolaya çevrimiçi deneme (5 hata / 60 sn engel; IPv6 adres döndürme aşar) |
| T6 | Paket değiştirme, UDP sahteciliği | UDP'de MAC yok; istemci kaynak adresi doğrulamaz (`MediaTransport.cpp:236-251`) | AEAD; doğrulanmayan paket durum değiştirmez | - |
| T7 | Replay | Koruma yok | Sayaç + 1024 bit pencere; her oturumda yeni anahtar | Pencere içi sıra değişimi kabul edilir (istenen) |
| T8 | UDP uç nokta kaçırma / yansıtma | Geçerli `Hello` her yeni adrese bağlar | Yalnız doğrulanmış ve daha yeni pakette, hız sınırlı | Yoldaki saldırgan paketi geciktirip başka adresten iletebilir (kısa süreli yönlendirme) |
| T9 | Downgrade | Sürüm eşleşmesi dışında yok | v4'e otomatik düşme yok; TLS 1.3 zorunlu; ALPN | Kullanıcının bilerek "eski sunucu" seçmesi |
| T10 | Yetkisiz dosya / DM | DM adla yetkilendirilir; kanal dosyaları herkese açık, silinmiş kanal dahil (`Server.cpp:1574-1592`) | Silinmiş kanal dosyası reddi | `--release-user` sonrası adı alan kişi eski DM'lere erişir |
| T11 | Değiştirilmiş etkinlik paketi | Özet aynı düz kanaldan; onay yazılan host'a bağlı (`ActivityManager.cpp:790-978`) | TLS; onay = SPKI + kimlik + sürüm + içerik özeti; staging | M2; yayıncı imzası yok |
| T12 | Kötü niyetli etkinlik kodu | PNG yazma, pano okuma, donma, bellek tüketimi (`PLUGIN_SDK_PLAN.md` §5) | Açık onay, dürüst uyarı; legacy sunucu paketi çalışmaz | **Sandbox yok; güvenilmeyen üçüncü taraf kodu desteklenmez** |
| T13 | Bağlantı / el sıkışma seli | IP başına bağlantı sınırı yok; toplam 224 oturum (`Server.cpp:372`) | IP başına ve toplam bekleyen sınırı; 10 sn zaman aşımı | Dağıtık saldırı |
| T14 | Kripto DoS (sahte UDP) | - | Bilinmeyen `connId` anahtar işlemi olmadan atılır | Geçerli `connId` bilen yoldaki saldırgan AEAD maliyeti üretebilir (hız sınırlı) |
| T15 | Log enjeksiyonu | Ham kullanıcı adı loglanır (`Server.cpp:552`) | Temizlenmiş ad | - |
| T16 | Diskten sızıntı | Dosya kipinde umask izinleri (`Storage.h:627`); parola config'te düz | `UMask=0027`, 0750/0600 | Disk, yedek ve SQLite şifresizdir |
| T17 | Bellek / çökme dökümü | Parola `password_` içinde oturum boyunca kalır | Oturum anahtarları güvenli silinir | Dökümler ve Qt tamponları sır içerebilir; `clear()` güvenli silme değildir |

## 5. Kriptografik tasarımın sınırı
TLS 1.3 standarttır. UDP koruması standart AEAD üzerine kurulu **Sona'ya özgü bir paket biçimidir**; bağımsız
güvenlik incelemesinden geçmedi ve kanıtlanmış sayılmamalıdır. Testler ve paket yakalama, hata bulabilir ama
güvenliği kanıtlamaz.

## 6. Bağlantı önizlemeleri (İterasyon 15.2, iş paketi D)
Sohbetteki bağlantılar için kart (başlık, resim, fiyat...) **istemci tarafında** çekilir; sunucu ve protokol değişmedi.
Saldırgan: sohbete bağlantı yazabilen herhangi bir kullanıcı (kötü niyetli ya da ele geçirilmiş hesap) ve bağlantının işaret ettiği site.
Hedef: istemciyi iç ağa/yerel hizmetlere istek atmaya yöneltmek (SSRF), kullanıcının IP'sini rastgele sitelere göstermek,
kaynak tüketmek, kötü içerikle arayüzü bozmak/komut çalıştırmak.

| # | Saldırı | Önlem (kod) | Kanıt (test) | Kalan risk |
|---|---|---|---|---|
| L1 | SSRF: `127.0.0.1`, `10.x`, `192.168.x`, `169.254.169.254`, IPv6 yerel/özel, IPv4-eşlemeli, NAT64, 6to4, ondalık/sekizlik/onaltılık IP | `UrlPolicy` (IP sabit, tek etiketli ad, `.local/.internal`, sayısal TLD reddi) + `AddressPolicy` (yalnız küresel tek-yayın; bir adres özelse **hepsi** reddedilir) | `test_link_policy` | Gerçek DNS yolu yalnız ilke düzeyinde sınandı (aşağıya bkz.) |
| L2 | DNS rebinding | Bağlantı doğrulanmış IP'ye; SNI + sertifika doğrulaması özgün ada (`connectToHostEncrypted(ip, 443, host)`) | Kod incelemesi; `test_link_fetch` ad uyuşmazlığı reddi | Çözümleme ile bağlanma arasındaki pencere yok (IP sabitlenir) |
| L3 | Yönlendirme ile iç ağa/şemaya kaçış | ≤3 yönlendirme, **her adım baştan** ilke+DNS doğrulaması, `file:`/kullanıcı bilgisi/IP/port reddi; hedefe istek **atılmaz** | `test_link_fetch` (`/redir-private`, `-ip6`, `-file`, `-userinfo`; sunucu günlüğünde hedefe istek yok) | - |
| L4 | Kimlik/gizlilik sızıntısı | URL'de `userinfo`, `token/key/sig/auth/password/session/code...` sorgu anahtarı → **hiç istek yok**; çerez/`Authorization`/Referer yok; genel UA; vekil kullanılmaz | `test_link_policy`, `test_link_fetch` (günlük) | Bağlantıdaki site kullanıcının IP'sini görür (ayar açıklamasında yazılı) |
| L5 | Kaynak tüketimi / bomba | Gövde ≤512 KB–768 KB (HTML/JSON), görsel ≤2 MB, kaynak görsel ≤4096², çözücü bellek ≤96 MB, sıkıştırma istenmez/reddedilir, başlık ≤16 KB, 7 sn toplam zaman aşımı (15.2.1; önce 6 sn), ≤3 metaveri + ≤2 resim eşzamanlı (host başına ≤2), bekleyen iş ≤48, mesaj başına ≤3 kart, bellek ≈4 MB metaveri + ≈24 MB çözülmüş resim, disk 128 MB/7 gün (15.2.1) | `test_link_fetch` (büyük/ gzip/ başlık bombası/ yavaş), `test_link_service` (eşzamanlılık, LRU, dev/bozuk görsel) | Çözümleme/ TLS el sıkışma CPU'su sınırsız saldırı yüzeyi değil: istekler görünür delegeyle sınırlı |
| L6 | Kötü içerik (XSS/QML enjeksiyonu) | HTML hiç işlenmez/gösterilmez: yalnız `meta` öznitelikleri çıkarılır; QML'de `Text.PlainText`; çift yönlü denetim karakterleri temizlenir; resim yalnız png/jpeg/webp/gif, **yeniden kodlanıp** diske yazılır (svg/ico yok) | `test_link_policy`, `test_link_service` (`<img onerror>` düz metin; `javascript:` görsel atılır) | - |
| L7 | Homograf/yanıltıcı adres | Karışık betik (Latin+Kiril/Yunan) etiketi reddi; kart başlığı **site/ana makine adı** gösterir | `test_link_policy` | Tek betikli benzer görünümlü adlar (ör. tamamı Kiril) kabul edilir |
| L8 | TLS | Sertifika hataları **asla yok sayılmaz**; TLS ≥1.2; sistem kökleri | `test_link_fetch` (sertifika/ad uyuşmazlığı) | `http://` bağlantılar `https`e yükseltilir; sunucu https vermezse önizleme olmaz |
| L9 | Yalnız izinli kapsam | Varsayılan platform allowlist; genel Open Graph **varsayılan kapalı** (`ui/linkPreviewsGeneric`); tüm önizleme `ui/linkPreviews` ile kapatılır (kapalıysa sıfır istek) | `test_link_service` | - |
| L10 | Önbellekten gizlilik sızıntısı (15.2.1 L2 disk önbelleği) | DM bağlantıları ve `Cache-Control: no-store/private` yanıtları diske **yazılmaz** (yalnız bellek, `m` önekli kimlik); disk kaydı dosya adı URL'nin SHA-1'i; atomik yazım; "Önbelleği temizle" yalnız kendi klasöründeki `meta/*.json` ve `*.jpg`'yi siler; görsel QML'e yalnız `image://linkpreview` (doğrulanmış kimlik biçimi) ile gelir | `test_link_service` (DM ve no-store diske yazılmaz, bozuk kayıt, temizleme) | Kanal bağlantılarının başlık/küçük resmi kullanıcı profilinde şifresiz durur (tarayıcı önbelleği düzeyinde) |

**Sınırlar / doğrulanmadı:** (1) Gerçek platformların (YouTube, Steam, Sahibinden...) bugünkü yanıt biçimi, bot koruması ve API sürekliliği **doğrulanmadı**:
testler yerel sahte HTTPS sunucusuyla yapıldı; Sahibinden/Instagram/Amazon bot koruması muhtemeldir → yedek kart (yalnız URL'den kesin bilgi) gösterilir.
(2) Gerçek DNS çözümü ile özel adrese çözülen **ad** testi yapılamadı (test ortamında özel DNS yok); `AddressPolicy` birim testlidir ve çözümleme sonucu üzerinde uygulanır.
(3) Test kancaları (`TELSIZ_LINKPREVIEW_TEST`) yalnız test derlemesinde vardır; üretim ikilisinde yok.

## İterasyon 15.2 E–H: Admin Paneli

| Tehdit | Önlem | Kalan risk |
|---|---|---|
| Parola tahmini / kaba kuvvet | scrypt, işçi iş parçacığı, hesap+adres sınırlayıcı, kilit | Dağıtık saldırıda hesap kilidi hizmet reddi yaratabilir (yalnız admin girişi etkilenir) |
| Sunucu şifresini bilen kişi admin olur | Ayrı admin hesabı; sunucu şifresi yetki vermez | — |
| İstemciyi taklit/komutu sahtelemek | Her komut sunucuda yetkilendirilir; oturum bağlantıya bağlı | Ele geçirilmiş admin istemcisi owner yetkisini kullanır |
| Çalınan oturum | Diske yazılmaz, bağlantıya bağlı, 12 sa sınır, hesap kapatılınca anında düşer | — |
| Ayar dosyası bozulması | Atomik yazım, doğrulama, bilinmeyen alan korunur | Yeniden başlatma gerektiren yanlış değer bir sonraki açılışta hata verebilir |
| Denetim kaydı şişirme | Döner, sınırlı boyut | Eski kayıtlar düşer |
| v4 istemciden admin | v4'te mesaj yok | — |
| DM gizliliği | Yönetici başkasının DM içeriğini okuyamaz; yalnız sayaç | — |

## İterasyon 15.2.2 F: Admin Panelinden eklenti (etkinlik paketi) yükleme

| Tehdit | Önlem | Kalan risk |
|---|---|---|
| Yetkisiz yükleme/kurulum | `#eklenti` yüklemesi ve `act.install/enable/disable/remove/discard/staged` yalnız owner yönetici oturumu (sunucuda, işlem başına) | Ele geçirilmiş owner hesabı paket kurabilir (kullanıcı istemcisi yine güven onayı ister) |
| Zip Slip / yol geçişi | Yol bölümleri doğrulanır (`..`, mutlak, ters eğik çizgi, `:`, denetim/ASCII dışı); yazım yalnız geçici paket klasörü altına | — |
| Sembolik bağ, aygıt dosyası | Unix kip bitleri: symlink ve özel türler reddedilir; yalnız düzenli dosya yazılır | — |
| Zip bombası | Dosya ≤ 8 MB, toplam ≤ 32 MB, ≤ 256 dosya, ≤ 1024 giriş, oran ≤ 1100; açıcı çıktıyı bildirilen boyutta keser | Bellek: arşiv (≤ 40 MB) + tek dosya (≤ 8 MB) |
| Yerel kod / betik | Uzantı izin listesi (QML/JS, görsel, ses, yazı tipi, veri); DLL/EXE/SO/betik reddedilir; sunucu paket kodunu çalıştırmaz | QML/JS istemcide çalışır (PLUGIN_SDK_PLAN §5) |
| Bozuk/aldatıcı arşiv | CRC, yerel başlık = merkez dizin, ZIP64/şifreli/çok diskli ret, yinelenen yol (harf duyarsız) ret | — |
| Olay döngüsü kilitlenmesi | Doğrulama/açma/özet ayrı işçi iş parçacığında; sonuç `asio::post` ile | Tek aşama yuvası: eşzamanlı ikinci yükleme reddedilir |
| Yarım kurulum | Aynı dosya sisteminde yeniden adlandırma; hata olursa eski paket geri | — |
| Kaldırılan paketin geri gelmesi | `.removed` mezar taşı: tarama ve `install.sh` atlar | Mezar taşı dosyası elle silinirse paket geri görünür |
| Sunucu onayı = istemci güveni sanılması | Paket içerik özeti değişince istemci yeniden onay ister (mevcut mekanizma değişmedi) | Yayıncı imzası yok |
