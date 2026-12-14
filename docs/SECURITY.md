# Güvenlik rehberi (iterasyon 15, protokol v5)

Tehdit modeli: `THREAT_MODEL.md`. Tel biçimi: `PROTOCOL.md` §0. Test ayrıntısı: `ENGINEERING_AUDIT.md` §15.
Bağımsız güvenlik incelemesi **yapılmadı**.

## 1. Ne korunur, ne korunmaz

| Korunur (ağdaki saldırgana karşı) | Korunmaz |
|---|---|
| Kontrol, sohbet, DM, dosya, etkinlik paketi (TLS 1.3) | Sunucunun kendisi: her şeyi çözer ve görür. **Uçtan uca şifreleme yoktur** |
| Ses, görüntü, NACK (AES-256-GCM, tekrar penceresi) | Trafik analizi: IP, paket boyutu, zamanlama |
| Sunucu kimliği (parmak izi ya da CA) | Aynı bilgisayardaki kötü amaçlı yazılım, bellek/çökme dökümleri |
| Oturum jetonları ve parola kanıtı | Sunucu diskindeki veriler (şifrelenmez) |

UDP koruması standart ilkellerin projeye özgü birleşimidir (SRTP/DTLS değildir); kanıtlanmış güvenli diye sunulmaz.

## 2. Sertifika oluşturma ve kurulum (sunucu)

`install.sh` anahtar yoksa üretir ve parmak izini yazar. Elle:

```bash
telsiz-server -c /etc/telsiz/server.conf --gen-cert --san sunucu.ornek.com   # var olan anahtarın üzerine yazmaz
telsiz-server -c /etc/telsiz/server.conf --fingerprint
sudo bash server/telsiz-admin.sh parmakizi
sudo bash server/telsiz-admin.sh sertifika-yenile                            # aynı anahtar, parmak izi değişmez
```

- **Kendinden imzalı (IP ile):** kullanıcıya parmak izini güvendiği bir kanaldan ver. Davet biçimi:
  `sona://adres:7777#fp=<64 hex>`. Parmak izi olmadan bağlanılmaz.
- **CA sertifikası (alan adı ya da IP):** kullanıcılar parmak izi girmez; yalnız adres + sunucu şifresi.
  Kurulum ve yenileme: `sudo sona-admin sertifika-al alan|ip …` (§11). Elle yapılırsa `tls_cert` (tam zincir)
  ve `tls_key` ayarlanır; yenilemeden sonra `systemctl kill -s HUP telsiz` yeterlidir, servis yeniden başlatılmaz
  (sunucu dosya değişimini 5 sn içinde de kendisi yakalar). Gerçek Let's Encrypt akışı **denenmedi**.
- Süresi geçmiş sertifika, parmak izi eşleşse de reddedilir. Üretilen sertifika 825 gün geçerlidir.
- Sertifika yeniden yükleme (SIGHUP ya da dosya damgası): yeni `SSL_CTX` kurulur; anahtar–sertifika eşleşmesi ve
  süre denetlenir, başarısızsa **eski kimlik kullanılır** ve günlüğe yazılır. Açık oturumlar, UDP anahtarları ve
  dosya jetonları etkilenmez (`tests/server_tls_reload.py`).

## 3. Anahtar yönetimi

| Anahtar | Yaşam döngüsü |
|---|---|
| Sunucu TLS anahtarı | Diskte 0600. Yedeğe `/etc/telsiz` ile girer; yedeği de koru |
| Anahtar değişimi / sızıntı | Eski dosyaları kaldır, `--gen-cert`, yeni parmak izini dağıt. İki parmak izli geçiş yok |
| UDP medya anahtarları | Oturum başına rastgele, yön başına ayrı; `rekey_seconds` (varsayılan 12 saat) ile yenilenir |
| Dosya jetonu | Oturum başına 256 bit, yalnız TLS içinde |
| Sunucu parolası | `server.conf` içinde düz metin (0640) |

Anahtar, jeton ve parola günlüğe yazılmaz. Bellek silme en iyi çaba düzeyindedir.

## 4. Uyumluluk

