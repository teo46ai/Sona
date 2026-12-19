# Sona — Kurulum Rehberi

- Proje klasörü: `YOUR_PROJECT_DIR`
- Sunucu: Ubuntu 22.04 — `192.0.2.10` — `sona.example.com`

---

## Yeni kurulum (it. 24.6)

```bash
sudo bash server/install.sh
```
Betik (İngilizce) sunucu adını, herkese açık adresi, portu, sunucu erişim şifresini, TLS türünü ve ilk yöneticinin
(owner) adını ile parolasını sorar; sonunda `.sona` bağlantı dosyasını yazar. Yönetici parolası komut satırına ya da
günlüğe yazılmaz. Betik yeniden çalıştırılırsa yapılandırma, TLS anahtarı, hesaplar ve veriler korunur, var olan owner
değiştirilmez. Bağlantı dosyasını yeniden üretmek: `sudo sona-admin export-connection`.

- Sunum (PowerPoint) etkinliği ve LibreOffice varsayılan olarak kurulmaz; gerekirse
  `sudo SONA_ENABLE_PRESENTATION=1 bash server/install.sh`.
- Az bellekli sunucuda betik iş sayısını kendisi düşürür; elle `SONA_BUILD_JOBS=1`.
- Ayrıntı: [`docs/en/server-setup.md`](docs/en/server-setup.md), [`docs/en/connection-files.md`](docs/en/connection-files.md).
- Gerçek VPS'te **doğrulanmadı** (WSL'de denendi).

## Ekran paylaşımında paket kaybı: sunucuda bakılacaklar

Kayıp **yaşanırken** sunucuda çalıştır (hepsi salt okunur):

```bash
journalctl -u telsiz --since "-30 min" | grep -E "status:|uplink loss"
grep -A1 '^Udp:' /proc/net/snmp          # RcvbufErrors / SndbufErrors artıyor mu
sysctl net.core.rmem_max net.core.wmem_max   # 8388608 olmalı
vmstat 5 6                               # "st" (steal) sütunu
mtr -rwzbc 100 <yayıncının-ya-da-izleyicinin-IP'si>
```

| Gözlem | Anlamı |
|---|---|
| `uplink loss: <ad> … [streaming]` yüksek, `RcvbufErrors` sabit | Yayıncıdan sunucuya giden yolda kayıp (internet yolu) |
| `uplink loss` yüksek **ve** `RcvbufErrors` artıyor, ya da `st` yüksek | Sunucu yetişemiyor (VPS yükü, komşu makineler, tampon ayarı) |
| `status:` satırında `dropped` artıyor | Sunucu gönderim tamponu dolu |
| `rate-limited` artıyor | Sunucunun oturum hız sınırı devrede |
| `uplink loss` yok, izleyicide kayıp var | Sunucudan izleyiciye giden yolda kayıp |

`uplink loss` satırı bu sürümün sunucusuyla gelir; `status:` ile birlikte 5 dakikada bir yazılır (`server.conf`:
`stats_interval=30` ile sıklaştır, sonra geri al). Loglarda kullanıcı adı ve IP bulunabilir; paylaşmadan önce sil.

Bu satır için sunucu güncellenmeli: aşağıdaki adımlar aynen geçerli, paket adı `sona-server-src-2.14.2.tar.gz`
(2.14.1 sunucusu zaten uzun mesajı destekler; 2.14.2 yalnız bu kayıt satırını ekler).

## Sunucu 2.14.1'e elle güncelleme (uzun mesaj / kod paylaşımı)

**Masaüstü güncelleyicisi (SonaUpdater) kendi kurduğun sunucuyu güncellemez**; yalnız Windows istemcisini günceller. Uzun
mesajlar için sunucu da 2.14.1 olmalı: eski sunucuda istemci 4000 bayttan uzun metni göndermez ("bu sunucu desteklemiyor"
der), eski istemci yeni sunucuda uzun mesajı tek bir kısaltılmış giriş olarak görür. Protokol v5 aynı; hesaplar, mesajlar,
dosyalar ve ayarlar değişmez (depolama biçimi aynı, geçiş yok).

Paket: `sona-server-src-2.14.1.tar.gz` (kök: `common/ server/ third_party/`). Sunucu her zaman sunucuda kaynaktan derlenir.
```powershell
scp sona-server-src-2.14.1.tar.gz root@<sunucu>:/root/
```
Sunucuda (önce yedek; hizmet yalnız `cp/tar` süresince durur):
```bash
sudo -i
TS=$(date +%Y%m%d-%H%M); B=/root/sona-yedek-$TS; mkdir -p $B
systemctl stop telsiz
cp -a /usr/local/bin/telsiz-server /usr/local/bin/sona-admin /usr/local/bin/telsiz-cert $B/
cp -a /etc/systemd/system/telsiz.service $B/; cp -a /etc/systemd/system/telsiz.service.d $B/ 2>/dev/null || true
tar -czf $B/etc-telsiz.tar.gz -C / etc/telsiz                  # server.conf, sunucu şifresi, TLS anahtar/sertifika
tar -czf $B/var-lib-telsiz.tar.gz -C / var/lib/telsiz          # hesaplar, yöneticiler, mesajlar (dosya/SQLite), odalar, dosyalar
tar -czf $B/letsencrypt.tar.gz -C / etc/letsencrypt 2>/dev/null || true
systemctl start telsiz

rm -rf /root/sona-src && mkdir -p /root/sona-src && tar -xzf /root/sona-server-src-2.14.1.tar.gz -C /root/sona-src
ls /root/sona-src                     # beklenen: common  server  third_party
cd /root/sona-src && bash server/install.sh
```
`install.sh` korur: `server.conf`, sunucu şifresi, TLS anahtar/sertifikası, `/var/lib/telsiz` verisi (hesaplar, yönetici
hesapları, mesaj geçmişi, dosya/SQLite arka ucu) ve hizmet yapılandırması. Doğrulama: `systemctl status telsiz --no-pager -n 5`
ve istemcide uzun bir mesaj gönder. Geri dönüş: yukarıdaki `$B` içindeki ikilileri `/usr/local/bin/` altına geri kopyala,
`systemctl start telsiz` (veri biçimi değişmedi, veri geri yüklemesi gerekmez).

Aşağıdaki güncelleme bölümleri eski sürümlerin kayıtlarıdır.

---

## İterasyon 16.3 sunucu güncellemesi (sunum dönüştürme düzeltmesi; sürüm 2.12.0 değişmedi, protokol v5 aynı)

