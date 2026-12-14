# Sona 2.12.0 / 2.13.0 istemci — Sürüm ve Güncelleme Kılavuzu

> Performans ve kararlılık sürümü (Faz II sonu). Yeni özellik yok. **Protokol v4 ve sunucu veri biçimi değişmedi:**
> 2.12 istemci eski v4 sunucuya, eski v4 istemciler 2.12 sunucuya bağlanır. Sunucuya otomatik deploy yapılmadı;
> aşağıdaki komutlar elle çalıştırılmak içindir.

## 0. İstemci 2.13.0 (UI/UX modernizasyonu) — yalnızca istemci

- Paket: `C:\sona-release\Sona-2.13.0-Windows-x64.zip` — 57 178 797 bayt,
  SHA-256 `89237EE2270E420F68BA95667035168D5EBF5825C365255570C07B6712F98F84`. Dal `ui-modernization`, geri dönüş
  etiketi `v2.12.0`.
- **Sunucu güncellemesi gerekmez:** protokol v4, sunucu kodu ve veri biçimi değişmedi (sunucu 2.12.0 kalır;
  §3–§6 yalnızca 2.12.0 sunucusu içindir). 2.13 istemci 2.12 sunucuya bağlanır (WSL'de gerçek 2.12.0 sunucusuyla
  birlikte çalışma testi geçti); 2.12 istemciler aynı sunucuda çalışmaya devam eder.
- Kurulum §2'deki gibi (ayrı klasöre aç, tek kopya devri). Ayar dosyası (`%APPDATA%\Telsiz\Telsiz.ini`) olduğu gibi
  kullanılır; yalnızca yeni anahtarlar eklenir (`ui/density`, `ui/collapsed/*`, `streamVolume/*`).
- Geri dönüş: 2.12.0 zip'ini açıp çalıştırmak yeterli (yeni anahtarlar 2.12'de yok sayılır).
- Doğrulama: temiz Release derleme (uyarı 0), CTest 15/15 (geliştirme ağacında; `test_receiver_lifetime_asan` bu
  koşuda geçti, ortam bağımlılığı sürüyor), paketlenmiş ikiliyle `ui_regression` (yalnızca sistem PATH), birim
  testleri (`ChatFormat`, okunmamış/etiket sayacı), performans `docs/PERFORMANCE_BASELINE.md` §11 (≤ +%10 bütçe içinde).
  Gerçek GPU penceresi, gerçek yüksek DPI ekran ve gerçek kullanıcı akışları **doğrulanmadı**.
- Değişiklik listesi: `docs/UI_UX_MODERNIZATION_PLAN.md` "Uygulama durumu".

## 1. Sürüm bilgisi