| İstemci / sunucu | Davranış |
|---|---|
| yeni / yeni | TLS 1.3 + korumalı UDP |
| eski / yeni | "güncelleyin" iletisiyle reddedilir |
| yeni / eski | Bağlantı kurulamaz; **otomatik şifresiz düşüş yok** |
| yeni / eski, "Eski sunucu (şifresiz)" işaretli | v4 düz metin; onay penceresi, kırmızı şerit, sunucu etkinlikleri çalışmaz |

## 5. Geçiş ve geri dönüş (deploy yapılmadı)

Geçiş: veriyi ve `/etc/telsiz` dizinini yedekle; sunucuyu güncelle (`libssl-dev` gerekir, OpenSSL ≥ 3.0);
parmak izini al; istemcileri dağıt. Eski istemciler sunucu güncellenince bağlanamaz.

Geri dönüş: eski ikiliyi **ve eski `server.conf` dosyasını** geri koy (eski ikili `tls_*` ve `rekey_seconds`
anahtarlarını tanımaz). Veri biçimi değişmedi. Anahtar dosyaları kalsın; yeniden yükseltmede parmak izi aynı olur.

## 6. Etkinlikler

Sandbox **yoktur**; güvenilmeyen üçüncü taraf kod desteklenmez. Onay; sunucu kimliği, kimlik, sürüm ve içerik
özetine bağlıdır. Onaylanan paket dosya yazabilir, panoyu okuyabilir, uygulamayı dondurabilir.

## 7. Test özeti

| Alan | Test | Sonuç |
|---|---|---|
| TLS, sertifika, v4 reddi, sınırlar | `server_tls.py` | geçti |
| UDP sahtecilik, tekrar, yeniden bağlama, rekey, RTX | `server_udp_crypto.py` | geçti |
| İstemci parmak izi / sertifika | `test_secure_socket` (13 durum) | geçti |
| AEAD, tekrar penceresi, istemci taşıma | `test_media_crypto`, `test_media_transport` (+TSan) | geçti |
| Düz metin sızıntı taraması | `server_capture.py` | geçti (kriptografik kanıt değil) |
| Fuzz | `fuzz_protocol` (ASan/UBSan) | geçti |

Linux 47/0/2 (atlanan 2: SQLite bütünlük). Windows 33/35: iki aralıklı test açık (`ENGINEERING_AUDIT.md` §15.9).

**Doğrulanmadı:** Linux istemci derlemesi, gerçek `install.sh` kurulumu, CA sertifikasıyla gerçek alan adı,
eski sunucuda etkinlik reddi (uçtan uca), istemcide yük altında ses underrun.

## 8. Planlanan ama yapılmayan / sapmalar

- Etkinlik JS kesme (`setInterrupted`) ve PNG/pano denemeleri yapılmadı.
- Yayıncı imzası ve uçtan uca şifreleme (öneri: MLS + SFrame) gelecek iş.
- IP başına bekleyen el sıkışma sınırı 16 (planda 8).
- TLS kapanışında `close_notify` beklenmiyor; sunucu günlüğünde normal çıkışta "stream truncated" görülür.
- UDP doğrulama hataları IP engeline sayılmaz (kaynak adres sahte olabilir).

## 9. Commit listesi

`it14-base..secure-communications`:

```
2687c46 docs(it15): guvenli iletisim plani, devam notu ve devir satiri
1b913ca test(it15): Linux raporlayicisi her adimi matrise yazar; oz test eklendi
53056b3 docs(it15): tehdit modeli
e7fe9ac docs(it15): test tabani ve Windows/Linux test ortami notlari
a209f13 feat(crypto): UDP medya paketi korumasi (AES-256-GCM, CNG ve OpenSSL arka uclari)
142e7e8 docs(it15): Schannel TLS 1.3 kapisi gecti; ilerleme
193228d feat(server): TLS 1.3 zorunlu; sertifika uretme/yenileme; eski istemciye acik ret
14d4af3 feat(client): TLS 1.3 + parmak izi; eski sunucu yalniz acik secimle
d446c72 feat(proto)!: v5 - korumali UDP (AES-256-GCM), MediaKeys, FileHelloV5, anahtar yenileme
32f7f39 fix(server): hatali dosya jetonu IP hata sayacina eklenir
e021e3c fix(server): dogrulanmamis kullanici adi gunluge temizlenerek yazilir
36d0962 fix(server): saveAccounts gercek sonucu doner; accounts.tsv 0600, veri dizini 0750, UMask
fd51466 fix(server): silinmis odanin dosyalari indirilemez
7e9991d test(server): silinmis oda dosyasi, hatali jeton engeli, gunluk enjeksiyonu
a8782e7 feat(activity): onay sunucu kimligine bagli, staging indirme, eski sunucuda calistirmama
15fd45c test(it15): yakalama vekili, v5 fuzz ve tekrar penceresi modeli
a02c29e bench(it15): sfu_bench guvenli kip ve el sikisma firtinasi, bench_crypto, once/sonra tablosu
918400f test(it15): tam regresyon sonuclari ve aralikli testler
```