Paket: `C:\sona-it16.3-test\server\sona-server-src-it16.3.tar.gz` — üst dizin **`src/` YOK**: arşiv kökünde `common/ server/ third_party/`
(15.2 paketinden farklı). Sunucu her zaman sunucuda kaynaktan derlenir (WSL ikilisi 22.04'te çalışmaz: GLIBC).
```powershell
scp C:\sona-it16.3-test\server\sona-server-src-it16.3.tar.gz root@<sunucu>:/root/
```
Sunucuda (önce yedek — hizmet yalnız `cp/tar` süresince durur):
```bash
sudo -i
TS=$(date +%Y%m%d-%H%M); B=/root/sona-yedek-$TS; mkdir -p $B
systemctl stop telsiz
cp -a /usr/local/bin/telsiz-server /usr/local/bin/sona-admin /usr/local/bin/telsiz-cert $B/
cp -a /etc/systemd/system/telsiz.service $B/; cp -a /etc/systemd/system/telsiz.service.d $B/ 2>/dev/null || true
tar -czf $B/etc-telsiz.tar.gz -C / etc/telsiz
tar -czf $B/var-lib-telsiz.tar.gz -C / var/lib/telsiz        # hesaplar, mesajlar, odalar, dosyalar, etkinlikler (.state/.removed/.staging), admins.tsv, panel.conf, sqlite
tar -czf $B/letsencrypt.tar.gz -C / etc/letsencrypt 2>/dev/null || true
systemctl start telsiz

rm -rf /root/sona-src && mkdir -p /root/sona-src && tar -xzf /root/sona-server-src-it16.3.tar.gz -C /root/sona-src
ls /root/sona-src                     # beklenen: common  server  third_party
cd /root/sona-src && bash server/install.sh
```
`install.sh` korur: `server.conf`, `panel.conf` ve tüm `/var/lib/telsiz` verisi (kullanıcılar, mesajlar, odalar, dosyalar, eklentiler,
`activities/.state`, `.removed`, `.staging`, `admins.tsv`, dosya/SQLite arka ucu), TLS anahtar/sertifikası (Let's Encrypt IP sertifikası
dahil), `/etc/letsencrypt` + certbot yenileme ve deploy-hook, Caddy/webroot, `telsiz.service.d/*.conf` drop-in'leri. Yalnız
`telsiz.service` birim dosyasını yeniden yazar (içerik 16.2 ile aynı). Yeni: `/usr/local/bin/sona-sunum-tani`.

Kurulum sonrası sunum doğrulaması (hizmeti durdurmaz, veriye dokunmaz):
```bash
systemctl status telsiz --no-pager -n 5
sudo sona-sunum-tani                  # sentetik görsel ağırlıklı PPTX: yeni sınırla ve eski AS 4096 MB ile
journalctl -u telsiz -n 200 --no-pager | grep 'sunum #'
```
It. 17: hizmet o anda bir sunum dönüştürüyorsa `sona-sunum-tani` aynı kilidi (`<data_dir>/convert.lock`) bekler (günlükte "sırası bekleniyor"); böylece iki LibreOffice ağacı aynı anda RAM tüketmez. Bu yüzden tanı süresi hizmetin işi kadar uzayabilir.
İsteğe bağlı `server.conf` (varsayılanlar genelde yeterli): `convert_mem_mb = auto` (fiziksel bütçe, RAM/2, 768–4096 MiB),
`convert_vm_mb = 16384` (sanal alan üst sınırı). Değiştirince `systemctl restart telsiz`.

Geri dönüş (yedekten):
```bash
systemctl stop telsiz
cp -a $B/telsiz-server $B/sona-admin $B/telsiz-cert /usr/local/bin/
cp -a $B/telsiz.service /etc/systemd/system/ && systemctl daemon-reload
systemctl start telsiz                # veri biçimi 16.2 ile aynı; veri geri yüklemesi gerekmez
```

---

## İterasyon 15.2 sunucu notları (sürüm numarası değişmedi; deploy edilmedi)

- **Etkinlikler:** kullanıcıya yalnız `cizim` + `sunum` sunulur (`server.conf` → `activities_allow = cizim, sunum`, varsayılan). Eski `anket`/`bilgi-yarismasi`/`xox`
  klasörleri sunucuda **silinmez**, yalnız gizlenir; eski davranış için `activities_allow = *`. `install.sh` artık yalnız `cizim` ve `sunum` kopyalar.
- **Sunum (PPTX/ODP) dönüştürme:** `convert_sandbox = auto|require|off` (varsayılan `auto`: Landlock+seccomp varsa uygulanır, yoksa günlüğe UYARI yazıp yalıtımsız çalışır;
  çekirdek ≥ 5.13 ise `require` önerilir), `convert_timeout = 300`. Hata nedenleri sunucu günlüğünde (`journalctl -u telsiz | grep 'sunum #'`): 16.3'ten itibaren aşama, LibreOffice sürümü, pid, çıkış/sinyal, süre, tepe bellek ve sınırlar, yalıtım durumu ile çıktının başı (512 B) ve sonu (6 KiB). 16.3: `convert_mem_mb` (fiziksel bellek bütçesi, varsayılan RAM'in yarısı) ve `convert_vm_mb` (sanal alan üst sınırı, 16384); teşhis: `sudo sona-sunum-tani`.
  LibreOffice kurulumu `install.sh` içinde `apt` ile denenir; başarısız olursa yalnız uyarı verir — kontrol: `which soffice pdftoppm`. Kurulum **otomatik yeniden yapılmaz**.
