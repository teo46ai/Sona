# Derleme, Test ve Paketleme

> Tüm komutlar kaynaktan (2.11.0) doğrulandı. **Derleme çıktısının tamamını okuma** — yalnızca hata satırları.

## 1. Ön koşullar

| Araç | Sürüm / not |
|---|---|
| CMake | ≥ 3.21 |
| C++ | C++20, C11 |
| Visual Studio | 2022 (v17) veya 2026 (v18), *"C++ ile masaüstü geliştirme"* iş yükü |
| Qt | 6.7+ (`find_package`; `WindowContainer`), build betiği varsayılanı `C:\Qt\6.8.3\msvc2022_64`; **Qt Multimedia** bileşeni zorunlu |
| vcpkg | FFmpeg (`avcodec,swscale,nvcodec,amf,qsv,x264,gpl`) + Opus + SpeexDSP önceden derlenir |
| Otomatik indirilen | miniaudio 0.11.21, RNNoise v0.2 (ilk `cmake` sırasında GitHub'dan) |
| Sunucu (Linux) | `libasio-dev`, `build-essential`, `cmake`; Sunum etkinliği için `libreoffice-impress-nogui poppler-utils` |
| Test (Linux) | `libopus-dev`, Qt6 (`Qt6Gui`, `Qt6Multimedia`), `libavcodec-dev libavutil-dev`, `libx11-dev`, `pkg-config` |

## 2. Windows istemcisi

### 2.1 Tek komut (önerilen)
Developer PowerShell (VS 2022/2026) içinde:
```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\scripts\build-windows.ps1
```
Parametreler (hepsi isteğe bağlı):
```powershell
.\scripts\build-windows.ps1 -QtDir C:\Qt\6.8.3\msvc2022_64 -VcpkgRoot C:\vcpkg -BuildDir C:\telsiz-build -Clean
```
Betiğin yaptıkları: VS bulma → x64 dev shell → vcpkg bootstrap → CMake (Ninja varsa, yoksa VS üreticisi,
`TELSIZ_BUILD_SERVER=OFF`) → `--config Release --parallel` → `windeployqt --release --qmldir client\qml --no-translations
--no-opengl-sw --no-compiler-runtime` → Qt'nin `multimedia\ffmpegmediaplugin.dll` + FFmpeg DLL'lerini silme → vcpkg DLL'leri
+ VC++ CRT kopyalama → zip.

Çıktı:
```
<BuildDir>\client\Sona.exe (veya ...\Release\Sona.exe)   ← betik iki yolu da dener
<BuildDir>\dist\Sona\Sona.exe (+ DLL'ler)               ← taşınabilir, kurulumsuz çalışır
<BuildDir>\dist\Sona-Windows-x64.zip
```

### 2.2 Elle CMake
```bat
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat

cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DCMAKE_PREFIX_PATH=C:/Qt/6.8.0/msvc2022_64
cmake --build build --config Release

C:\Qt\6.8.0\msvc2022_64\bin\windeployqt.exe --release --qmldir client\qml build\client\Release\Sona.exe
```
İlk yapılandırma 10–40 dk (FFmpeg derlenir). RNNoise MSVC'de sorun çıkarırsa `-DTELSIZ_RNNOISE=OFF`
(gürültü engelleme anahtarı devre dışı görünür). FFmpeg elle kuruluysa `-DFFMPEG_ROOT=C:/ffmpeg`.

### 2.3 Windows çalıştırma / duman testi
```powershell
.\build\dist\Sona\Sona.exe
$env:TELSIZ_AUTOCONNECT="127.0.0.1|test|test"; $env:TELSIZ_MULTI=1; .\build\dist\Sona\Sona.exe
$env:TELSIZ_SCREENSHOT="ekran.png"; .\build\dist\Sona\Sona.exe    # birkaç sn sonra görüntü alıp çıkar
```

## 3. Linux istemcisi
> Qt ≥ 6.7 gerekir (`client/CMakeLists.txt`); Ubuntu 22.04/24.04 sistem Qt paketleri daha eskidir. Güncel adımlar: `docs/en/build-linux.md` (güncel sürümde doğrulanmadı).
```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-declarative-dev qt6-multimedia-dev \
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-shapes \
  qml6-module-qtmultimedia qml6-module-qtquick-window qml6-module-qtqml-workerscript \
  qml6-module-qtquick-templates libavcodec-dev libavutil-dev libswscale-dev libopus-dev \
  libx11-dev libxext-dev libxfixes-dev libxrandr-dev

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/client/sona-desktop          # ÇIKTI ADI: sona-desktop (README'deki "telsiz-desktop" yanlış)
```
Linux'ta yakalama X11 (MIT-SHM) ile; Wayland'da yalnızca XWayland pencereleri görünür, sistem sesi paylaşımı yok.
`TELSIZ_BUILD_SERVER` yalnızca `NOT WIN32` durumunda etkilidir.

## 4. Sunucu (Ubuntu 22.04 / 24.04)
```bash
sudo bash server/install.sh            # paketler + derleme + /usr/local/bin + systemd + sysctl + ufw
sudo journalctl -u telsiz -f           # canlı log
sudo sona-admin durum                  # kısa ad: telsiz-admin
```
`install.sh` yaptıkları: apt (`build-essential cmake libasio-dev openssl unzip` + LibreOffice/poppler/fonts) → yalnızca
`server/` klasörünü `/tmp/telsiz-build`'e derler → `telsiz` sistem kullanıcısı, `/var/lib/telsiz`, `/etc/telsiz` →
`telsiz-server` + `telsiz-admin` (+ `sona-admin` symlink) → `server/activities/*` örneklerini `DATADIR/activities`'e
kopyalar → yapılandırma (yoksa `server.conf.example` + rastgele şifre) → `/etc/sysctl.d/99-telsiz.conf`
(rmem/wmem 8 MB) → `telsiz.service` (Restart=always, ProtectSystem=strict, Nice=-5, LimitNOFILE=65536) →
ufw 7777/tcp+udp.

Yalnızca sunucuyu derlemek:
```bash
cmake -S server -B /tmp/telsiz-build -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/telsiz-build -j"$(nproc)"
```
Yapılandırma ve veri: `/etc/telsiz/server.conf`, `/var/lib/telsiz`. Elle çalıştırma:
`telsiz-server -c ./server.conf --port 7777` (config yoksa `./telsiz-data` kullanır).

### Sunucu yönetimi (`sudo sona-admin`)
| Komut | Etki |
|---|---|
| `durum` | systemd, çevrimiçi kullanıcılar, disk, son bağlantılar |
| `kayit [N]` / `izle` | günlük / canlı günlük |
| `kullanicilar` | kayıtlı hesaplar (ad, cihaz bağlı mı, son görülme) |
| `serbest <ad>` | cihaz kaydını kaldır |
| `hesap-sil <ad>` | hesabı sil |
| `sifre` | şifre değiştir + yeniden başlat |
| `sifirla` | TÜM veri (etkinlik paketleri hariç) |
| `etkinlikler` | paketler + dönüştürücü durumu |
| `etkinlik-kur <klasör\|tar.gz\|zip\|->` `[kimlik]` | kur/güncelle |
| `etkinlik-sil <kimlik>` / `etkinlik-veri-sil <kimlik>` | paket / `kalici/` verisi sil |

## 5. Sunucusuz test (mock server)
```bash
python3 tools/mock_server.py                      # port 7777, şifre "test"
python3 tools/mock_server.py --port 7777 --password test --video
```
3 oda, 2 sahte kullanıcı; birden fazla istemci bağlanırsa aralarında ses/sohbet/yayın gerçekten aktarılır.
Desteklenen mesajlar sınırlıdır (`MSG` sözlüğü dosyanın başında): **protokol v2** seviyesinde. Etkinlik, okundu,
oda meta ve profil resmi mesajları **yoktur** — bu özellikleri test ederken gerçek sunucu kullan.

## 6. Testler

Tüm C++ testleri CMake/CTest'e bağlıdır (`TELSIZ_BUILD_TESTS`, varsayılan ON):
`cmake --build <build> --config Release` sonrası `ctest --output-on-failure`.
Windows'ta 15 test (it. 7: + `test_ui_models`, `ui_regression`; it. 6.1: `test_receiver_lifetime` (R1 kopyasız sunum ömrü, d3d11va + yazılım çözücü) ve MSVC ASan
DLL'i varsa `test_receiver_lifetime_asan` (`/fsanitize=address`; `asancontrol` kipi negatif kontrol). `test_audio_engine`
~590 sn sürer. `ui_regression` Python 3 + gerçek `Sona.exe` gerektirir (~60 sn, pencere açmaz).
Elle derleme komutları aşağıda yalnızca tek tek çalıştırma içindir.

### 6.1 Ses hattı (Opus + jitter + kayıp)
```bash
g++ -std=c++20 -O2 -Icommon -Iclient/src tests/test_audio_pipeline.cpp \
    client/src/audio/JitterBuffer.cpp -lopus -o test_audio
./test_audio
```

### 6.2 Ses filtreleri
```bash
g++ -O2 -std=c++20 -Iclient/src tests/test_voice_filters.cpp client/src/audio/VoiceFilters.cpp -o test_voice
./test_voice
```

### 6.2b Ses motoru (cihazsız üretim AudioEngine) ve ses benchmark'ı
CTest `test_audio_engine` (~590 sn, CTest zaman sınırı 1200 sn; gerçek zamanlı adımlama + A-09 simülasyonu).
Tek test: `test_audio_engine <ad>` (`histogram tx20 tx10 vad mix churn clip deafen drain drainclick device aec
aecdrift startstop drift spike ratest fracres aecsim aeclong aecfrac aeccausal`).
A-09 saat sapması dengelemesi DENEYSEL, üretimde varsayılan kapalı (`Config::aecDriftComp=false`); A-09
testleri/benchmark'ları karşılaştırma için açıkça açar.
`device` testi miniaudio null arka ucunu kullanır (ses kartı gerekmez).

```powershell
C:\telsiz-build\client\bench_audio.exe all 3     # SENTETİK: DSP aşamaları, 1-25 konuşmacı miks, 10/20 ms, SNR (~3.5 dk)
C:\telsiz-build\client\bench_audio.exe aec 45 frac both   # AEC ERLE, 0..±500 ppm, A-09 dengeleme kapalı/açık (~35 dk)
C:\telsiz-build\client\bench_audio.exe aecsim 120 all       # A-09 bileşen simülasyonu (sanal zaman; sweep|prof|delay|long|all)
C:\telsiz-build\client\bench_audio.exe wakeup 120           # A-11 kayıp uyandırma
C:\telsiz-build\client\bench_audio.exe hw 15 [--load N] [--proaudio]   # FİZİKSEL: varsayılan cihazlar (çıkış sesi 0) + pasif ppm
C:\telsiz-build\client\bench_audio.exe hwaec "<mikrofon>" "<hoparlör>" 90 both   # FİZİKSEL AEC (ses DUYULUR; "-" = varsayılan)
# A-09 teşhis (SENTETİK, kesirli model): ERLE, en kötü 1 sn, nedensellik payı, gecikme olayları.
#   İsteğe bağlı ortam: AEC_PPM="100,-200" AEC_SERIES=1 AEC_PHASE_US=2500 AEC_STALL="50,15"
#   AEC_CAND="starve=1,high=588,servo=50"
C:\telsiz-build\client\bench_audio.exe aecdiag 60 20 both    # [sn] [yankı ms] [on|off|both]
```
Sonuçlar ve yöntem: `docs/PERFORMANCE_BASELINE.md` §6 ve §7.

**Fiziksel tekrar (kullanıcı, sırayla; 2026-12-05 sonuçları PERFORMANCE_BASELINE §7.4):**
1. Cihaz adları: uygulama ses ayarlarındaki adlar (ya da `hwaec` çıktısının başındaki "Cihazlar" satırı).
2. A-09 fiziksel AEC — iki ayrı saatli cihaz (ör. USB mikrofon + dahili/HDMI hoparlör), sessiz oda, hoparlör
   (kulaklık değil) orta seste: `bench_audio.exe hwaec "<mikrofon>" "<hoparlör>" 90 both > hwaec.md`.
   Uzak uç sesi DUYULUR; dengeleme kapalı ve açık sırayla ölçülür. Karşılaştırma için aynı komut `"-" "-"` ile.
   Dengeleme ancak fiziksel ölçümde kapalıdan kötü olmadığı gösterilirse varsayılan yapılabilir.
3. A-10 yük altında: `bench_audio.exe hw 15 --load 16`, ardından `bench_audio.exe hw 15 --load 16 --proaudio`.
4. A-12: `bench_audio.exe hwloss "<mikrofon>" "<hoparlör|->" 120` (ve sonuna `mute` ile tekrar) — koşu sırasında
   alıcıyı çıkar, ~20 sn sonra tak; tablo: yakalama geri çağrısı ve paket/sn, beklenen kayıpta 0. Uygulamada:
   seçili mikrofonla konuşurken mikrofonu çıkar → "Seçili mikrofon bulunamadı" bildirimi, karşı
   tarafa ses gitmemeli; tak → "Seçili mikrofon yeniden bağlandı", mute durumu değişmemeli.

### 6.3 Görüntü kayıp kurtarma (gerçek H.264 + kayıplı ağ simülasyonu)
```bash
moc client/src/video/StreamReceiver.h -o moc_sr.cpp
g++ -std=c++20 -O2 -fPIC tests/test_video_recovery.cpp client/src/video/StreamReceiver.cpp moc_sr.cpp \
    client/src/platform/Platform.cpp -Icommon -Iclient/src \
    $(pkg-config --cflags --libs Qt6Gui Qt6Multimedia libavcodec libavutil) -lX11 -o test_video
./test_video 10 6 30        # kayıp %, FEC K, tek yön ms
```

Windows (CTest'teki ikili): `C:\telsiz-build\client\test_video_recovery.exe <kayıp%> <FEC K> <tek yön ms> [jitter ms] [kopya%] [tohum=1234] [rtx yuva]`.
Matris: `python scripts\bench-recovery.py C:\telsiz-build\client [çıktı.jsonl] [--seeds 3] [--video-only] [--quick]`
(simülatör zamanlamaya bağlı; karşılaştırmayı ≥3 tohumla yap; başka yük altında koşma).

### 6.3b Görüntü hattı benchmark'ı (Windows, gerçek GPU; CTest dışı)
```powershell
python scripts\bench-video.py C:\telsiz-build\client [--enc nvenc] [--tag ad] [--out x.jsonl] [--quick]   # 10 profil, ~4 dk
C:\telsiz-build\client\bench_video.exe list                       # monitörler + kodlayıcılar
C:\telsiz-build\client\bench_video.exe run --h 2160 --fps 60 --kbps 40000 --content scroll --enc nvenc [--viewers 4] [--keystorm 16]
C:\telsiz-build\client\bench_video.exe sleep 15 [media]           # zamanlayıcı çözünürlüğü (boşta / etkin medya, P-01)
C:\telsiz-build\client\bench_video.exe churn 24 3 nvenc,x264       # yeniden başlatma / izleyici / çözünürlük; bellek + tutamaç
```
Ek `run` seçenekleri: `--content static|scroll|motion|color`, `--join N` (izleyiciler sırayla katılır, ilk kare
süresi), `--loss-at SN` (yapay kayıp geri bildirimi → uyarlama/kodlayıcı yeniden açma), `--dump x.raw` (son sunulan
kare; `python tools\video-quality.py a.raw b.raw [--color]` PSNR/SSIM/renk farkı).
Ortam (yalnızca geliştirme/ölçüm): `TELSIZ_GPU_ENCODE=1` (deneysel NVENC D3D11 GPU yolu; uygulamada ayar
`stream/gpuEncode`), `TELSIZ_GPU_SYNC=0` (GPU yolunda olay sorgusu yerine yalnızca Flush), `TELSIZ_D3D_DEBUG=1`
(D3D11 hata ayıklama katmanı + `churn` sonunda canlı nesne raporu; Graphics Tools gerekir), `TELSIZ_VIDEO_SWDECODE=1`
(alıcıda yazılım çözücü), `TELSIZ_MIN_IDR_MS=<ms>` (IDR hız sınırı, varsayılan 250).
Çok yayıncılı sunucu belleği: `sfu_bench ... --video-pps 4000 --video-subs 2 --publishers 16`.
Varsayılan kaynak **sentetik GPU dokusu** (`--src synthetic`): ekranı kullanmaz, bilgisayar kullanılırken koşulabilir.
`--src screen` birincil (ya da `--mon N`) monitörü kaplayan içerik penceresi açar ve DXGI Desktop Duplication kullanır.
Sentetik kaynak `TELSIZ_CAPTURE_SYNTHETIC` ile yalnızca `bench_video` ikilisine derlenir (Sona.exe'de yok).
`bench_video` PDB ile derlenir; çökmede yığın izi yazar. Sonuç tabloları ve yöntem: `docs/PERFORMANCE_BASELINE.md` §8.

### 6.4 Alıcı sınır testi (ağ başlığı sıkılaştırması)
```bash
moc client/src/video/StreamReceiver.h -o moc_sr.cpp
g++ -std=c++20 -O2 -fPIC tests/test_receiver_limits.cpp client/src/video/StreamReceiver.cpp moc_sr.cpp \
    client/src/platform/Platform.cpp -Icommon -Iclient/src \
    $(pkg-config --cflags --libs Qt6Gui Qt6Multimedia libavcodec libavutil) -lX11 -o test_limits
./test_limits
```
Geçersiz `count` (0xFFFF) ve dev `frameId` sıçramasının bellek/CPU şişirmediğini doğrular
(`docs/ENGINEERING_AUDIT.md` V-01/V-02).

### 6.5 Sunucu duman testi (çalışan sunucuya karşı)
```bash
python3 tests/server_smoke.py 127.0.0.1 7777 <şifre>

# Uzun mesaj / kod paylaşımı (2.14.1) — sunucu kendi başlatılır; SONA_STORAGE=file|sqlite
SONA_STORAGE=sqlite python3 tests/server_long_chat.py build/server/telsiz-server 17801 /tmp/long
# Eski sunucu ikilisiyle uyumluluk (önceki sürüm kaynağından derlenmiş ikili gerekir)
python3 tests/server_long_chat_compat.py <eski telsiz-server> 17841 /tmp/long-old
# Yükleme yönü kaybı günlüğü (sunucu stats_interval = 2 ile çalışıyor olmalı)
python3 tests/server_uplink_loss.py 127.0.0.1 7777 <şifre> <sunucu günlük dosyası>
```
25+ adım: yanlış şifre, çift ad, UDP Hello, ses iletimi, sohbet/geçmiş, DM, avatar/banner, devam ettirilebilir dosya
yükleme/indirme, silme yetkisi, görüntü + NACK, oda adı/rengi/simgesi, okundu, etkinlik kataloğu/başlatma/durum.
Sunucu 2.11+ olmalı. Test **sunucunun veri klasörüne `deneme` etkinlik paketi yazar** (`tests/server_smoke.py:243`,
`data_dir` varsayılan `/var/lib/telsiz`) — testi çalıştıran kullanıcının bu klasöre yazma yetkisi olmalı
(yerelde `sudo` ya da `-c` ile veri klasörü ayarlanmış test sunucusu kullan).

### 6.6 Görsel kontrol (ekran görüntüsü)
```bash
TELSIZ_UI=settings:1 TELSIZ_SCREENSHOT=ayarlar.png ./build/client/sona-desktop
```
`TELSIZ_UI`: `settings:<sayfa>`, `stream`, `switcher`, `activities`, `roomedit:<sıra>`, `sounds:<slot>`, `image:<yol>`.

### 6.7 Arayüz testleri ve UI benchmark'ı (Windows, pencere açmaz)
```powershell
python tests\ui_regression.py --exe C:/telsiz-build/client/Sona.exe          # QML uyarısı, sızıntı, gizle/göster
python scripts\ui-screens.py --a <taban.exe> --b C:/telsiz-build/client/Sona.exe   # görsel eşitlik (Pillow, numpy)
python scripts\bench-ui.py --exe C:/telsiz-build/client/Sona.exe --only idle_conn,chat10000,scale,background
```
Hepsi `QT_QPA_PLATFORM=offscreen` + yazılım render, yalıtılmış profil, null ses ve `tools/ui_synth_server.py`
(sentetik v4 sunucu: oda/kullanıcı/geçmiş/sel/durum değişimi/yazıyor/avatar) kullanır; çalışan gerçek Sona'ya
dokunmaz. Sonuçlar gerçek GPU penceresine eşdeğer değildir. `bench-ui.py` senaryoları: `startup`, `idle`,
`idle_conn`, `overhead_off`, `idle_voice`, `chat100/1000/10000`, `scale`, `dialogs`, `reconnect`, `watch`,
`background`; `psutil` gerekir, `--gpu` PDH GPU sayaçları.

Ortam değişkenleri (yalnızca geliştirme/ölçüm):
- `TELSIZ_UI_METRICS=<dosya.jsonl>` — `UiMetrics`: işaretler (`engine`, `first_frame`, `usable`, `session`,
  `chat_filled`), saniyelik kare aralığı/render yüzdelikleri, düşen kare, ana iş parçacığı meşguliyeti, iş parçacığı
  CPU, sinyal hızları, canlı QObject. `TELSIZ_UI_METRICS_MS` (örnek aralığı, 1000), `TELSIZ_UI_METRICS_OBJ`
  (nesne ağacı taraması her N örnekte, 5; 0 kapalı). Ayarlanmamışsa hiçbir şey kurulmaz.
- `TELSIZ_UI_BENCH="adım;adım"` — `idle:<ms>[:ad]`, `wait:<ms>`, `waitsession:<ms>`, `snapshot:<etiket>`, `settings:<n>`,
  `dialogs:<n>`, `popups:<n>` (profil kartı / onay penceresi, `Main.benchPopup`), `channels:<n>`, `scroll:<n>`,
  `select:<satır>`, `watch:<n>:<uid>`, `reconnect:<n>`, `hide`, `show`, `minimize`, `quit`;
  15.2.1: `chat:<işlev>` (ChatView işlevi, ör. `chat:scrollToEnd`), `chatup:<px>` (kullanıcı benzeri yukarı kaydırma),
  `chatgeom:<etiket>` (görünür temsilci geometrisi + takip durumu kaydı, `type: chatgeom`).
- Görsel taban (UI modernizasyonu sonrası piksel eşitliği iki sürüm arasında değil, kaydedilmiş tabana karşı):
  `python scripts/ui-screens.py --b <Sona.exe> --save-baseline <klasör>` ve sonraki değişiklikte
  `--baseline <klasör>`; `--scale 1.5` / `2` yüksek DPI koşusu (ayrı taban klasörü).
- `TELSIZ_PROFILE_DIR=<klasör>` — QSettings/QStandardPaths yalıtımı, kısayol/otomatik başlatma atlanır.
- `TELSIZ_NULL_AUDIO=1` — ses cihazı açmadan null arka uç.
- Offscreen: `QT_QPA_FONTDIR=C:\Windows\Fonts`, QML uyarıları için `QT_FORCE_STDERR_LOGGING=1`.

### 6.8 İterasyon 12 testleri

- `test_runtime_coordinator`, `test_receiver_set`, `test_history_merge`: Qt'siz/Qt Core birim testleri (CTest). `test_receiver_set` Linux'ta da derlenir: `g++ -std=c++20 -fsanitize=thread -Iclient/src -Icommon tests/test_receiver_set.cpp -lpthread` (ASan/UBSan: `-fsanitize=address,undefined`). Sahte alıcıdır; gerçek decoder kanıtı değil.
- `qml_api_surface`: `python scripts/qml-api-surface.py --build-dir <derleme>\client --baseline tests/qml_api_surface.txt` (çıkış 0 aynı, 1 fark, 2 girdi hatası). Bilinçli API değişikliğinde tabanı `--update` ile yenile.
- `python tests/resource_app_scenarios.py <ON derleme>\client\Sona.exe` artık 5 senaryo (`active_watched_hide_show`: mock sunucu `--video` + `TELSIZ_AUTOWATCH=2`).
- Taban/yeni A/B: `scripts/bench-ui.py --exe <Sona.exe> --only startup,idle,idle_conn,chat10000,scale`, `scripts/bench-resource.py hidden <client_dir>`.

## 7. Linux sunucu testleri (WSL2 / Ubuntu)

Tek komut (Release + ASan/UBSan/LSan; smoke + limit/bütünlük; geçici veri ve yerel portlar):

```bash
bash scripts/test-server-linux.sh [kaynak_dizini]
```

Betik `~/.cache/sona-it3` altında ayrı derleme/veri dizinleri kullanır; Windows build/vcpkg dizinlerine
dokunmaz. Bağımlılık: `g++`, `cmake`, `ninja`, `libasio-dev`, `python3`. Çıkış kodu başarısızlıkta sıfır dışıdır.
Ayrıntı: `docs/ENGINEERING_AUDIT.md` §5.

Paket ayrıca istemcinin Qt'siz ağ çekirdeğini derler: `fuzz_protocol` (ASan/UBSan), `test_transport_close` (TSan),
`test_activity_scan`; sunucu için `server_network.py` (çerçeveleme/fuzz/yaşam döngüsü), `server_integrity.py`
(`/dev/full` ile ENOSPC), `server_crash.py` (SIGKILL). Sanitizer raporu çıkarsa paket başarısız olur.

Ses motoru (Qt'siz, üretim kaynakları; Opus/SpeexDSP/RNNoise yerel kaynaklardan derlenir, root/ağ gerekmez):

```bash
OPUS_TAR=/mnt/c/vcpkg/downloads/xiph-opus-v1.6.1.tar.gz SPEEXDSP_TAR=/mnt/c/vcpkg/downloads/speexdsp-1.2.1.tar.gz \
RNNOISE_DIR=/mnt/c/telsiz-build/_deps/rnnoise-src MINIAUDIO_DIR=/mnt/c/telsiz-build/_deps/miniaudio-src \
  bash scripts/test-audio-linux.sh [kaynak_dizini]     # ASan/UBSan/LSan tüm ses testleri + TSan + C malloc sayımı
```

Performans (ayrıntı ve sonuçlar: `docs/PERFORMANCE_BASELINE.md`):
```bash
bash scripts/bench-server-linux.sh          # SFU yük/ölçek benchmark'ı (sentetik), eşik ihlalinde çıkış 1
```
```powershell
python scripts\bench-recovery.py C:\telsiz-build\client   # kayıp/RTT/jitter/kopya kurtarma matrisi
```

### 7.x İterasyon 17: stres, hata enjeksiyonu, soak (Linux/WSL, yerel, sentetik)
Hepsi yalnız 127.0.0.1, geçici veri dizini, kendi port aralığı; üretim sunucusuna bağlanmaz. Sonuçlar WSL/sentetik, VPS kapasitesi değildir.
```bash
bash scripts/stress-server-linux.sh [kaynak] [--only B1,C,O4] [--duration 15] [--storage file|sqlite]   # kapasite merdiveni (profiller: tools/soak/stress.py)
python3 tests/server_convert_lifecycle.py <telsiz-server> <fixture_dizini> <çalışma_dizini>            # PPTX yaşam döngüsü (LibreOffice+poppler; fixture: tests/fixtures/pptx/make_pptx.py)
SONA_STORAGE=file|sqlite [SONA_CRASH_BENCH=<sfu_bench>] python3 tests/server_crash_loop.py <telsiz-server> <port> <çalışma_dizini> [tur=20]
bash scripts/soak-test-linux.sh --mode smoke|quick|extended|soak|long [--duration SN] [--users N --video 1080p60|4k60|none --net normal|moderate|heavy --storage file|sqlite ...]
bash scripts/soak-test-linux.sh stop latest | report latest | list      # Windows: scripts\soak-test.ps1 -Mode/-Stop/-Report/-List/-Resume
```
Soak koşuları `~/.cache/sona-soak/runs/<kimlik>/` altında: `state.json`, `telemetry.jsonl`, `report.md|html`, `failure/` (FAILED/ABORTED/DEADLOCK
günlükleri). `INTERRUPTED` = koşucu beklenmedik öldü (PASS sayılmaz); `--resume` yeni segment açar. `server_network.py` artık tam
çıktısını `$WORK/network-<etiket>-<depolama>.out` dosyasına yazar. WSL'de root yoksa netem/cgroup/gerçek disk dolması yapılamaz.

### 7.y İterasyon 17 istemci tamamlama (Windows; WSL'de yerel test sunucusu; yalnız 127.0.0.1)
```powershell
$env:QT_QPA_PLATFORM_PLUGIN_PATH="C:\Qt\6.8.3\msvc2022_64\plugins\platforms"; $env:PATH="C:\Qt\6.8.3\msvc2022_64\bin;$env:PATH"
python tests\reconnect_app_scenarios.py C:\telsiz-build\client\Sona.exe [--only tcp_cut,server_restart,udp_dead,transient,storm,watch,file,mute,activity,security]
python tests\client_leak_cycles.py C:\telsiz-build\client\Sona.exe [--n 50] [--groups reconnect,channels,settings,dialogs,popups,watch,perf,chat] [--out sonuc.json]
client\test_audio_engine.exe reliab            # Linux sanitizer: scripts/test-audio-linux.sh (liste 'reliab' içerir)
client\test_receiver_lifetime.exe [hw|sw|loop|all]   # TELSIZ_LOOP_CYCLES=240 ile daha uzun döngü; test_receiver_lifetime_asan aynı
python scripts\bench-recovery.py C:\telsiz-build\client --quick           # istemci kurtarma matrisi (3 temsilci profil için §12.5 betiği)
# Windows istemci soak (Sona.exe gerçekten çalışır; sunucu WSL'de):
.\scripts\soak-test.ps1 -Client -Mode smoke|quick|extended|soak|long [-Exe C:\yol\Sona.exe]
.\scripts\soak-test.ps1 -Client -Stop latest | -Report latest | -List      # koşu dizini %LOCALAPPDATA%\sona-soak\client-runs\<kimlik>
```
`reconnect_app_scenarios.py` ve `client_leak_cycles.py` sunucuyu kendisi başlatır (WSL `~/.cache/sona-it17/build-release/telsiz-server` gerekir; `scripts` içindeki
sync betiği ya da `scripts/soak-test-linux.sh` derler). Her koşu yalnız kendi başlattığı süreçleri sonlandırır. İstemci soak: yalnız smoke/kısa doğrulandı.

### 6.9 İterasyon 21.1 (dil, font, Unicode)

- `test_i18n_unicode` (yerel Windows platformu; offscreen kullanmayın), `i18n_language` (30 katalog yükleme),
  `python tools/check_translations.py`, `python tools/i18n_bulk.py status`.
- İt. 21.2: `test_identity_policy` (Qt'siz), Linux'ta `python3 tests/server_identity.py <yeni> [eski sunucu]`
  (eski ikiliyle mevcut hesap uyumluluğu).
- `TELSIZ_NO_CAPTURE=1`: ekran/pencere kaynağı sayımını kapatır; arayüz testlerinde ayarlıdır.
- Karma dilli sohbet örneği: `python tools/ui_synth_server.py --mixed`.
- Yeni dil/metin akışı: `LOCALIZATION_GUIDE.md`.

## 8. Bilinen derleme tuzakları
- `Sona.exe` çalışırken DLL'ler kilitli → betik `dist` klasöründen çalışan süreci kapatmayı dener; kapanmazsa
  tepsiden *Çıkış* yap.
- vcpkg beklendiği yerde değilse: `-VcpkgRoot`; Qt'de `Qt6Multimedia` yoksa betiğin ön kontrolü durur.
- `sounds/` içinde adında `& < > "` olan ses dosyası `.qrc`'yi bozar → CMake uyarı verip dosyayı atlar.
- Windows paketi x264 içerdiği için **GPL**.
- `telsiz-server` Windows'ta derlenmez (kök CMake kuralı). Linux istemci derlemesi sunucu derlemesiyle aynı ağaçta
  yapılabilir (`TELSIZ_BUILD_SERVER=ON`).

### 6.8 Performance Monitor (iterasyon 8)

- `test_perf_monitor` (Qt'siz çekirdek + eşzamanlılık), `test_system_stats` (`--bench N`: PDH/DXGI maliyeti).
- `python tests/perf_privacy.py <Sona.exe>`: sahte sunucuya bağlı istemcinin tanılama raporunda gizli dize olmamalı.
- Ortam değişkenleri: `TELSIZ_UI=perf` (paneli aç), `TELSIZ_PERF_LOG=<dosya>` (her ölçümde JSONL, `tickCostUs` dahil),
  `TELSIZ_PERF_DIAG=<dosya>` (8 sn sonra tanılama JSON'u yaz).
- Sanitizer (WSL g++): Qt'siz `PerfSnapshot/PerfHealth/PerfCollector` ASan+UBSan ve TSan ile derlenir.
- Maliyet benchmark'ları (elle; CTest'e eklenmez): `bench_audio perfcmp [konuşmacı=10] [sn=14] [tekrar=3] [periyot_ms=0]`
  (taban / kapalı / açık, eşleştirilmiş); `bench_video run --src synthetic --h 1080 --fps 60 --perfmon closed|open [--audio N]
  [--perfperiod ms]` (satırlar `PERFMON`, `RXMUTEX`, `AUDIOMIX`, `METRIK video_perfmon|video_audiomix`). Probe kodu:
  `tests/perf_probe.h` + `client/src/perf/PerfSources{Audio,Video}.h` (PerfMonitor ile paylaşılır). `TELSIZ_PERF_GPU=1`: panel
  olmadan GPU aboneliği (Adaptive Engine benzetimi).

### 6.9 Adaptive Engine (iterasyon 9)

- CTest: `test_adaptive_policy` (Qt'siz, her platform; sanitizer'a uygun), `test_adaptive_sender` (Windows; sentetik GPU kaynağı + x264, ekrana dokunmaz).
- A/B/C benchmark (elle; CTest'e eklenmez): `bench_video run ... --perfmon closed --adaptive off|shadow|active [--audio N]`. Satırlar `ADAPTIVE`, `METRIK video_adaptive`
  (karar sayıları, kalite değişimi, `step()` maliyeti). `--adaptive` için `--perfmon` gerekir (politika probe anlık görüntüsünü okur).
  Gerçek CPU darboğazı: süreci iki çekirdeğe sınırla (`Start-Process ... -PassThru` sonra `$p.ProcessorAffinity = 12`) ve `--enc x264 --sw 3840 --sh 2160 --h 2160 --kbps 40000`.
  Eşleştirilmiş serpiştirilmiş tekrar betiği örneği: `docs/PERFORMANCE_BASELINE.md` §13.
- Uygulama içi: `TELSIZ_ADAPTIVE=off|shadow|active`, `TELSIZ_ADAPTIVE_LOG=1` (karar satırları `qInfo` ile), panel: Performans → "Uyarlamalı motor".

### 6.10 Self-Healing Engine (iterasyon 10)

- CTest: `test_recovery_policy` (Qt'siz, her platform; sanitizer'a uygun), `test_healing_audio` (gerçek `AudioEngine`, null arka uç; Windows), `test_healing_sender`
  ve `test_healing_video` (gerçek `StreamSender`/`StreamReceiver`, sentetik kaynak, x264 + yazılım çözücü; ekrana/GPU'ya dokunmaz; Windows).
- Uygulama düzeyi senaryolar (elle): `python tests/healing_app_scenarios.py <Sona.exe> [--only ad,ad]`. Offscreen, null ses, yalıtılmış profil, `tools/mock_server.py`;
  hata enjeksiyonu `TELSIZ_FAULT`. Çalışan Sona'ya dokunmaz. Qt DLL'leri için `C:\Qt.8.3\msvc2022_64in` PATH'e eklenir (betik yapar).
- Linux sanitizer (WSL): `g++ -std=c++20 -fsanitize=address,undefined|thread -Iclient/src tests/test_recovery_policy.cpp client/src/healing/RecoveryPolicy.cpp`.
- Uygulama içi: `TELSIZ_HEALING=off|shadow|active`, `TELSIZ_HEALING_LOG=1`, panel: Performans → "Kendi kendini onarma".
- Not: `tools/mock_server.py --video` akışı güncel istemcide kare tamamlamıyor (`framesComplete = 0`); H5 bu yüzden uygulama düzeyinde değil `test_healing_video` ile sınanır.

### 6.11 Kaynak yönetimi (iterasyon 11)
- Birim: `test_resource_policy` (saf politika; Linux: `g++ -std=c++20 -fsanitize=address,undefined -Iclient/src tests/test_resource_policy.cpp client/src/resource/ResourcePolicy.cpp`). Gerçek alıcı: `test_resource_video` (gizli duraklat/kıs/devam, H5 yanlış alarm 0).
- Uygulama düzeyi (**`-DTELSIZ_FAULT_INJECTION=ON` derleme** gerekir; paket derlemesi OFF): `python tests/resource_app_scenarios.py <Sona.exe>` — `TELSIZ_HIDE="gizleSn,gösterSn"`, `TELSIZ_RESOURCE=off|shadow|active`, `TELSIZ_RESOURCE_LOG=1`.
- Ölçüm: `python scripts/bench-resource.py hidden|game|app <client_dir> [--reps 3] [--secs 15]`; `bench_video run ... --hidden pause|throttle`; `game_sim.exe [thr] [sn] [işMs] [fps]` (SENTETİK oyun yükü).
- Çalışma dizini değil `C:\telsiz-build`'dan `ctest` (seri); `test_audio_engine` ≈600 sn.

## 8. Sunucu SQLite arka ucu (iterasyon 13, deneysel)

- Derleme: `cmake -S server -B build-srv -G Ninja -DCMAKE_BUILD_TYPE=Release` (`SONA_SQLITE` varsayılan: `third_party/sqlite` varsa ON; `-DSONA_SQLITE=OFF` önceki ikiliyle aynı). `telsiz-server -v` SQLite sürümünü yazar.
- Seçim: yapılandırmada `storage = sqlite` (varsayılan `file`). Eski veri varsa önce `telsiz-server -c <conf> --migrate-sqlite [--dry-run]` (sunucu durmuşken). Ayrıntı ve CLI tablosu: `docs/SQLITE_STORAGE_PLAN.md`.
- Testler (hepsi `scripts/test-server-linux.sh` içinde; ayrı koşmak için): `tests/test_sqlite_store.cpp` (`g++ ... -DSONA_WITH_SQLITE third_party/sqlite/sqlite3.c; ./t_sqlite <dizin>`), `tests/server_storage.py <ikili> <port> <dizin> [--dump x.json]` (`SONA_STORAGE=file|sqlite`), `tests/migration_test.py <ikili> <dizin>`, `server_crash.py` (`SONA_STORAGE=sqlite`).
- Ölçüm: `bash scripts/bench-storage-linux.sh`, `bash scripts/bench-storage-media-linux.sh` (WSL: `SONA_STORAGE_WORK` ile çalışma dizini; farklı kaynak yolundan kalan eski CMake önbelleği hata verir → `SONA_TEST_WORK` ile temiz dizin).
- İterasyon 13.1: `tests/server_sqlite_fault.py <ikili> <port> <dizin>` (RLIMIT_FSIZE ile sunucu düzeyi disk dolması), `tests/sqlite_wal_growth.py <ikili> <port> <dizin> [mesaj]` (uzun okuyucu/yedek WAL ölçümü); `scripts/test-server-linux.sh` sonunda backend bazında GEÇTİ/BAŞARISIZ/ATLANDI matrisi basar; `scripts/bench-storage-media-linux.sh` için `SONA_MEDIA_CASES="regex"` ile kısa koşu ve tekil checkpoint duraklamaları.
- Windows `ctest` istemci tarafına dokunmaz; `test_activity_scan` `server/src`'yi derler (Windows'ta SQLite derlenmez: `SONA_WITH_SQLITE` tanımsız).

## 9. Etkinlik / SDK testleri (iterasyon 14)

- `ctest -R test_activity` (Windows): paket tarayıcı, manifest doğrulaması, kısıtlı ortam sınırları.
- `python3 tests/server_activity.py <telsiz-server> <port> <çalışma-dizini> [--storage file|sqlite]` (Linux; sunucuyu
  kendisi başlatır; `scripts/test-server-linux.sh` içinde de çalışır).
- `python tools/activity_lint.py <klasör> ...`
- Sunucu paketini elle/otomatik açan senaryolarda onay gerekir; `TELSIZ_AUTOAPPROVE=1` yalnız
  `-DTELSIZ_FAULT_INJECTION=ON` derlemesinde vardır. Yerel klasör kipi (`TELSIZ_AUTOACTIVITY=local:<yol>`) sormaz.
- Linux testleri çalışırken aynı makinede 17890–17894 portlarında başka sunucu bırakma (`migration_test` düşer).

- Windows `ctest` için `PATH`'e `C:\Qt\6.8.3\msvc2022_64\bin`, ayrıca `QT_PLUGIN_PATH=C:\Qt\6.8.3\msvc2022_64\plugins`
  ve `QT_QPA_PLATFORM_PLUGIN_PATH=...\plugins\platforms` verilir (yoksa `offscreen` bulunamaz: çökme/zaman aşımı).
- Linux'ta `libssl-dev` kurulamıyorsa (root yok): `apt-get download libssl-dev` + `dpkg -x` ile
  `~/.local/sona-deps/root`, `libssl.so`/`libcrypto.so` bağlantıları sistem `.so.3` dosyalarına.

## 10. Güvenlik testleri (iterasyon 15)

- Linux matrisi (`scripts/test-server-linux.sh`) TLS, UDP kripto, yakalama, ilk giriş adı (`server_auth_name.py`), sertifika yeniden yükleme (`server_tls_reload.py`) ve sahte certbot ile yönetici aracı (`cert_admin_test.sh`) testlerini içerir; `test_secure_socket` geçici test CA'sıyla CA/IP SAN/pin vakalarını da koşar; `openssl` ve
  Python `cryptography` gerekir.
- `scripts/bench-server-linux.sh [kaynak] [çıktı]`: varsayılan güvenli kip. v4 taban için `SONA_BENCH_SECURE=0` ve
  `SONA_BENCH_TOOL=<güncel ağaç>`.
- `bench_crypto` (CMake hedefi): paket başı AEAD maliyeti.
- Sahte v4 sunucuya bağlanan otomasyon `TELSIZ_AUTOCONNECT="host|ad|şifre|legacy"` kullanır.

## 11. İterasyon 15.2 testleri
Windows (CTest'e kayıtlı): `test_quality_controller`, `test_presentation_check`, `test_link_policy`, `test_link_fetch`, `test_link_service`
(son ikisi için Python 3 gerekir: sahte HTTPS sunucusu `tests/link_mock_server.py`, yalnız 127.0.0.1, test sertifikası her çalıştırmada üretilir (python `cryptography` gerekir: `pip install cryptography`), anahtar depoda tutulmaz;
`TELSIZ_PYTHON=<python.exe>` ile seçilebilir). Linux: `test_child_sandbox` (Landlock/seccomp gerçek çekirdek; yoksa atlanır) CTest'te Linux'ta kayıtlı.
Sunum uçtan uca (gerçek sunucu + LibreOffice + poppler + PPTX fixture'ları): önce `python3 tests/fixtures/pptx/make_pptx.py <dizin>` (python-pptx+Pillow, yalnız test aracı),
sonra `scripts/test-presentation-linux.sh <telsiz-server> <dizin> [auto|require|off]` (18 beklenti). NACK ölçümü: `scripts/bench-nack-linux.sh`.
Linux sunucu paketi: `scripts/test-server-linux.sh` (**çalışırken kaynak ağacını düzenleme**: derleme ve testler değişen dosyaları görür; sonuç atfedilemez hâle gelir).

### 11.1 İterasyon 15.2 E–H ve teslim notları
- Admin/DM/oda testi: `python3 tests/server_admin.py <telsiz-server> <port> <çalışma_dizini> --storage file|sqlite` (yetki, oturum iptali — kapatma, devre dışı, parola değişimi —, scrypt özet saklama, 0600 izin, kaba kuvvet, günlükte parola yok, atomik ayar yazımı, `panel.conf`, yeniden başlatma kalıcılığı).
- Linux paket testi Python bağımlılığı: venv'e `pip install cryptography` (yoksa TLS testleri başarısız olur).
- Windows üretim paketi: `scripts/build-windows.ps1` her zaman `-DTELSIZ_FAULT_INJECTION=OFF` ile yapılandırır. Doğrulama: `Select-String -Path dist\Sona\Sona.exe -Pattern TELSIZ_FAULT -SimpleMatch` boş dönmeli. Geliştirme derlemesinde hata enjeksiyonu gerekiyorsa yeniden `-DTELSIZ_FAULT_INJECTION=ON` verin.
- Linux kaynak paketi: `git archive HEAD server common third_party` — `third_party` olmadan SQLite derlenmez.
- Hazır Linux ikilisi derlendiği dağıtımın glibc'sine bağlıdır; Ubuntu 22.04 hedefi için 22.04'te derleyin (`install.sh`).
- Landlock ABI kontrolü (sunucuda): `cat /sys/kernel/security/lsm` içinde `landlock` olmalı; sunucu açılış günlüğü `landlock ABI N` yazar.

### 11.2 İterasyon 15.2.1 (sohbet + embed)
- `python tests/chat_embed_regression.py --exe C:/telsiz-build/client/Sona.exe [--history 1000] [--cold] [--keep]` (CTest:
  `chat_embed_regression`; Qt eklenti yolu gerekir → geliştirme ortamında/`dev.cmd` altında çalıştırın). Gerçek `ChatView`
  temsilcileri offscreen; önizleme verisi profilin L2 önbelleğine tohumlanır, `TELSIZ_LINKPREVIEW_OFFLINE=1` ağı tamamen kapatır.
  Denetimler: temsilciler üst üste binmez, kart temsilci dışına taşmaz (doğal boy ölçülür), açılış/“git”/akış/oda değişimi sonrası
  sona uzaklık ≤ 2 px ve düğme gizli, geçmiş kipinde düğme görünür ve çapa ±2 px, QML uyarısı yok.
  Negatif kontrol yapıldı: eski `height: item ? item.height : 0` geri konunca test "kart temsilci dışına taşıyor" ile başarısız oldu.
- Ölçüm: `python scripts/bench-embed.py --exe <Sona.exe> [--seed-cache] [--runs 3]` (1000 mesaj, her 4. mesajda bağlantı;
  başlatılan istek = günlükteki `linkpreview-offline` satırları). Sonuçlar `PERFORMANCE_BASELINE.md` "İterasyon 15.2.1".
- Ortam değişkenleri: `TELSIZ_LINKPREVIEW_OFFLINE` (tüm önizleme HTTP isteklerini reddeder, yalnız ana makine adını günlüğe yazar);
  `TELSIZ_PROFILE_DIR` artık önizleme önbelleğini de `<profil>/cache/linkpreviews` altına ayırır.
- `tools/ui_synth_server.py --links K`: her K. mesaj YouTube bağlantısı (kimlik `synth` + mesaj no).

### 11.3 İterasyon 15.2.2 (UI cilası, açılış, eklenti yönetimi)
- `python tests/chat_embed_regression.py --exe <Sona.exe> [--dms 12]`: 15.2.1 denetimlerine ek olarak kenar çubuğu DM bölümü
  (odalar üstte, DM altta, ≤ %40 yükseklik, kullanıcı paneliyle çakışma yok, kaydırılabilir), kart el imleci ve genişliği
  (≤ min(700, liste)), geniş pencerede yatay yerleşim, tekerlek (hızlı çentik hızlanır ≤ 2.6x, yavaş çentik sabit, dokunmatik
  yüzey 1:1), tekerlek sonrası "git", yinelenen "Admin Paneline Git" düğmesi yok.
- `python tests/startup_autologin.py --exe <Sona.exe>` (CTest `startup_autologin`, yalnız Windows: kayıtlı şifre DPAPI ile
  geçici profile yazılır): geçerli / yanlış şifre / kapalı sunucu / askıda sunucu + İptal / TLS hatası / otomatik giriş kapalı.
- `python scripts/bench-startup.py --exe <Sona.exe> --runs 4 --mode none|auto|saved|all`: açılış aşamaları, 50 ms üstü GUI
  kesintileri (`block` kayıtları), RSS, boşta CPU. `saved` kipi gerçek otomatik giriş yolunu kullanır.
  İt. 16.1: `--mode offline` (kayıtlı otomatik giriş, sunucu yok), `--render software|d3d11` (d3d11 gerçek pencere açar; yalnız
  kullanıcı onayıyla), erken (5–10. sn) / geç (son 5 sn) boşta CPU + fps + meşguliyet, `idle_stable`. Dev ağacında (`C:\telsiz-build`)
  koşarken `QT_PLUGIN_PATH=C:\Qt\6.8.3\msvc2022_64\plugins` gerekir (yoksa `offscreen` eklentisi bulunmaz, süreç işaretsiz takılır).
  `TELSIZ_UI_METRICS_BYFILE=1` ile `snapshot:<etiket>` adımı nesneleri oluşturan QML dosyasına göre `by_file` sayımı da
  yazar (yalnız tanı: sayım tembel `QQmlContext` nesneleri oluşturur, sızıntı ölçümüyle birlikte kullanma).
- İt. 16.2: `python scripts/bench-threads.py --exe <Sona.exe> --mode login,connected,voice,muted --runs 3`: boşta süreç CPU'su
  ve iş parçacığı adına göre döküm (`telsiz-audio-dsp` ayrı). Null ses, offscreen, `ui_synth_server`; `psutil` gerekir.
  Çözünürlük ~%0.16 (Windows iş parçacığı zaman dilimi / 10 sn pencere).
- İt. 16.2: `test_audio_engine lifecycle` (CTest içinde): ses kanalı dışında DSP uyur, katılım/susturma/mikrofon testi/seviye
  göstergesi, 200 katıl/ayrıl, uyurken `stop()`, talep/başlat/durdur yarışı.
- İt. 16.2: `python tests/single_instance.py --exe <Sona.exe>` (CTest `single_instance`, yalnız Windows; TELSIZ_MULTI
  KULLANMAZ, her senaryo geçici `TELSIZ_PROFILE_DIR` ile izole — gerçek profile istek gitmez): ikinci başlatma (normal /
  küçültülmüş / gizli) pencereyi öne getirir, birincil kapanmaz; 5 ardışık + 3 eşzamanlı; çöken kopyanın kilidi; eşzamanlı çift
  başlatmada tek kopya; iki ayrı profil bağımsız. Birincil, `TELSIZ_UI_METRICS` dosyasına `{"type":"event","name":"activate",
  "before":görünürlük,"after":görünürlük}` yazar. `TELSIZ_UI_BENCH` adımları `minimize`/`hide`/`show` kullanılır.
- Yeni ölçüm adımları (`TELSIZ_UI_BENCH`): `geom:<objectName>:<etiket>` (nesnenin `geometryReport()`), `wheel:<adet>:<ms>:notch|pixel:<etiket>`,
  `app:<yöntem>`, `compcost:<Tür,...>`. Yeni işaret `main_ready`; erken kontrol noktaları `app/single/controller/services`.
- `tools/ui_synth_server.py --dms N`: bağlanınca N kişiden özel mesaj.
- Sunucu: `python3 tests/server_plugins.py <telsiz-server> <port> <dizin> --storage file|sqlite` (65 denetim; `scripts/test-server-linux.sh`
  Release + ASan/UBSan, file + sqlite).
- İt. 16.3 derleme seçenekleri: `TELSIZ_LTO` (varsayılan KAPALI; Sona/rnnoise/telsiz_audio_core/bench + ayrı olarak sunucu;
  testler ve ASan hedefleri hariç; ölçümle benimsenmedi), `TELSIZ_PDB` (varsayılan AÇIK, MSVC Release: `client\Sona.pdb`; exe kodu
  değişmez, pakete girmez — teslimde `symbols\` klasörüne ayrıca kopyalanır). PowerShell'de `-DTELSIZ_LTO=$x` biçimini tırnakla
  yazın (`"-DTELSIZ_LTO=$x"`); tırnaksız `-D...=$x` genişletilmez ve CMake `$x` dizgesini DOĞRU sayar.
- İt. 16.3 RNNoise SIMD: `test_audio_engine rnnsimd` (SSE2 ↔ SSE4.1/AVX2 çıktı farkı; SNR ≥ 60 dB, maks < 1e-3, VAD < 0.03).
  `TELSIZ_RNN_ARCH=0|1|2` RNNoise yolunu yalnız düşürür (karşılaştırma ölçümü için). Linux: `scripts/test-audio-linux.sh` aynı
  kaynakları `-msse4.1` / `-mavx2 -mfma` dosya bayraklarıyla derler.
- İt. 16.3 Windows Qt test tuzağı: build ağacından GUI testi/`Sona.exe` çalıştırırken `QT_PLUGIN_PATH=C:\Qt\6.8.3\msvc2022_64\plugins`
  verin (`client\platforms` yalnız `qwindows.dll` içerir; `offscreen` bulunamazsa Qt engelleyen hata kutusu açar ve test çıktısız asılır).
- İt. 16.3 sunum dönüştürme: `telsiz-server -c <conf> --convert-test <dosya> [--work <dizin>] [--vm-mb N] [--mem-mb N]` — gerçek
  dönüştürme yolunu geçici veri diziniyle çalıştırır (veriye dokunmaz), sürüm/yalıtım/sınır ve sonuç satırı basar. Üretim teşhisi:
  `sudo sona-sunum-tani [--file x.pptx]` (`server/optional/presentation/sunum-tani.sh`; yalnız `SONA_ENABLE_PRESENTATION=ON`). Testler: `bash scripts/test-presentation-linux.sh`
  (`SONA_PRES_ONLY`, `SONA_PRES_EXPECT`, `SONA_PRES_CONCURRENT=1`, `SONA_PRES_PING=1`, `CONVERT_MEM_MB=600`), `test_child_sandbox`
  (SIGABRT/134, RSS bütçesi, yetim süreç, `oom_score_adj`). Ağır fixture'lar: `tests/fixtures/pptx/make_pptx.py` (`heavy_images`,
  `heavy_xl`).

## 6.9 Taşınabilirlik ortam değişkenleri (it. 20.1)

Test/araç betikleri varsayılan olarak bu geliştirme ortamının yollarını kullanır; başka makinede değiştirin: `SONA_QT_BIN` (Qt bin dizini; varsayılan `C:\Qt\6.8.3\msvc2022_64\bin`), `SONA_EXE` (istemci exe; varsayılan `C:/telsiz-build/client/Sona.exe`), `SONA_WSL_SERVER` (WSL sunucu ikilisi; varsayılan `$HOME/.cache/sona-it17/build-release/telsiz-server`), `SONA_SSH_HOST` (`scripts/etkinlik-yukle.ps1` sunucusu; varsayılan **yok**, `-Sunucu` zorunlu). `build-windows.ps1` parametreleri: `-QtDir`, `-VcpkgRoot`, `-BuildDir`. vcpkg sürümleri `vcpkg.json` `builtin-baseline` ile sabittir; paketleme `licenses/REQUIRED.txt` dosyalarını denetler ve çözülmemiş madde varsa pakete `NOT-FOR-PUBLIC-DISTRIBUTION.txt` koyar. Ubuntu 22.04 / GCC 11 / OpenSSL 3.0 derlemesi hâlâ **doğrulanmadı**.

## 12. Yerelleştirme (iterasyon 21)

```powershell
.\scripts\i18n-update.ps1 -BuildDir <derleme>   # lupdate + denetim
```

CTest (Windows): `i18n_catalog_check`, `i18n_language` (ilk açılış, eski profil, kalıcılık). Test/geliştirme değişkeni
`TELSIZ_SYSTEM_LANG=tr-TR|en-US` sistem dilini taklit eder; `TELSIZ_LANG_SWITCH="ms:kod"` yalnız hata enjeksiyonlu
derlemede çalışırken dil değiştirir. Qt `LinguistTools` bileşeni gerekir.

## 13. Otomatik güncelleme (iterasyon 18)

| Seçenek | Anlamı |
|---|---|
| `SONA_UPDATE_REPO`, `SONA_UPDATE_PUBKEYS` | güncelleme kaynağı ve güvenilir açık anahtarlar; biri boşsa internet güncellemesi kapalı. Depo varsayılanı `cmake/repository.json`; yayın akışı: `DEVELOPMENT_AND_RELEASE_WORKFLOW.md` |
| `TELSIZ_UPDATE_TEST_KEYS=ON` | **yalnız test**: derleme klasöründe anahtar üretir, loopback kaynak ve test kancaları açılır (python `cryptography`) |
| `SONA_VERSION`, `SONA_RELEASE_SEQUENCE` | sürümün tek kaynağı (kök `CMakeLists.txt`) |

`build-windows.ps1` `-UpdateRepo`, `-UpdatePubKeys` alır ve pakete `SonaUpdater.exe` + `sona-files.json` koyar.
Testler: `test_update_core` (her derleme), `update_updater` (yalnız test anahtarlı derleme; yoksa atlanır),
`update_client` (test anahtarlı: uçtan uca; üretim: yalnız "güven kökü yoksa istek yok"). Uçtan uca koşmak için
ayrı bir derleme klasörünü `-DTELSIZ_UPDATE_TEST_KEYS=ON` ile yapılandırıp `ctest -R update` çalıştırın.
Ekran görüntüsü: `SONA_SHOT_DIR=<klasör>` (offscreen pencere).