## 10. Test paketi

- İstemci (Release, FI kapalı): `C:\sona-it15-test\Sona`. Sunucu (Linux Release, OpenSSL 3.5, WSL'de derlendi):
  `C:\sona-it15-test\server-linux\telsiz-server`.
- Paket duman testi (offscreen, yerel WSL sunucusu): parmak iziyle giriş, korumalı UDP, etkinlik onayı;
  `TELSIZ_AUTOAPPROVE=1` onayı atlamadı. Gerçek pencere, mikrofon ve ekran ile **denenmedi**.
- Tanılama raporunda `transportEncrypted:true` yolu test edilmedi.

## 11. Anahtarsız bağlantı: ilk girişte ad, CA kimliği, PAKE değerlendirmesi

**Bağlantı akışı.** Normal kullanıcı yalnız sunucu adresini ve ortak sunucu şifresini girer. Kullanıcı adı boş
gelirse sunucu önce şifre kanıtını doğrular; doğruysa `AuthResult ok=0` + sondaki isteğe bağlı `u8 failCode=1`
("ad gerekli") döner, hesap açılmaz. İstemci adı sorar ve yeniden bağlanır. Yanlış şifrede ad/hesap bilgisi sızmaz
(`tests/server_auth_name.py`). Eski okuyucular son baytı yok sayıp "Kullanıcı adı gerekli" metnini gösterir.
Cihaz kimliği ada bağlı olduğundan sunucu adı cihazdan **geri çıkaramaz**; yeniden kurulumda ad yine sorulur
(ya da Gelişmiş'te girilir).

**Sunucu kimliği (istemci).** Sertifika sistem güven deposu + ad/IP ile doğrulanırsa pin gerekmez ("Doğrulandı:
sertifika"). Doğrulanamazsa ve pin yoksa bağlantı reddedilir, mesaj Gelişmiş bölümüne yönlendirir (sessiz TOFU yok).
Kayıtlı pin varsa CA ile geçerli sertifikada bile eşleşmeyen pin **reddedilir**; kullanıcı "Kayıtlı parmak izini sil
ve yeniden bağlan" düğmesine açıkça basarsa pin silinip CA doğrulamasıyla yeniden bağlanılır. Süresi dolmuş sertifika
her zaman reddedilir. Etkinlik onayı kimliği CA kipinde `ca:<ad>:<port>`, pinli kipte `spki:<pin>`; geçişte onay bir kez
yeniden sorulur, taşınmaz.

**Yönetici gereksinimleri.**
- Alan adı: DNS A kaydı, certbot, 80/TCP internetten erişilebilir (ufw + barındırma paneli), giden internet, doğru saat.
- IP: herkese açık, özel olmayan IP; Let's Encrypt IP sertifikaları yalnız `shortlived` profilinde ve **160 saat**
  geçerlidir; certbot ≥ 5.4 (`--ip-address`, `--preferred-profile shortlived`) beklenir. Ubuntu 22.04 apt certbot'u
  büyük olasılıkla eskidir. Yenileme 6 saatte bir denenir; 6 günden uzun başarısızlıkta sertifika dolar ve sunucu
  herkese kapanır: `sona-admin sertifika-durum` ile izleyin. IP doğrulama türü/portu resmi sayfalarda **doğrulanmadı**.
- `sona-admin sertifika-geri-al` kendinden imzalı yedeğe döner (kullanıcılar yeniden parmak izi girer).

**Doğrulanmayanlar.** Gerçek Let's Encrypt alımı/yenilemesi (alan adı ve IP), gerçek 22.04 kurulumu, acme.sh/lego
desteği. Yönetici aracı yalnız sahte certbot ile test edildi (`tests/cert_admin_test.sh`). Windows Schannel'in geçici
test CA'sını ve IP SAN'ı kabul ettiği yerel testle görüldü (`tests/secure_socket_test.py`); gerçek bir kamu CA'sıyla denenmedi.

**Ortak şifre sınırı.** Ortak şifreyi bilen biri, CA'sız (yalnız parmak izsiz) kurulumda ağda araya girerse sunucu
taklidi yapabilirdi; bu yüzden pin ya da CA şarttır. CA bunu kapatır.

**PAKE değerlendirmesi (uygulanmadı).** En uygun aday SPAKE2+ (RFC 9383); OpenSSL ve Schannel/CNG'de API yok, iki
platformda da harici, incelenmiş bir kütüphane gerekir. OPAQUE olgun C++ kütüphanesi nedeniyle uygun değil. `QSslSocket`
TLS exporter vermediğinden kanal bağlama `tls-server-end-point` (sertifika özeti) ile yapılabilir. Sınırlar: ortak
parolayı bilen üye sunucu rolü oynayabilir (PAKE bunu kapatmaz, CA kapatır); zayıf parolada aktif saldırgana tahmin
hakkı kalır; doğrulayıcı sızarsa çevrimdışı saldırı mümkündür. Karar: bu iterasyonda yok, kendi protokolümüz icat edilmedi.

## 12. İterasyon 15.2 eklemeleri (sunum dönüştürme, bağlantı önizleme)
- **Sunum dönüştürme çocuk süreci** (`server/src/convert/ChildSandbox.h`): `setsid` + süreç grubu SIGKILL, rlimit (CPU/FSIZE/NOFILE/CORE/AS), temiz ortam, Landlock (yalnız iş dizinine yazma; `/etc/telsiz`, `/etc/ssl`,
  veri dizini ve hesap/geçmiş dosyaları erişilemez), seccomp (AF_INET/AF_INET6 yok). Önce `PresentationCheck.h` ZIP/OOXML ön doğrulaması (bomba, `..`, mutlak yol, sembolik bağ, parola). Ayrı kullanıcı, PID/mount ad alanı
  ve cgroup bellek sınırı **yok** (sapma: plan ayrı `telsiz-convert` birimi öngörüyordu). Landlock/seccomp yoksa `convert_sandbox=auto` uyarıyla yalıtımsız çalışır; `require` ile reddedilir. Gerçek VPS çekirdeğinde **doğrulanmadı**.
- **Bağlantı önizlemeleri** (istemci): tehdit modeli ve testler `docs/THREAT_MODEL.md` §6. Yeni uzak yüzey: kullanıcının IP'si bağlantıdaki siteye görünür (ayarlarda açıklandı; kapatılabilir; genel kip varsayılan kapalı).
- **Etkinlik allowlist:** `activities_allow` ile katalog/başlatma/indirme kısıtı; paket klasörleri silinmez.
- **NACK/RTX:** izleyici başına + genel bütçe (sunucu kaynak tüketimi ve kötü niyetli istek sınırı); gerçek VPS ölçümü açık.

## 13. İterasyon 15.2 E–H: Admin Paneli ve DM silme

**Admin hesabı.** Sunucu şifresinden ayrı; ilk hesap yalnız terminalden (`sudo sona-admin yonetici-ekle <ad> owner`, parola `tty`'den sorulur, argv/log'a girmez). Varsayılan/sabit parola yok. Parola yalnız KDF özeti olarak saklanır: **scrypt** (OpenSSL `EVP_PBE_scrypt`, N=2^15, r=8, p=1, rastgele tuz). *Plandan sapma:* Argon2id, Ubuntu 22.04 OpenSSL 3.0'da yok; scrypt bellek-zor olduğu için seçildi.

**Giriş.** Yalnız TLS v5 oturumunda (`AdminLogin=41`); v4'te yok. Doğrulama ağ döngüsünde değil, tek işçi iş parçacığında; sonuç `asio::post` ile döner. `LoginLimiter`: hesap + uzak adres başına artan bekleme ve kilit; başarısızlık yanıtı hesap var/yok ayırt ettirmez. Parola hiçbir günlüğe yazılmaz.

**Oturum.** Sunucuda, tek bağlantıya bağlı; bağlantı kapanınca düşer; `AdminLogout=42` ile kapanır. Hesap devre dışı/silinir ya da parola değişirse hesap *epoch*'u artar → açık oturum anında iptal. En çok 12 saat. İstemci oturumu diskte tutmaz; yeniden bağlanmada parola yeniden sorulur.

**Yetkilendirme.** Her `AdminRequest=43` komutu sunucuda rol (owner/moderator) ile denetlenir; istemci iddiası güvenilmez. Ayar yazan/yıkıcı komutlar owner'a özel. **Yok:** kabuk, keyfi dosya erişimi, TLS anahtarı indirme, OS kullanıcı yönetimi, başkasının DM içeriği, canlı depo geçişi/geri yükleme/ham SQL, denetimsiz etkinlik açma.

**Denetim kaydı.** Sınırlı (döner) `audit` dosyası: kim, ne, ne zaman, sonuç; sır/parola yok.

**Ayar yazımı.** Atomik (geçici dosya + `rename`), bilinmeyen alanlar ve TLS ayarları korunur, doğrulanmazsa dosya değişmez. `server.conf` yazılamıyorsa (systemd `ProtectSystem=strict`) `<veri>/panel.conf` yazılır; açılışta server.conf'tan sonra okunur. Her ayar "anında" ya da "yeniden başlatma" diye işaretli.

**DM silme (E).** `ClearDm=40`: yalnız çağıranın görünümü; sınır `reads_["x:"+anahtar]` içinde kalıcı; karşı taraf ve sunucu yedekleri silinmez (onay metni bunu söyler). Yeni mesaj sohbeti geri getirir, eski geçmiş dönmez.

**Doğrulanmadı:** gerçek VPS'te systemd altında `panel.conf` yazımı; çoklu kopya (istemci) yarışları; scrypt maliyetinin küçük VPS'te ölçümü.

## 12. İterasyon 15.2.2
- Otomatik giriş: yalnız kayıtlı (DPAPI ile korunan) kimlik bilgisiyle; kimlik doğrulaması, TLS/CA ve parmak izi denetimleri
  değişmedi. Değişen yalnız sıra (QML'den önce başlar) ve arayüz (giriş ekranı yerine ana arayüz + durum şeridi; hata olursa
  mevcut giriş ekranı hata metniyle). Kayıtlı şifre yoksa otomatik giriş başlamaz.
- Admin girişi: mekanizma değişmedi; yanıt vermeyen (eski) sunucuda 10 sn sonra açık hata. Yönetici oturumu yalnız o bağlantıya
  aittir (bağlantı kopunca sıfırlanır; süren eklenti yüklemesi iptal edilir).
- Eklenti yükleme: THREAT_MODEL "15.2.2 F", PLUGIN_SDK_PLAN §8. Sunucuda kod çalıştırılmaz; genel dosya yükleme değildir
  (yalnız owner, yalnız izinli uzantılar, yalnız `<veri>/activities/.staging` altına).
- Bağlantı kartı tıklaması yalnız mesajdaki doğrulanmış URL'yi açar (sitenin bildirdiği URL kullanılmaz).

## Bağlantı dosyası (`.sona`, it. 24.6)

Dosya yalnız ad, adres, port ve sertifika güven türünü taşır; parola ve anahtar taşımaz. `trust = pin` dosyasının güveni, dosyanın
alındığı kanal kadardır: dosyayı değiştirebilen biri kullanıcıyı başka sunucuya yönlendirebilir. İstemci bilinmeyen/yinelenen alanı
reddeder, sertifika doğrulamasını kapatan bir alan yoktur, kayıtlı sunucudan farklı parmak izinde uyarır ve açık oturumu sormadan
bırakmaz. Biçim: `docs/en/connection-files.md`.