- **NACK sınırı (isteğe bağlı sunucu güncellemesi):** iki katmanlı (izleyici başına 1500/sn + genel 12 000/sn RTX bütçesi); istatistik satırında "RTX bütçe reddi". Gerçek VPS'te CPU/trafik etkisi **ölçülmedi**.
- **Sertifika (§25 doğrulaması):** `install.sh` yapılandırmada `tls_cert` varsa dokunmaz (kontrol edildi: `server/install.sh` "tls_cert verilmişse dokunulmaz"). `sona-admin sertifika-al` certbot **`--standalone`** kullanır:
  geçici olarak **80/TCP'yi kendisi dinler**; aynı makinede 80'i tutan bir proxy (ör. Docker'daki Caddy) varsa çakışır. Caddy ile webroot/proxy kurulumu kullanıyorsanız sertifikayı
  Caddy/certbot'unuzla yönetip `tls_cert`/`tls_key` ile sunucuya gösterin ve `sona-admin sertifika-al` çalıştırmayın; mevcut certbot yenileme ayarlarına dokunulmaz.
  `telsiz.service` her kurulumda yeniden yazılır: elle eklenen systemd ayarlarınızı `/etc/systemd/system/telsiz.service.d/*.conf` drop-in'ine taşıyın. Gerçek yenileme akışı bu depoda **denenmedi**.

## İterasyon 15.2 güncelleme ve geri alma (sunucu + Windows istemci)

Protokol v5 değişmedi; 2.12/15.x istemcileri yeni sunucuya, yeni istemci eski v5 sunucuya bağlanır (Admin Paneli, "Sohbeti sil" ve oda rengi/simgesi yalnız yeni sunucuda çalışır).

**Önemli:** WSL'de derlenen hazır `telsiz-server` ikilisi Ubuntu 22.04'te çalışmaz (GLIBC 2.38 ister). Sunucu her zaman kaynak paketten sunucuda derlenir.

### Sunucu (Ubuntu 22.04)
Windows PowerShell — kaynak paketi gönder (`common server third_party`; `third_party` olmadan SQLite derlenmez):
```powershell
scp C:\sona-it15.2-test\server\sona-server-src-it15.2.tar.gz root@<sunucu>:/root/
```
Sunucuda — önce yedek, sonra kurulum:
```bash
sudo -i
TS=$(date +%Y%m%d-%H%M); B=/root/sona-yedek-$TS; mkdir -p $B
systemctl stop telsiz
cp -a /usr/local/bin/telsiz-server /usr/local/bin/sona-admin /usr/local/bin/telsiz-cert $B/
cp -a /etc/systemd/system/telsiz.service $B/; cp -a /etc/systemd/system/telsiz.service.d $B/ 2>/dev/null || true
tar -czf $B/etc-telsiz.tar.gz -C / etc/telsiz
tar -czf $B/var-lib-telsiz.tar.gz -C / var/lib/telsiz        # hesaplar, mesajlar, dosyalar, odalar
tar -czf $B/letsencrypt.tar.gz -C / etc/letsencrypt 2>/dev/null || true
systemctl start telsiz                                          # yedek bitti; kurulum betiği kendisi durdurup başlatır

# bağımlılıklar (install.sh de kurar; elle kontrol için)
apt-get update
apt-get install -y build-essential cmake libasio-dev libssl-dev openssl unzip
apt-get install -y --no-install-recommends libreoffice-impress-nogui poppler-utils \
    fonts-crosextra-carlito fonts-crosextra-caladea fonts-liberation fonts-dejavu-core

rm -rf /root/sona-src && mkdir -p /root/sona-src && tar -xzf /root/sona-server-src-it15.2.tar.gz -C /root/sona-src
cd /root/sona-src/src && bash server/install.sh
```
`install.sh` korur: `/etc/telsiz/server.conf` (varsa dokunmaz), `/etc/telsiz/tls.key` + `tls.crt` (Let's Encrypt deploy-hook'unun kopyaladığı sertifika dahil; asla yeniden üretilmez), `tls_cert`/`tls_key` satırları, `/var/lib/telsiz` verisi, `/etc/letsencrypt` ve certbot yenileme yapılandırması (`renewal/*.conf`, `--deploy-hook "/usr/local/bin/telsiz-cert deploy"` aynı yolda kalır), Caddy/webroot yapılandırması (betik dokunmaz). **Yeniden yazar:** `/etc/systemd/system/telsiz.service` — elle eklenen ayarlar `telsiz.service.d/*.conf` drop-in'inde olmalı (drop-in korunur).

Kurulum sonrası kontrol:
```bash
systemctl status telsiz --no-pager -n 20
journalctl -u telsiz -n 40 --no-pager | grep -Ei "landlock|seccomp|UYARI|HATA|parmak izi"
cat /sys/kernel/security/lsm              # 'landlock' görünmeli (yoksa sunum yalıtımı: auto=uyarılı, require=ret)
sudo telsiz-cert durum                    # sertifika bitişi ve yenileme zamanlayıcısı
certbot renew --dry-run                   # yenileme yolu (webroot/Caddy) hâlâ çalışıyor mu
sona-admin parmakizi                      # Let's Encrypt kullanıyorsan değişmemeli
```

### İlk yönetici ve yönetim komutları
```bash
sudo sona-admin yonetici-ekle <ad> owner      # parola terminalde iki kez sorulur (en az 10 karakter)
sudo sona-admin yonetici-ekle <ad> moderator
sudo sona-admin yonetici-liste
sudo sona-admin yonetici-sifre <ad>           # açık yönetici oturumu anında düşer
sudo sona-admin yonetici-kapat <ad>           # devre dışı + oturum düşer; yonetici-ac <ad> ile geri açılır
sudo sona-admin yonetici-sil <ad>
```
Varsayılan yönetici yoktur. Linux root/SSH bilgileri kullanılmaz. Parola yalnız scrypt özeti olarak `/var/lib/telsiz/admins.tsv` (0600) içindedir.

### panel.conf
Panelden kaydedilen ayarlar `server.conf` yazılabilirse oraya, değilse (systemd `ProtectSystem=strict`, yalnız `ReadWritePaths=/var/lib/telsiz`) `/var/lib/telsiz/panel.conf` dosyasına atomik yazılır. Açılışta önce `server.conf`, sonra `panel.conf` okunur: **aynı anahtarda panel.conf kazanır.** Elle `server.conf` düzenlemesi etkisiz görünüyorsa `panel.conf` içinde aynı anahtar var mı bak. Panel ayarlarını sıfırlamak: `sudo rm /var/lib/telsiz/panel.conf && sudo systemctl restart telsiz`.

### Sunucuyu geri alma
```bash
sudo -i; B=/root/sona-yedek-<TS>
systemctl stop telsiz
cp -a $B/telsiz-server $B/sona-admin $B/telsiz-cert /usr/local/bin/
cp -a $B/telsiz.service /etc/systemd/system/; systemctl daemon-reload
systemctl start telsiz
```
Veri biçimi eskiyle uyumludur; eski sunucu yeni dosyaları (`admins.tsv`, `audit`, yasak listesi, `panel.conf`) yok sayar. Sonuç: geri almada yasaklar ve panel ayarları etkisiz kalır, "Sohbeti sil" sınırları eski sunucuda uygulanmaz (silinen geçmiş yeniden görünür). Tam geri dönüş gerekirse veriyi de yedekten aç: `systemctl stop telsiz; rm -rf /var/lib/telsiz; tar -xzf $B/var-lib-telsiz.tar.gz -C /; systemctl start telsiz` (yedekten sonraki mesajlar kaybolur). Sertifikaya ve `/etc/letsencrypt`'e geri almada dokunma. *Doğrulanmadı:* eski 2.12 ikilisinin yeni `reads` "x:" anahtarlarıyla çalışması gerçek veride denenmedi.

### Windows istemci
Sona'yı kapat (tepsi simgesi → Çık), sonra PowerShell:
```powershell
$h="C:\Sona"                                   # kurulu klasörün; kendi yolunu yaz
Rename-Item $h "$h-yedek-$(Get-Date -f yyyyMMdd-HHmm)"
Expand-Archive C:\sona-it15.2-test\Sona-Windows-x64.zip -DestinationPath (Split-Path $h)   # Sona\ klasörü çıkar
```
Ayarlar ve kayıtlı sunucular kullanıcı profilinde kalır (klasör değişince kaybolmaz). Geri alma: yeni klasörü sil, `-yedek-…` klasörünü eski adına çevir.

## Güvenli bağlantı (iterasyon 15, protokol v5) — sunucu VE uygulama birlikte

Eski uygulamalar yeni sunucuya bağlanamaz. Sunucu kurulumu parmak izini ekrana yazar
(sonradan: `sudo bash server/telsiz-admin.sh parmakizi`); kullanıcılar bağlanırken bunu girer.
Sertifika, anahtar yönetimi, geçiş ve geri dönüş: `docs/SECURITY.md`.

**Parmak izi dağıtmadan davet:** güvenilir sertifika alın (kullanıcılar yalnız adres + şifre girer, kullanıcı adını
ilk girişte sunucu sorar):
```bash
sudo sona-admin sertifika-al alan ses.ornek.com e-posta@ornek.com   # DNS A kaydı + 80/TCP açık olmalı
sudo sona-admin sertifika-al ip 203.0.113.7                         # IP sertifikası, certbot >= 5.4, 6 günlük (deneysel)
sudo sona-admin sertifika-durum                                     # bitiş ve yenileme zamanlayıcısı
sudo sona-admin sertifika-geri-al                                   # kendinden imzalıya dön
```
Yenilemede sunucu yeniden başlatılmaz, bağlantılar kesilmez. Pinli kayıtlı kullanıcılar CA'ya geçişte bir kez
"Kayıtlı parmak izini sil" düğmesine basar. Gerçek Let's Encrypt akışı bu depoda **denenmedi**.

---

## SQLite depolama (iterasyon 13, DENEYSEL, varsayılan KAPALI) — sunucu

Sürüm numarası ve protokol değişmedi. Hiçbir şey yapmazsanız sunucu eskisi gibi düz dosyalarla çalışır. SQLite'ı denemek için (önce veri dizininin yedeğini alın):

1. Sunucu kaynağını `common server third_party` ile gönderin (yukarıdaki `tar` komutları güncellendi) ve `sudo bash server/install.sh` ile yeniden derleyin; `third_party` yoksa SQLite derlenmez ve uyarı verilmez, yalnız dosya arka ucu çalışır.
2. `sudo systemctl stop telsiz && sudo cp -a /var/lib/telsiz /var/lib/telsiz.yedek`
3. Deneme: `sudo telsiz-server -c /etc/telsiz/server.conf --migrate-sqlite --dry-run` (hiçbir şeyi etkinleştirmez; rapor `/var/lib/telsiz/migration-report-*-dryrun.json`).
4. Gerçek geçiş: `sudo telsiz-server -c /etc/telsiz/server.conf --migrate-sqlite` (eski dosyalara dokunmaz), sonra `/etc/telsiz/server.conf` içine `storage = sqlite` ekleyip `sudo systemctl start telsiz`.
5. Yedek (**yalnızca `sona.db`**; `files/`, `profiles/`, `uploads/`, `activity-data/` dahil değil — tam yedek için sunucuyu durdurup `/var/lib/telsiz` klasörünü kopyalayın). Veritabanı yedeği (sunucu çalışırken de): `sudo telsiz-server -c /etc/telsiz/server.conf --backup /var/backups/sona-$(date +%F).db`. Denetim: `--verify-db`. Geri yükleme (sunucu durmuşken): `--restore <dosya>`.
6. Geri dönüş: sunucuyu durdurun, `--export-files /var/lib/telsiz-dosya` çalıştırın, `storage` satırını silin, `data_dir` değerini yeni dizine çevirin (eski ikili `storage` anahtarını reddeder). Dışa aktarım anına kadarki veriyi içerir.

Bu iterasyonda **üretim sunucusunda hiçbir komut çalıştırılmadı**; yukarıdaki adımlar yalnız sentetik veriyle test edildi.

---

## Sürüm 2.12'ye güncelleme (performans ve kararlılık) — sunucu ve uygulama

Protokol aynı (v4), veri biçimi aynı: eski uygulamalar yeni sunucuya, yeni uygulama eski sunucuya bağlanır.
Yedekli, adım adım güncelleme ve geri dönüş komutları: **[RELEASE_GUIDE.md](RELEASE_GUIDE.md)** (§4–§6).

## Sürüm 2.11'e güncelleme (Sunum İnceleme) — sunucu ve uygulama

Bu sürüm yeni bir yetenek (etkinliklere dosya yükleme + PowerPoint dönüştürme) getirdiği için hem sunucu hem uygulama
güncellenmeli. Sunucu kurulumu LibreOffice'i de kurar (ilk seferde birkaç dakika, ~400 MB disk).

1. Sunucu (Windows PowerShell):
   ```powershell
   $P = "YOUR_PROJECT_DIR"
   tar -czf "$env:TEMP\telsiz-server.tar.gz" -C "$P" common server third_party
   scp "$env:TEMP\telsiz-server.tar.gz" root@192.0.2.10:/root/
   ```
   PuTTY'de:
   ```bash
   cd ~ && rm -rf telsiz && mkdir telsiz && tar -xzf telsiz-server.tar.gz -C telsiz && cd telsiz && sudo bash server/install.sh
   sudo sona-admin etkinlikler      # en altta "Sunum dönüştürücü: kurulu" yazmalı
   ```
2. Uygulama: `.\scripts\build-windows.ps1` ile derle, yeni zip'i herkese gönder.

## Sürüm 2.10'a güncelleme (etkinlik platformu) — sunucu ve uygulama

Bu güncellemeden sonra yeni etkinlikler için uygulamayı yeniden derlemen ya da arkadaşlarının güncellemesi gerekmez.

1. Sunucu (Windows PowerShell):
   ```powershell
   $P = "YOUR_PROJECT_DIR"
   tar -czf "$env:TEMP\telsiz-server.tar.gz" -C "$P" common server third_party
   scp "$env:TEMP\telsiz-server.tar.gz" root@192.0.2.10:/root/
   ```
   PuTTY'de:
   ```bash
   cd ~ && rm -rf telsiz && mkdir telsiz && tar -xzf telsiz-server.tar.gz -C telsiz && cd telsiz && sudo bash server/install.sh
   ```
   Çıktıda `etkinlik: cizim` ve `etkinlik: sunum` görünmeli (kullanıcıya yalnız bu ikisi sunulur; `activities_allow`).
2. Uygulama: tepsideki Sona'dan çık, `.\scripts\build-windows.ps1` ile derle, yeni zip'i **herkese** gönder
   (bu sürüm bir kez herkeste olmalı).
3. Bundan sonra yeni etkinlik: `ETKINLIK-KILAVUZU.md`'yi yapay zekâya ver → dosyaları bir klasöre kaydet →
   Sona'da *Klasör seç* ile dene → `.\scripts\etkinlik-yukle.ps1 <klasör>` ile yükle.

## Sürüm 2.9'a güncelleme (okundu bilgisi + etkinlikler) — sunucu da güncellenmeli

Bu sürümde **hem sunucu hem uygulama** güncellenmeli. Protokol aynı (v4): eski uygulamalar bağlanmaya devam eder ama
okundu bilgisini ve etkinlikleri göremez.

1. Sunucu (Windows PowerShell):
   ```powershell
   $P = "YOUR_PROJECT_DIR"
   tar -czf "$env:TEMP\telsiz-server.tar.gz" -C "$P" common server third_party
   scp "$env:TEMP\telsiz-server.tar.gz" root@192.0.2.10:/root/
   ```
   PuTTY'de:
   ```bash
   cd ~ && rm -rf telsiz && mkdir telsiz && tar -xzf telsiz-server.tar.gz -C telsiz && cd telsiz && sudo bash server/install.sh
   ```
   Kurulum çıktısında `etkinlik: cizim` ve `etkinlik: sunum` satırlarını görmelisin (eski `anket`/`bilgi-yarismasi`/`xox` klasörleri sunucuda kalır ama `activities_allow` ile gizlenir; silinmez).
   Kontrol: `sudo sona-admin etkinlikler`.
2. Uygulama: tepsideki Sona'dan çık, `.\scripts\build-windows.ps1` ile yeniden derle, yeni zip'i arkadaşlarına gönder.
   Zip `sounds` klasörünü içermez; açarken senin seslerin yerinde kalır.
3. Kendi etkinliğini yazmak için: `server/activities/README.md` (API rehberi ve 3 örnek). Yeni etkinliği sunucuda
   `/var/lib/telsiz/activities/<ad>/` klasörüne kopyalamak yeterli; sunucuyu yeniden başlatmak gerekmez.
   `sona-admin sifirla` etkinlik klasörünü silmez.

## Sürüm 2.8'e güncelleme (bildirim sesleri)

Yalnızca uygulama değişti. **Önemli:** zip'i açarken `telsiz\sounds` klasörünün üzerine yazma; zip bu klasörü
içermez, senin 43 sesin olduğu gibi kalır. Derleme sırasında konsolda `Bildirim sesleri: 43 dosya` satırını görmelisin.
Klasöre yeni ses ekleyince yeniden derlemek yeterli. Adında `&`, `<`, `>` ya da `"` olan dosyalar atlanır (uyarı yazar).

## Sürüm 2.7'ye güncelleme

Yalnızca uygulama değişti; sunucu 2.6 ile aynı (2.6'ya güncellemediysen önce aşağıdaki 2.6 adımlarını uygula).
Tepsideki Sona'dan çık, `.\scripts\build-windows.ps1` ile yeniden derle ve yeni zip'i arkadaşlarına gönder.

## Sürüm 2.6'ya güncelleme

Bu sürümde **hem uygulama hem sunucu** güncellenmeli (oda düzenleme ve dosya numarası düzeltmesi sunucuda).
Protokol aynı (v4): eski uygulamalar bağlanmaya devam eder ama oda renklerini/simgelerini göremez.

1. Sunucu (Windows PowerShell'den; klasör yolu kendi bilgisayarına göre):
   ```powershell
   $P = "YOUR_PROJECT_DIR"
   tar -czf "$env:TEMP\telsiz-server.tar.gz" -C "$P" common server third_party
   scp "$env:TEMP\telsiz-server.tar.gz" root@192.0.2.10:/root/
   ```
   PuTTY'de:
   ```bash
   cd ~ && rm -rf telsiz && mkdir telsiz && tar -xzf telsiz-server.tar.gz -C telsiz && cd telsiz && sudo bash server/install.sh
   ```
   Geçmiş, hesaplar, dosyalar ve odalar korunur.
2. Uygulama: tepsideki Sona'dan çık, yeniden derle (`.\scripts\build-windows.ps1`), yeni zip'i arkadaşlarına gönder.
3. Dosya hatası yaşayan arkadaşın için ek bir şey gerekmez: yeni uygulama yanlış eşleşmiş eski kayıtları ilk açılışta
   kendiliğinden ayıklar; dosyayı yeniden "Kaydet" demesi yeterli.
4. Odayı düzenlemek için odaya sağ tık → **Odayı düzenle**. Tema: Ayarlar → Genel → Görünüm.

## Sürüm 2.5'e güncelleme

Yalnızca uygulama değişti; **sunucuyu güncellemen gerekmez** (2.4 sunucusuyla tam uyumlu).

1. Tepsideki Sona'dan çık, Windows'ta yeniden derle (Bölüm 1.2, aynı komut) ve yeni zip'i arkadaşlarına gönder.
2. Sona'yı bir kez aç: Başlat menüsüne kendiliğinden eklenir. Artık Başlat'ta "Sona" diye aratabilir, sağ tık →
   **Başlangıç'a sabitle** / **Görev çubuğuna sabitle** yapabilirsin. Masaüstü kısayolu: Ayarlar → Genel → Kısayol oluştur.
   (Görev çubuğuna daha önce eski exe'yi sabitlediysen o sabitlemeyi kaldırıp yenisini sabitle.)
3. Mikrofon filtreleri: Ayarlar → Ses → **Gelişmiş filtreler**. "Mikrofon testi" açıkken klavyeye basarak/masaya vurarak
   farkı hemen duyabilirsin. Uzak ses filtresi için beyaz çizgiyi, normal konuşurken çubuğun geçtiği yerin biraz soluna çek.
4. Sona zaten açıkken tekrar açarsan eski pencere kapanır ve yenisi açılır (aynı anda iki kopya çalışmaz).

## Sürüm 2.4'e (Sona) güncelleme

Uygulamanın adı artık **Sona**. Protokol değişmedi (v4): 2.3 ile 2.4 birbirine bağlanabilir, ama
**sunucu adını/simgesini Ayarlar'dan değiştirmek için sunucuyu da güncelle**.

1. Eski uygulamayı tamamen kapat: sistem tepsisindeki simgeye sağ tık → **Çıkış**.
2. Windows'ta yeniden derle (Bölüm 1.2, aynı komut). Çıktı artık:
   `C:\telsiz-build\dist\Sona\Sona.exe` ve `C:\telsiz-build\dist\Sona-Windows-x64.zip`.
   Ayarların, kayıtlı sunucuların ve şifren yeni uygulamada aynen durur.
3. Sunucuyu güncelle (Bölüm 3 → Güncelleme). Geçmiş, hesaplar ve dosyalar korunur.
4. Sunucu adı ve simgesi: **Ayarlar → Sunucular → Bağlı sunucu**. Değişiklik herkeste anında görünür ve kalıcıdır
   (`server.conf` içindeki `server_name` yalnızca hiç değiştirilmemişse kullanılır).
5. Port alanı kaldırıldı, hep **7777** kullanılır. Farklı port gerekirse adresi `alan.adi.com:8000` şeklinde yaz.
6. Yönetim komutunun kısa adı da var: `sudo sona-admin` (eski `sudo telsiz-admin` aynen çalışır).
   Sunucu tarafındaki servis/klasör adları (`telsiz` servisi, `/etc/telsiz`, `/var/lib/telsiz`) çakışma olmasın diye aynı kaldı.
7. İndirilen dosyalar artık **İndirilenler/Sona** klasörüne kaydedilir.

## Sürüm 2.3'e güncelleme

2.3 **protokol v4** kullanır: **sunucu ve herkesin uygulaması birlikte güncellenmeli.**

- **Kalıcı hesaplar:** her kullanıcı adı, o adla ilk bağlanan bilgisayara bağlanır (bilgisayarın benzersiz kimliği
  kullanılır; sunucu yalnızca özetini saklar). Başka bir bilgisayar aynı adı kullanamaz; mesajlar da kişiye bağlıdır,
  herkes yalnızca kendi mesajını silebilir. Bilgisayar değiştiren biri için: `sudo sona-admin serbest <ad>`.
- Güncellemeden sonra her ad **ilk bağlanan** bilgisayarı sahiplenir: arkadaşlarına kendi adlarıyla bağlanmalarını söyle.
- Temiz bir başlangıç istersen güncellemeden sonra `sudo sona-admin sifirla`.
- 4K / çift monitör takılması için grafik varsayılanı değişti (bkz. Sorun giderme).

## Sürüm 2.2'ye güncelleme

2.2 **protokol v3** kullanır (mesaj silme, görüntü NACK'leri): **sunucu ve herkesin uygulaması birlikte güncellenmeli.**
Eski uygulama yeni sunucuya "sürüm uyumsuz" hatasıyla bağlanamaz; arkadaşlarına yeni zip'i gönder.

1. Windows'ta yeniden derle (Bölüm 1.2). Yeni bir kütüphane yok; `qwave` Windows'un kendi parçası.
2. Sunucuyu güncelle (Bölüm 3 → Güncelleme). Sohbet geçmişi, dosyalar ve profiller korunur.
3. Pencere taşıma hâlâ takılıyorsa: **Ayarlar → Genel → Performans → Grafik arabirimi** ile "Direct3D 11 – uyumlu sunum"
   ya da "OpenGL"i dene (uygulamayı yeniden başlat). Sorun yaşarsan "Otomatik"e geri al.

## Sürüm 2.1'e güncelleme

2.1 aynı protokolü (v2) kullanır: 2.0 istemcileri ve sunucusu ile uyumludur. Yalnızca Windows uygulamasını yeniden derlemen yeterli
(Bölüm 1.2). Sunucuda dosya kaydetme küçük bir sağlamlık düzeltmesi aldı; istersen Bölüm 3 → Güncelleme ile sunucuyu da güncelle.

## Sürüm 2.0'a güncelleme (önce bunu oku)

Sürüm 2.0 **protokol v2** kullanır: sunucu ve tüm istemciler birlikte güncellenmeli. Eski 1.x uygulaması yeni sunucuya bağlanamaz
("sürüm uyumsuz" hatası verir); arkadaşlarına yeni `Sona-Windows-x64.zip` dosyasını gönder.

1. **Windows'ta yeniden derle** (Bölüm 1.2 ile aynı komut). vcpkg ilk seferde yalnızca yeni eklenen `speexdsp` (yankı engelleme)
   kütüphanesini derler; birkaç dakika sürer.
2. **Sunucuyu güncelle** (Bölüm 3 → Güncelleme). Mevcut şifre, odalar ve sohbet geçmişi korunur; eski mesaj kayıtları yeni biçimle uyumludur.
3. İstersen `/etc/telsiz/server.conf` dosyasına dosya paylaşım sınırlarını ekle (eklemezsen varsayılan 1024 MB'dır):
   ```
   file_quota_mb = 1024
   max_file_mb = 1024
   ```

**Sunucuda saklanan veriler** (`/var/lib/telsiz`): `history/` oda mesajları (süresiz, hiç silinmez) · `dm/` özel mesajlar ·
`files/` paylaşılan dosyalar (toplam kota aşılınca en eskiler silinir, mesaj kaydı kalır) · `profiles/` avatar ve arka planlar ·
`uploads/` yarım kalan yüklemeler (72 saat dokunulmazsa temizlenir).

---

## BÖLÜM 1 — Windows: derleme ve taşınabilir .exe

### 1.1 Bir kerelik kurulumlar

1. **Visual Studio 2022 veya 2026 Community**: https://visualstudio.microsoft.com/tr/vs/community/
   Kurulumda **"C++ ile masaüstü geliştirme"** iş yükünü işaretle (MSVC, Windows SDK ve CMake bununla gelir).
2. **Git**: https://git-scm.com/download/win (varsayılan ayarlarla kur).
3. **Qt 6.8.3 (MSVC 2022 64-bit + Qt Multimedia)**. İki yoldan birini seç:
   - **A) Hesapsız, komutla (önerilen):** Python kurulu olmalı (https://www.python.org, kurarken "Add to PATH" işaretli). Sonra normal PowerShell'de:
     ```powershell
     pip install aqtinstall
     aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -m qtmultimedia -O C:\Qt
     ```
   - **B) Qt Online Installer** (Qt hesabı ister): https://www.qt.io/download-qt-installer
     `Qt 6.8.3` → **MSVC 2022 64-bit** ve **Additional Libraries → Qt Multimedia** seç. Kurulum yeri `C:\Qt` olsun.

   Her iki yolda da sonuç `C:\Qt\6.8.3\msvc2022_64` klasörü olmalı.

### 1.2 Derleme (tek komut)

Başlat menüsünden **"Developer PowerShell for VS 2022"** aç ve şunları çalıştır:

```powershell
cd YOUR_PROJECT_DIR
Set-ExecutionPolicy -Scope Process Bypass
.\scripts\build-windows.ps1
```

- **İlk çalıştırma 20–40 dakika sürer:** vcpkg indirilir, FFmpeg (NVENC + AMF + QSV + x264) ve Opus derlenir. Sonraki derlemeler 1–2 dakika.
- Derleme klasörü `C:\telsiz-build`. Bilerek OneDrive dışında: gigabaytlarca ara dosya senkronize edilmesin.
- Qt başka bir yere kurulduysa: `.\scripts\build-windows.ps1 -QtDir "D:\Qt\6.8.3\msvc2022_64"`
- Sıfırdan derlemek için: `.\scripts\build-windows.ps1 -Clean`

### 1.3 Çıktı

```
C:\telsiz-build\dist\Sona\Sona.exe            <- uygulama (+ yanındaki DLL'ler)
C:\telsiz-build\dist\Sona-Windows-x64.zip     <- arkadaşlarına göndereceğin dosya
```

- ZIP'i açan herkes `Sona.exe`'yi **kurulum yapmadan** çalıştırabilir. Qt, FFmpeg, Opus ve Visual C++ çalışma zamanı içinde gelir.
- **Desteklenen sistemler:** Windows 10 (1809+) ve Windows 11, 64-bit. Windows 7/8 ve 32-bit sistemler Qt 6 tarafından desteklenmez.
- **Klasörün tamamı gerekir:** exe tek başına kopyalanırsa çalışmaz. Dağıtırken ZIP'i gönder.
- **SmartScreen uyarısı:** exe imzasız olduğu için ilk açılışta "Windows bilgisayarınızı korudu" çıkabilir → **Ek bilgi → Yine de çalıştır**.

---

## BÖLÜM 2 — Ubuntu 22.04 sunucu (PuTTY)

### 2.1 Dosyaları sunucuya gönder (Windows PowerShell)

Normal PowerShell yeterli; Windows 10/11'de `tar` ve `scp` hazır gelir:

```powershell
cd YOUR_PROJECT_DIR
tar -czf $env:TEMP\telsiz-server.tar.gz common server third_party
scp $env:TEMP\telsiz-server.tar.gz root@192.0.2.10:/root/
```

Sunucuya `root` değil başka bir kullanıcıyla (ör. `ubuntu`) giriyorsan `root@` yerine o kullanıcının adını, `/root/` yerine `~/` yaz.
PuTTY'nin `pscp` aracını tercih edersen: `pscp $env:TEMP\telsiz-server.tar.gz root@192.0.2.10:/root/`

### 2.2 PuTTY ile bağlan ve kur

PuTTY → Host Name: `192.0.2.10`, Port: `22` → Open → kullanıcı adı ve şifre.

```bash
cd ~
mkdir -p telsiz && tar -xzf telsiz-server.tar.gz -C telsiz
cd telsiz
sudo bash server/install.sh
```

Betik sırayla şunları yapar:

1. Paketleri kurar (`build-essential`, `cmake`, `libasio-dev`).
2. Sunucuyu derler ve `/usr/local/bin/telsiz-server` olarak kurar.
3. **Sunucu şifresini sorar.** Arkadaşlarının uygulamaya gireceği şifre budur; boş bırakırsan rastgele üretilip ekrana yazılır.
4. `/etc/telsiz/server.conf` yapılandırmasını oluşturur.
5. `telsiz` adlı **systemd servisi** kurar: sunucu yeniden başlasa bile otomatik açılır, çökerse 2 saniyede kalkar.
6. Güvenlik duvarında (ufw) **7777/TCP** ve **7777/UDP** portlarını açar (SSH da açık kalır).

Sonunda **"Sona sunucusu ÇALIŞIYOR"** yazısını görmelisin.

### 2.3 Barındırma firmasının güvenlik duvarı

Bazı VPS firmalarının web panelinde ayrı bir güvenlik duvarı bulunur. Varsa orada da şunları aç:
**7777 TCP** ve **7777 UDP** (UDP açık değilse sohbet çalışır ama ses ve görüntü gitmez).

### 2.4 Alan adı (sona.example.com)

Windows PowerShell'de kontrol et:

```powershell
nslookup sona.example.com
```

- Çıktıda **192.0.2.10** görünüyorsa hazırsın; uygulamada adres olarak `sona.example.com` yazabilirsin.
- Görünmüyorsa alan adını aldığın firmanın DNS panelinde bir **A kaydı** ekle:
  - **Ana alan adı başka bir web sitesine bağlı değilse:** Ad `@`, Değer `192.0.2.10`.
  - **Ana alan adında başka bir sunucuda çalışan bir site varsa**, onu bozmamak için alt alan adı kullan: Ad `ses`, Değer `192.0.2.10`. Uygulamada adres `ses.sona.example.com` olur.

  DNS değişikliğinin yayılması birkaç dakikadan birkaç saate kadar sürebilir. O arada IP ile bağlanabilirsin.

### 2.5 Bağlantıyı test et (Windows)

```powershell
Test-NetConnection sona.example.com -Port 7777      # TcpTestSucceeded : True olmalı
```

Uygulamada: **Sunucu adresi** `sona.example.com` (veya `192.0.2.10`; port her zaman 7777), **Kullanıcı adı** istediğin bir ad, **Şifre** kurulumda belirlediğin şifre.
Bir ses odasına girince sol altta **"Ses bağlandı"** yeşil görünmeli. Sarı "Ses bağlanıyor..." takılı kalırsa UDP 7777 kapalı demektir (bkz. 2.3).

---

## BÖLÜM 3 — Sunucu yönetimi (PuTTY)

Kısa yol: **`sudo sona-admin`** (komut listesini gösterir)

| İş | Komut |
|---|---|
| Durum + son bağlantılar | `sudo sona-admin durum` |
| Kayıtlı kullanıcılar | `sudo sona-admin kullanicilar` |
| Kullanıcı yeni bilgisayara geçti | `sudo sona-admin serbest <ad>` (adın bilgisayar kaydı kalkar, ilk bağlanan sahiplenir) |
| Hesabı tamamen sil | `sudo sona-admin hesap-sil <ad>` |
| Sunucu şifresini değiştir | `sudo sona-admin sifre` |
| **Sunucuyu sıfırla** (tüm mesajlar, kullanıcılar, dosyalar, odalar — geri alınamaz) | `sudo sona-admin sifirla` → onay için `SIFIRLA` yaz |
| Durum (systemd) | `sudo systemctl status telsiz` |
| Canlı log | `sudo journalctl -u telsiz -f` (çıkış: Ctrl+C) |
| Son 100 satır log | `sudo journalctl -u telsiz -n 100 --no-pager` |
| Yeniden başlat | `sudo systemctl restart telsiz` |
| Durdur / başlat | `sudo systemctl stop telsiz` / `sudo systemctl start telsiz` |
| Şifreyi gör | `sudo grep '^password' /etc/telsiz/server.conf` (yönetim panelinden değiştirildiyse panel ayarı geçerlidir, bu komut eski değeri gösterir) |
| Ayarları düzenle | `sudo nano /etc/telsiz/server.conf` → Ctrl+O, Enter, Ctrl+X → `sudo systemctl restart telsiz` |
| Disk kullanımı | `sudo du -sh /var/lib/telsiz/*` |

**Güncelleme:** 2.1'deki gibi yeni `telsiz-server.tar.gz` dosyasını gönder, sonra:

```bash
cd ~ && rm -rf telsiz && mkdir telsiz && tar -xzf telsiz-server.tar.gz -C telsiz && cd telsiz && sudo bash server/install.sh
```

Yapılandırma, sohbet geçmişi, özel mesajlar, profiller ve dosyalar korunur.

---

## Sorun giderme

| Belirti | Çözüm |
|---|---|
| `install.sh`: `$'\r': command not found` | Dosya Windows satır sonlarıyla bozulmuş: `sed -i 's/\r$//' server/install.sh` |
| "Bağlantı reddedildi" | `sudo systemctl status telsiz` ile servisi kontrol et; çalışıyorsa güvenlik duvarına bak (2.3) |
| "Bağlantı zaman aşımına uğradı" | TCP 7777 kapalı (firma paneli veya ufw): `sudo ufw status` |
| Sohbet var, ses/görüntü yok | UDP 7777 kapalı |
| "Çok fazla hatalı deneme" | 5 yanlış şifreden sonra o IP 60 sn engellenir; bekle |
| PowerShell betiği açılmıyor | `Set-ExecutionPolicy -Scope Process Bypass` komutunu aynı pencerede tekrar çalıştır |
| Derlemede C++ hatası | Hata çıktısının tamamını kopyalayıp gönder |
| "Sürüm uyumsuz" | Sunucu ile uygulama farklı sürümde; ikisini de 2.0'a güncelle |
| Ses gecikmesi yüksek | Önce `ping 192.0.2.10` ile ağ gecikmesine bak (aşağıya bkz.); ayarlardan **Ses → Düşük gecikme modu**nu aç |
| Karşı taraf kendi sesini yankı olarak duyuyor | **Ses → Yankı engelleme** açık olmalı; hoparlör sesini biraz kıs ya da kulaklık kullan |
| 4K / yüksek DPI monitörde pencere takılıyor, 1080p'de akıcı | 2.3'te "Otomatik" grafik ayarı klasik sunum + monitörün kendi GPU'su kullanır. Hâlâ olursa Ayarlar → Genel → Grafik arabirimi'nden "OpenGL"i dene. NVIDIA'da MPO sorunu için sürücüyü güncelle |
| "Adı başka bir bilgisayara kayıtlı" | Ad başka bir bilgisayarda kullanılmış. Sunucuda `sudo sona-admin serbest <ad>` |
| Kapattım ama çalışmaya devam ediyor | Bilerek böyle: saat yanındaki tepsi simgesine sağ tık → **Çıkış**. İstemezsen **Ayarlar → Genel** |
| Dosya yükleme yarıda kaldı | Aktarım listesinde ▶ ile devam ettir; uygulama yeniden açılınca da kaldığı yerden sürer |

### Gecikme hakkında

Uygulamada sol altta görünen **ms** değeri sunucuya gidiş-dönüş süresidir (ping). Bunu yazılım düşüremez: evden sunucuya
kadar olan internet hattının fiziksel gecikmesidir. Karşılaştırmak için PowerShell'de `ping 192.0.2.10` çalıştır; uygulamadaki
değer bununla aynıysa sorun ağdadır (Wi-Fi yerine kablo, modemde başka yoğun trafik olmaması, operatör yönlendirmesi).
Türkiye içinde 1 Gbps bir sunucuya kablolu bağlantıyla tipik değer 10–35 ms'dir; Wi-Fi ve bazı operatörlerde 60–70 ms görülebilir.

Yazılım tarafındaki gecikme 2.0'da düşürüldü: **Düşük gecikme modu** 10 ms ses paketleri kullanır ve tampon (jitter buffer)
ağ iyi olduğunda 30 ms'ye kadar küçülür. Kişiden kişiye toplam ses gecikmesi ≈ ping + 40–60 ms'dir.

## Admin Paneli: ilk yönetici (iterasyon 15.2)
Yönetici hesabı sunucu şifresinden ayrıdır ve yalnız terminalden açılır (varsayılan hesap yoktur):

```bash
sudo sona-admin yonetici-ekle <ad> owner   # parola terminalde sorulur
sudo sona-admin yonetici-liste
sudo sona-admin yonetici-sifre <ad>        # açık oturumlar düşer
sudo sona-admin yonetici-kapat <ad>        # yonetici-ac / yonetici-sil de var
```
Sonra istemcide Ayarlar > Sunucular > "Admin Paneline Git". Panel ayarları `server.conf` yazılabilirse oraya, değilse `<veri_dizini>/panel.conf` dosyasına yazılır (açılışta server.conf'tan sonra okunur; systemd `ProtectSystem=strict` altında `/etc` salt okunur olduğundan bu gerekir). `sona-admin sifre` panel.conf'taki eski `password` satırını da siler.

**Güncelleme/geri alma:** yeni `telsiz-server` ikilisini koyup servisi yeniden başlat. Geri almak için eski ikiliyi geri koy: yönetici dosyası ve denetim kaydı eski sürümce yok sayılır, mevcut veri bozulmaz. TLS sertifika ayarlarına (`tls_cert`) dokunulmaz.

## İterasyon 15.2.2 sunucu notları (sürüm numarası değişmedi; deploy edilmedi)
- Yeni: Admin Paneli > Etkinlikler > **Eklenti Yükle** (yalnız owner). Paket SDK klasörünün `.zip`'i ya da klasörün kendisi.
  Yüklenen paket doğrulanır, özet onaylanınca **kapalı** kurulur; "Kullanıcılara aç" ayrı adımdır. Ayrıntı: `docs/PLUGIN_SDK_PLAN.md` §8.
- Yeni dosyalar (veri dizininde, yedeğe dahil): `<veri>/activities/.state/*.info` (panelden kurulan paketlerin kaydı),
  `<veri>/activities/.removed` (kaldırılanlar; `install.sh` bunları geri kopyalamaz), `<veri>/activities/.staging/` (geçici).
- Mevcut veriler, SQLite/dosya depolama, yönetici hesapları, sertifikalar (Let's Encrypt/certbot webroot, Caddy) ve etkinlik verileri
  değişmez; güncelleme adımları "İterasyon 15.2 güncelleme ve geri alma" ile aynıdır, yalnız kaynak paket adı
  `sona-server-src-it15.2.2.tar.gz`.
- Eski sunucu (15.2.2 öncesi) ile yeni istemci: Admin Paneli eklenti yükleme reddedilir ("owner oturumu gerekir" ya da aktarım
  hatası); diğer her şey çalışır.