| | |
|---|---|
| Sürüm | **2.12.0** (önceki: 2.11.0) · protokol v4 · port 7777 TCP+UDP |
| Paketlerin derlendiği kod | Git `733d161` (126. commit). Bu kılavuz ve belge güncellemesi sonraki commit'tir (127). Uzak depo yok. |
| Windows istemci paketi | `C:\sona-release\Sona-2.12.0-Windows-x64.zip` — 57 065 856 bayt (54.4 MB) |
| SHA-256 | `3914752B487DC1363EA1BEFDA7A059D7E59B7FC14586D85C0E6A1F766868E372` |
| Açılmış klasör | `C:\sona-release-build\dist\Sona\Sona.exe` (1 366 dosya, ~125 MB) |
| Sunucu paketi | `C:\sona-release\telsiz-server-2.12.0.tar.gz` — 86 346 bayt (yalnızca `common/` + `server/`, Git'te izlenen 34 dosya) |
| SHA-256 | `9744BA1EF8C88301C61B3D7A8344A9F1158B631EF27FB6EAA7889C2B61B2520B` |
| Derleme ortamı | MSVC 14.51 (VS 2026), CMake 4.3.1, Ninja, Qt 6.8.3, vcpkg (FFmpeg/Opus/x264); temiz Release, ayrı klasör `C:\sona-release-build` |

Windows paketinde: `Sona.exe` (dosya/ürün sürümü 2.12.0, `sona.ico`), Qt DLL'leri, QML modülleri, `qwindows`
platform eklentisi, Qt eklentileri, FFmpeg (avcodec/avutil/swscale, x264, libvpl), Opus, SpeexDSP, VC++ çalışma
zamanı. **Yok:** test/benchmark araçları, `.pdb`, QML hata ayıklayıcı (`qmltooling`), `pkgconf`, kullanıcı
ayarları/oturum bilgileri (`.ini`, `.tsv`). Paket, geliştirme PATH'i olmadan (yalnızca `C:\Windows\System32`)
açılıp çalıştırıldı.

Sunucu paketinde gizli anahtar, şifre ya da kullanıcı verisi yok (`server.conf.example` şablonu `password = DEGISTIR`
içerir; kurulum mevcut `/etc/telsiz/server.conf`'u **korur**).

## 2. Windows istemcisi — kurulum / güncelleme

Ayarlar ve kayıtlı sunucular/şifreler paket klasöründe değil, `%APPDATA%\Telsiz\Telsiz.ini` (+ `%APPDATA%\Telsiz\Telsiz\`
etkinlik önbelleği) içindedir; güncellemede korunur.

```powershell
# 1) SHA-256 doğrula
Get-FileHash "C:\sona-release\Sona-2.12.0-Windows-x64.zip" -Algorithm SHA256
# 2) Ayrı klasöre aç (çalışan eski Sona'ya dokunmaz)
Expand-Archive "C:\sona-release\Sona-2.12.0-Windows-x64.zip" -DestinationPath "C:\Sona-2.12.0"
# 3) Çalıştır — tek kopya devri: eski Sona açıksa kendiliğinden kapanır, yenisi açılır
& "C:\Sona-2.12.0\Sona\Sona.exe"
```

Diğer kullanıcılar: zip'i gönderin; zip'i açıp `Sona\Sona.exe`'yi çalıştırmaları yeterli (kurulum/VC++ gerekmez).
Eski klasörü silmeden önce yeni sürümün açıldığını görün. Geri dönüş: eski klasördeki `Sona.exe`'yi çalıştırın.

**Not:** `scripts\build-windows.ps1` varsayılan `-BuildDir C:\telsiz-build` ile çalıştırılırsa `C:\telsiz-build\dist`
silinir ve oradan çalışan Sona kapatılır. Bu sürüm `-BuildDir C:\sona-release-build -Clean` ile üretildi.

## 3. Sunucu — mevcut kurulum (doğrulanmış yollar)

| | Yol / ad (kaynak: `server/install.sh`, `server/telsiz-admin.sh`, `KURULUM.md`) |
|---|---|
| Sunucu | `root@192.0.2.10` (`sona.example.com`), Ubuntu 22.04 |
| systemd servisi | `telsiz` — `/etc/systemd/system/telsiz.service` |
| Program | `/usr/local/bin/telsiz-server`, yönetim `/usr/local/bin/telsiz-admin` (+ `sona-admin` bağlantısı) |
| Yapılandırma | `/etc/telsiz/server.conf` (kurulum korur) |
| Veri | `server.conf` içindeki `data_dir` (varsayılan `/var/lib/telsiz`): `channels.txt`, `accounts.tsv`, `profiles.tsv`, `reads.tsv`, `history/`, `dm/`, `profiles/`, `files/`, `uploads/`, `activity-data/`, `activity-files/`, `activities/` |
| Port | `server.conf` `port` (varsayılan 7777) TCP + UDP |
| Ek | `/etc/sysctl.d/99-telsiz.conf` (UDP tamponları) |

`install.sh` davranışı (incelendi): paketleri kurar (`apt-get`), **önce derler** (`set -e`; derleme başarısızsa servis
durdurulmaz), sonra servisi durdurup programı yerleştirir, yapılandırmayı korur, veri klasörünü silmez; yalnızca
pakette gelen etkinlik klasörünü (`cizim`; sunum yalnız `SONA_ENABLE_PRESENTATION=1` ile) `data_dir/activities/`
altında yeniler (sizin eklediğiniz etkinliklere ve `activity-data/`'ya dokunmaz); servis dosyasını yeniden yazar ve
servisi başlatır. Depolama biçimi değişmedi.

## 4. Sunucu güncelleme — adım adım

### A. Windows PowerShell

```powershell
cd "YOUR_PROJECT_DIR"
$R = "C:\sona-release"
# Arşiv hazır; yoksa yalnızca Git'te izlenen common/ + server/ ile yeniden oluşturulur (SHA-256 farklı olur)
if (-not (Test-Path "$R\telsiz-server-2.12.0.tar.gz")) { git archive --format=tar.gz -o "$R\telsiz-server-2.12.0.tar.gz" "HEAD^{tree}" common server }
Get-FileHash "$R\telsiz-server-2.12.0.tar.gz" -Algorithm SHA256
scp "$R\telsiz-server-2.12.0.tar.gz" root@192.0.2.10:/root/
```

### B. Sunucuda (PuTTY / SSH, `root` olarak)

Komutları blok blok çalıştırın; bir blok hata verirse sonrakine geçmeyin. Kabuk değişkenleri (`CONF`, `DATA`, `PORT`,
`B`) aynı oturumda kalır; oturum koparsa §4.B.1'in ilk 4 satırını ve `B=$(cat /root/sona-son-yedek)`'i tekrar çalıştırın.

**1. Mevcut durum**
```bash
CONF=/etc/telsiz/server.conf
DATA=$(grep -E '^\s*data_dir\s*=' "$CONF" | head -1 | sed -E 's/^[^=]*=\s*//; s/\s+$//'); DATA=${DATA:-/var/lib/telsiz}
PORT=$(grep -E '^\s*port\s*=' "$CONF" | head -1 | sed -E 's/.*=\s*([0-9]+).*/\1/'); PORT=${PORT:-7777}
echo "veri: $DATA  port: $PORT"
systemctl status telsiz --no-pager | head -n 5
/usr/local/bin/telsiz-server --version
ls -la "$DATA" && du -sh "$DATA" && df -h / /root
sha256sum /root/telsiz-server-2.12.0.tar.gz   # 9744ba1ef8c88301c61b3d7a8344a9f1158b631ef27fb6eaa7889c2b61b2520b olmalı
```

**2. Program ve yapılandırma yedeği (servis çalışmaya devam eder)**
```bash
TS=$(date +%Y%m%d-%H%M%S); B=/root/sona-yedek-$TS; mkdir -p "$B" && echo "$B" > /root/sona-son-yedek
cp -a /usr/local/bin/telsiz-server /usr/local/bin/telsiz-admin "$B/"
cp -a /etc/telsiz "$B/etc-telsiz"
cp -a /etc/systemd/system/telsiz.service "$B/"
cp -a /etc/sysctl.d/99-telsiz.conf "$B/" 2>/dev/null || true
echo "$DATA" > "$B/data_dir.txt"
ls -la "$B"
```

**3. Yeni paketi ayrı dizine aç ve derlemeyi dene (servis hâlâ çalışıyor)**
```bash
mkdir -p /root/sona-2.12.0 && tar -xzf /root/telsiz-server-2.12.0.tar.gz -C /root/sona-2.12.0
cmake -S /root/sona-2.12.0/server -B /root/sona-2.12.0-derleme -DCMAKE_BUILD_TYPE=Release \
 && cmake --build /root/sona-2.12.0-derleme -j"$(nproc)" \
 && /root/sona-2.12.0-derleme/telsiz-server --version
```
Beklenen son satır: `telsiz-server 2.12.0 (protokol v4)`. Görmezseniz **durun**; çalışan servise dokunulmadı.

**4. Veri yedeği (tutarlı kopya için servis kısa süre durur)**
```bash
systemctl stop telsiz
tar -czf "$B/veri.tar.gz" -C "$(dirname "$DATA")" "$(basename "$DATA")" && echo "VERİ YEDEĞİ TAMAM"
systemctl start telsiz && systemctl is-active telsiz
ls -lh "$B"
```
`VERİ YEDEĞİ TAMAM` görmeden 5. adıma geçmeyin (disk dolu olabilir: `df -h /root`).

**5. Kurulum** (betik yeniden derler; yalnızca derleme başarılıysa servisi durdurup yeni programı yerleştirir)
```bash
cd /root/sona-2.12.0 && bash server/install.sh
```
Sonunda `Sona sunucusu ÇALIŞIYOR` yazmalı. Kesinti: derleme bittikten sonra birkaç saniye.

**6. Denetim**
```bash
systemctl status telsiz --no-pager | head -n 12
/usr/local/bin/telsiz-server --version                  # telsiz-server 2.12.0 (protokol v4)
journalctl -u telsiz -n 40 --no-pager
ss -lntup | grep ":$PORT "                               # tcp LISTEN ve udp satırı, telsiz-server
sona-admin durum
sona-admin etkinlikler                                   # en altta "Sunum dönüştürücü: kurulu"
ls -la "$DATA"                                           # dosyalar yerinde (1. adımla aynı)
```

## 5. Güncelleme sonrası kontrol (istemciden)

1. Sona 2.12.0 ile sunucuya bağlanın: odalar, kullanıcılar, eski mesaj geçmişi ve profil resimleri görünmeli.
2. Bir mesaj gönderin; yukarı kaydırarak eski geçmişin yüklendiğini görün.
3. Küçük bir dosya gönderin ve başka bir kullanıcıda indirin.
4. Ses kanalına katılın; ikinci bir kişiyle karşılıklı konuşun (ses + yeşil konuşma göstergesi).
5. Ekran paylaşımı başlatın; diğer kişi izleyebilmeli.
6. Bir etkinlik (ör. XOX) başlatıp katılın.
7. Eski sürüm (2.11) bir istemcinin de bağlanabildiğini görün (protokol aynı).
8. `journalctl -u telsiz -f` ile birkaç dakika hata satırı olmadığını izleyin.

## 6. Geri dönüş

**Program ve servis dosyasını önceki sürüme döndürme** (veri biçimi aynı; veri geri yüklemesi normalde gerekmez):
```bash
B=$(cat /root/sona-son-yedek); echo "$B"; ls -la "$B"
systemctl stop telsiz
install -m 755 "$B/telsiz-server" /usr/local/bin/telsiz-server
install -m 755 "$B/telsiz-admin" /usr/local/bin/telsiz-admin
cp -a "$B/telsiz.service" /etc/systemd/system/telsiz.service && systemctl daemon-reload
systemctl start telsiz
systemctl status telsiz --no-pager | head -n 5; /usr/local/bin/telsiz-server --version
```

**Yapılandırma** (kurulum içeriğini değiştirmez; yalnızca farklıysa):
```bash
diff "$B/etc-telsiz/server.conf" /etc/telsiz/server.conf || { cp -a "$B/etc-telsiz/server.conf" /etc/telsiz/server.conf; systemctl restart telsiz; }
```

**Veri** (yalnızca veri bozulduysa; yedekten sonraki mesaj/dosyalar kaybolur — mevcut klasör silinmez, kenara alınır):
```bash
DATA=$(cat "$B/data_dir.txt"); echo "$DATA"
systemctl stop telsiz
mv "$DATA" "$DATA.hatali-$(date +%Y%m%d-%H%M%S)"
tar -xzf "$B/veri.tar.gz" -C "$(dirname "$DATA")" && chown -R telsiz:telsiz "$DATA"
systemctl start telsiz && systemctl is-active telsiz
```

Not (C-08): sunucu yapılandırmasına elle `stats_interval` eklendiyse eski 2.11 ikilisi bu anahtarı tanımaz ve
başlamaz; geri dönüşte o satırı silin (kurulum bu anahtarı eklemez).

**İstemci geri dönüşü:** eski Sona klasöründeki `Sona.exe`'yi çalıştırın (ayarlar ortak, `%APPDATA%\Telsiz`).

## 7. Doğrulama durumu (2026-12-06)

| Ortam | Test | Sonuç |
|---|---|---|
| Windows | Temiz Release derleme (`build-windows.ps1 -BuildDir C:\sona-release-build -Clean`) | BAŞARILI, uyarı 0 |
| Windows | `ctest` (15 kayıtlı test, temiz derleme) | **14/15** — `test_receiver_lifetime_asan` başarısız (aşağıda) |
| Windows | Paketlenmiş `Sona.exe`, yalnızca sistem PATH'i, offscreen kopya (+test için `qoffscreen.dll`) + `ui_regression.py` | GEÇTİ (QML uyarısı 0, sızıntı 0, yeniden bağlanma, yayın kutucuğu, gizle/göster, temiz çıkış) |
| Windows ↔ Linux | Paketlenmiş istemci → gerçek `telsiz-server 2.12.0` (WSL, ayrı veri dizini) | GEÇTİ: kimlik doğrulama, yeni hesap, oda durumu, oda geçişi, 2 yeniden bağlanma |
| Linux (WSL2 Ubuntu 26.04, GCC 15.2) | `scripts/test-server-linux.sh` (Release + ASan/UBSan/LSan: smoke, limits, bütünlük, ağ/fuzz, SIGKILL kurtarma, etkinlik taraması) | TÜM LINUX TESTLERİ BAŞARILI |
| Linux | Sunucu Release derleme | `telsiz-server 2.12.0 (protokol v4)` |
| Protokol | `common/Protocol.h` denetim başlangıcından (`4b12700`, 2.11.0) beri değişmedi; `server_smoke.py` sohbet, dosya, etkinlik, okundu, profil akışları | GEÇTİ |
| Ses | `test_audio_engine` (cihazsız üretim motoru: miks, jitter, AEC, cihaz kurtarma; 594 sn), `test_audio_pipeline`, `test_voice_filters` | GEÇTİ |
| Görüntü | `test_video_recovery`, `test_receiver_limits`, `test_receiver_lifetime` (d3d11va + yazılım) | GEÇTİ |

**`test_receiver_lifetime_asan`:** yalnızca MSVC ASan altında, yalnızca d3d11va (donanım) çözücüde kare sayısı eşiği
tutmuyor (`havuz tamponu tutulurken yeniden kullanılmadı`: bırakılan 0 kare; bazı koşularda `iki çözünürlükte de kare
sunuldu` 8–16/45). ASan bellek hatası raporu **0**, kare içeriği bozulması **0**; yazılım çözücü geçiyor, ASan'sız aynı
test geçiyor. Test ikilisi ve kaynakları (`StreamReceiver.cpp`, `Platform.cpp`) son geçtiği `0e5b268`'den beri
değişmedi → ortam/zamanlamaya bağlı (ASan yavaşlığında donanım çözücü kareleri yaş sınırını aşıyor olabilir;
**doğrulanmadı**). Eşik gevşetilmedi, test devre dışı bırakılmadı. Dağıtım riski: düşük (bellek güvenliği bulgusu yok).

**Değerlendirme:** bilinen kritik bellek güvenliği ya da veri kaybı bulgusu yok; sunucu veri biçimi ve protokol
aynı; geri dönüş yolu hazır → **dağıtılabilir**, aşağıdaki açık risklerle.

## 8. Bilinen açık sorunlar

| Kimlik | Önem | Not |
|---|---|---|
| B1 | **Yüksek (güvenlik)** | **Şifreleme yok.** Sohbet, dosya, ses ve görüntü ağda düz metin. Şifre gönderilmez (`SHA256(nonce‖SHA256(şifre))`, sabit zamanlı karşılaştırma, IP başına hatalı deneme engeli, CSPRNG nonce/jeton) ama trafiği dinleyen biri içeriği görür ve kanıttan çevrimdışı şifre denemesi yapabilir → güçlü sunucu şifresi kullanın. Yeni değil; TLS/AES-GCM yapılmadı. |
| B2 | Lisans | Windows paketi x264 (GPL) içerir; paketi dağıtırken kaynak kodu paylaşma yükümlülüğü. |
| ASan ömür | Düşük | §7. |
| A-09 | Orta | AEC saat sapmasına duyarlı (USB mikrofon + ayrı hoparlör); deneysel dengeleme **kapalı** (`aecDriftComp = false`, değiştirilmedi). |
| V-11a | Orta | Deneysel GPU gönderici yolu **kapalı** (`stream/gpuEncode = false`, değiştirilmedi). |
| V-11b | Orta | Alıcı sıfır kopya yapılmadı. |
| V-14 | Düşük | 4K60 yayında yeni izleyicinin anahtar karesi mevcut izleyicide kısa gecikme sıçraması / kare düşmesi. |
| Kurtarma matrisi | Düşük | Bir koşuda tek hücrede (%3 kayıp, RTT 300) yeniden üretilemeyen geçici çözme durması (it. 6.1). |
| UI-08 | Düşük | 1 000 kullanıcı + 20 durum değişimi/sn'de arayüz %33 CPU (gerçekçi yükte < %5). |
| C-08 | Düşük | `stats_interval` anahtarı eski sunucu ikilisinde başlamaz (§6 not). |

## 9. Önceki sürüme göre ölçülen kazanımlar

Hepsi aynı makinede önce/sonra; ayrıntı ve yöntem `docs/PERFORMANCE_BASELINE.md`. Ses ve görüntü sayıları SENTETİK
kaynak/cihazsız motorla; UI sayıları offscreen + yazılım render.

| Alan | Ölçüm | Önce | Sonra |
|---|---|---|---|
| UI | Bağlı boşta bellek (RSS) | 132 MB | 87–95 MB |
| UI | Bağlı boşta canlı QObject | 17 983 | 4 446 |
| UI | İlk kare | 244–300 ms | 201–254 ms |
| UI | Oda geçişi p50 / en uzun donma | 40–52 / 203–241 ms | 10–11 / 43–52 ms |
| UI | Mesaj seli (~11/sn) CPU | %19–20 | %6–9 |
| UI | 1 000 kullanıcı, resimli avatar | zaman aşımı, 2.5 GB | 232 MB, boşta %0.9 CPU |
| UI | Yeniden bağlanmada en uzun donma | 1 338 ms | 218 ms |
| Görüntü | 4K60 gönderici hat CPU (bir çekirdek) | %47 | %38 |
| Görüntü | Sayfa hatası / kare (4K60) | ~3 000 | 0 |
| Görüntü | %5 kayıp, RTT 300: kayıp kare / gösterilmeyen (300 karede) | 14.0 / 128 | 0 / 0 |
| Görüntü | Görünmez süreçte 4K60 (Windows 11 kısması, P-01) | 2.5 fps | 60 fps |
| Ses | Çalma/DSP/yakalama gerçek zamanlı ayırma | > 0 | 0 |
| Ses | +100 ppm sapmada ortalama jitter tamponu | 68 ms | 25 ms |
| Sunucu | 12k pkt/s selde mikrofon / yayın sesi kaybı | %9.7 / %62 | %0 |

## 10. Gerçek donanımla doğrulanmamış senaryolar

- Üretim sunucusunda güncelleme (bu kılavuzun §4'ü elle uygulanacak; sunucuya bağlanılmadı).
- Gerçek ağ (WAN/NAT, gerçek kayıp/gecikme; netem yok), birden çok gerçek kullanıcıyla uzun oturum.
- Gerçek masaüstü penceresinde GPU render kare süresi, VRAM, simge durumu/örtülü pencere davranışı (UI ölçümleri offscreen).
- Mikrofon/hoparlör çıkar-tak (null arka uçla simüle), büyük saat sapmalı (≥ 50 ppm) gerçek cihazla AEC.
- Monitör çıkar/tak, DPI/çözünürlük değişimi, ekran kilidi, uyku, tam ekran oyun, TDR, çoklu GPU.
- AMF (AMD) ve Quick Sync (Intel) kodlayıcıları; birden çok eşzamanlı yayıncı (istemci tarafı).
- Linux istemci derlemesi (bu sürümde derlenmedi).
- Bu kılavuzdaki istemci kontrol adımları (§5) — paketlenmiş istemci yalnızca offscreen ve WSL sunucusuna karşı çalıştırıldı.
