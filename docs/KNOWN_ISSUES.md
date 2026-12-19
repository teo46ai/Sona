# Bilinen Sorunlar, Teknik Borç ve Sınırlamalar

> Her madde **kaynak koddan doğrulanmıştır**. Doğrulanamayan iddialar "doğrulanmadı" diye işaretlenir.
> Düzeltme yaparken ilgili satırı güncelle veya sil.

## İterasyon 24.10 sınırları (paket kaybı)

- "Gece var, sabah yok" biçimindeki kaybın kök nedeni **bilinmiyor**. Sunucunun `uplink loss` satırı ve `KURULUM.md`'deki komutlarla
  kayıp anında ölçülmeli. Kalıcı ağır kayıpta bit hızı düşürme yalnız sentetik testle doğrulandı; gerçek ağda **doğrulanmadı**.
- Pacer tabanı (12 Mbps; ilk sürümde 6 Mbps) ve tek XOR paritesi (art arda 2+ kaybı onaramaz) değiştirilmedi; ölçüm bekliyor.

## İterasyon 24.6 sınırları

- Kurulum sihirbazı WSL'de denendi; gerçek VPS'te ve gerçek Let's Encrypt ile **doğrulanmadı**. Düşük bellekli derlemede takılmanın nedeni olarak swap darboğazı **varsayımdır**.
- Paylaşım vurgusu yalnız Windows'ta. Yakalamadan hariç tutma API çağrısının başarısı doğrulanır; çerçevenin gerçek video karelerinde görünmediği, çoklu monitör ve karışık DPI **doğrulanmadı** (elle kontrol: `docs/en/voice-and-screen-sharing.md`).
- `.sona` dosya ilişkilendirmesi yalnız Windows'ta; Linux'ta elle yapılır (denenmedi).
- Test, benchmark ve soak betiklerinin çıktı metinleri Türkçe kaldı.

## A. Doğrulanmış tutarsızlıklar (kolay düzeltme)

| # | Sorun | Konum | Etki |
|---|---|---|---|
| A1 | Linux çalıştırma komutu `./build/client/telsiz-desktop` — gerçek çıktı `sona-desktop` | `README.md:296` vs `client/CMakeLists.txt:274` | Kullanıcı yanlış komut çalıştırır |
| A2 | Duman testi docstring'i "protokol v2" — güncel protokol v4 | `tests/server_smoke.py:2` | Yanıltıcı başlık |
| A3 | Bozuk/boş arşiv: 29 bayt, gzip gövdesi 1024 bayt **sıfır** | `telsiz-server.tar.gz` (kök) | Kullanılmayan çöp dosya |
| A4 | Sürüm numarası 3 yerde farklı: CMake `1.0.0`, uygulama/sunucu/vcpkg `2.11.0` | `CMakeLists.txt:2`, `server/CMakeLists.txt:6`, `main.cpp:44`, `AppController.h:258`, `server/src/main.cpp:48` | Kafa karışıklığı |
| A5 | Qt alt sınırı tutarsız: CMake `6.4`, README `6.5+`, build betiği varsayılanı `6.8.3` | `client/CMakeLists.txt:8`, `README.md:265` | Hangi sürümün desteklendiği belirsiz |
| A6 | README "Bilinen sınırlamalar" bölümünde **"Yankı engelleme (AEC) yok"** yazıyor; AEC 2.0'dan itibaren SpeexDSP ile var (ve build betiği SpeexDSP derler) | `README.md` "Bilinen sınırlamalar" ~:403 | Eski bilgi |
| A7 | `main.cpp` içinde `#include <QQuickWindow>` iki kez | `client/src/main.cpp:7,8` | Zararsız, derleme uyarısı olabilir |
| A8 | README'nin "Mimari" diyagramı DSP zincirini eksik gösteriyor | README ~:327 yalnızca `AEC → kazanç → RNNoise → VAD`; kod: AEC → kazanç → HP → transient → RNNoise → seviye → kapı → VAD (`AudioEngine::processFrame10`) | Belge okuyan ara adımları görmez (kod doğru kaynak) |

## B. Bilinen sınırlamalar (tasarım gereği, kodda belgelenmiş)

> **Uzun mesaj / kod paylaşımı (2.14.1):** sınır 262 144 UTF-8 bayttır (satır sınırı yok); eski sunucu 4000 bayt, eski istemci kısaltılmış tek giriş görür (`docs/PROTOCOL.md` §4b). Sınırlamalar: (1) sözdizimi renkleri yaklaşıktır (hafif, düzenli ifadesiz tarayıcı; çok satırlı sözcüksel köşe durumları ve hedef dillerin tamamı değil); (2) kod bloğu ``` çitiyle tanınır, çitsiz 4000 karakterden uzun metin düz blok olarak gösterilir (renk yok); (3) gerçek fare tıklamasıyla "Kodu kopyala/genişlet" ve sağdan sola arayüz dillerinde kod bloğu yerleşimi otomatik testte **doğrulanmadı** (mantık birim testli, ekran görüntüsü soldan sağa için alındı); (4) `loadBefore(100)` en kötü durumda geçici ~25 MB metin tutar (geçmiş hız sınırıyla sınırlı); (5) ağ yoğun iken uzun mesaj "sunucu yoğun" hatasıyla reddedilebilir, metin kutuda korunur.

| # | Konu | Açıklama | Kaynak |
|---|---|---|---|
| B1 | **Uçtan uca şifreleme yok** | v5 taşıma şifrelemesidir (TLS 1.3 + AES-256-GCM); sunucu her şeyi görür. "Eski sunucu" seçeneği düz metindir. | `docs/SECURITY.md` |
| B2 | GPL lisansı | Windows paketi x264 içerir; dağıtılırsa kaynak kod paylaşılmalı | `vcpkg.json` |
| B3 | Wayland/PipeWire yok | Linux'ta yakalama yalnızca X11 (MIT-SHM); sistem sesi paylaşımı yalnızca Windows | `client/src/video/CaptureX11.cpp` |
| B4 | Pencere paylaşımı yavaş | Windows'ta `PrintWindow` (DXGI değil); ekran yakalaması GPU hızlı | `client/src/video/CaptureWin.cpp` |
| B5 | Sunum dönüştürme sunucu bağımlılığı | LibreOffice + poppler kurulu değilse Sunum etkinliği dosya dönüştüremez; `sona-admin etkinlikler` durumu yazar | `server/src/Server.cpp:2329` |
| B6 | Linux'ta `sona-desktop`, Windows'ta `Sona.exe` | Aynı ikili için farklı ad (`OUTPUT_NAME` koşullu) | `client/CMakeLists.txt:271` |
| B7 | Türkçe UI | Kullanıcıya görünen bütün metinler Türkçe ve `qsTr` içinde; başka dil yok | tüm `client/qml` |

## C. Teknik borç / iyileştirme fırsatları

| # | Konu | Neden risk / neden önemli |
|---|---|---|
| C1 | **`AppController` tanrı nesnesi** (~2 267 satır, ~130 QML API'si) | Sohbet, ses, video, dosya, etkinlik, pencere hepsi bir arada. Bölünmesi (ör. ChatController, VoiceController, StreamController) test edilebilirliği artırır; taşınması riskli. |
| C2 | **`Server.cpp` tek dosya** (~2 423 satır) | TCP, UDP, dosya, etkinlik, dönüştürme bir arada. Ayrı `.cpp` birimlerine ayırma (tek Asio döngüsü kuralı korunarak) önerilir. |
| C3 | ~~**Testler CMake'e bağlı değil**~~ **ÇÖZÜLDÜ** (CTest, iterasyon 4–5) | `enable_testing()`/`add_test()`/CTest yok; her test README'de elle `g++` komutu. CI de yok (`.github` bulunmaz). Testler yalnızca elle çalıştırılabilir. |
| C4 | `mock_server.py` protokol v2 seviyesinde | Etkinlik, okundu, oda meta, profil resmi mesajları yok → "sunucusuz test" bu özelliklerde sınırlı | `tools/mock_server.py:14` |
| C5 | `tests/server_smoke.py` "25 adım" docstring'i | Gerçek adım sayısı değişebilir; docstring elle tutuluyor (doğrulanmadı: güncel adım sayısı) |
| C6 | Düz dosya depolama, kripto yok | `Storage` ham metin (`history/*.log`, `accounts.tsv`); yedekleme/kilitleme tek iş parçacığı varsayımına dayanır. Yedekleme yok. |
| C7 | `SecureStore` Windows dışında zayıf | DPAPI yerine makine kimliğine dayalı XOR akışı — "güçlü şifreleme DEĞİLDİR" yorumu var | `client/src/app/SecureStore.h:4` |
| C8 | `sed`/shell tabanlı yönetim betikleri | `telsiz-admin.sh` şifre değiştirirken `sed` kaçışı; özel karakterlerde kırılabilir (doğrulanmadı: tüm özel karakter setleri) | `server/telsiz-admin.sh` |
| C9 | Sürüm numaraları elle dört yerde | `QApplication::setApplicationVersion` (`main.cpp:44`), `AppController::appVersion` (`AppController.h:258`), sunucu `--version` (`server/src/main.cpp:48`), `vcpkg.json` | Sürüm çıkışında biri unutulur |
| C10 | Dokümanlar elle tutuluyor | `README.md` sürüm geçmişi + `KURULUM.md` güncelleme adımları her sürümde elle güncelleniyor; otomatik doğrulama yok |
| C11 | ~~Git deposu değil~~ **ÇÖZÜLDÜ** (yerel git, uzak depo yok) | Proje kökünde `.git` yok → geçmiş/geri alma/diff yok; değişiklikler izlenemez |
| C12 | `RNNoise`/`miniaudio` derleme anında GitHub'dan indirilir | Ağ yoksa/kurumsal ortamda derleme başarısız; RNNoise SHA-256 sabitli ama miniaudio değil (tag sabit) |
| C13 | `ActivityManager` ve `ActivityFiles` ayrı TCP bağlantıları | Çok sayıda eşzamanlı etkinlik işlemi dosya bağlantısını tekilleştirir (doğrulanmadı: bağlantı sayısı üst sınırı) |
| C14 | **AEC saat sapmasına duyarlı** (A-09, çözülmedi) | Mikrofon ve hoparlör ayrı saatliyse (ör. USB mikrofon + dahili hoparlör) SpeexDSP AEC yankı bastırması düşer. Üretim (dengeleme kapalı) SENTETİK motor ERLE, 20 ms yankı: 0 ppm 49 dB, ±50 ~17, ±100 11–13, ±200 5–8 dB. Deneysel dengeleme `ClockDrift.h` (`Config::aecDriftComp`, varsayılan **kapalı**) 15–40 ms yankıda ±100/±200 ppm 33–42 dB verdi ama: (1) **kısa yankı yolunda (≤ ~10 ms) kapalıdan kötü** (1.8 vs 13.2 dB; referans gecikmesi ≥ ~480 örnek gerekir, nedensellik payı negatif); (2) 120 sn koşularında kararsız (aralıklı ikinci gecikme artırımı ERLE'yi geçici 1 dB'ye düşürüyor, 2/12 koşu); (3) fiziksel ölçümde (HyperX USB + Realtek, saat farkı ~3 ppm) açık 15.7 dB, kapalı 27.1 dB; büyük sapmalı gerçek cihaz, hızlı değişen sapma ve adım saat modeli ölçülmedi. Olası mimariler ve ölçümler: `docs/ENGINEERING_AUDIT.md` §2 A-09, `docs/PERFORMANCE_BASELINE.md` §7 |
| C15 | Seçili mikrofon yokken konuşulamaz (A-12, bilinçli) | Adla seçilmiş mikrofon bulunamazsa yakalama açılmaz, varsayılan mikrofona düşülmez (gizlilik): kullanıcı bildirim alır, ayarlardan başka mikrofon seçmesi ya da cihazı takması gerekir. Fiziksel çıkar/tak doğrulanmadı (`bench_audio hwloss` ile yapılabilir) |
| C16 | **Görüntü hattı GPU→CPU→GPU kopyaları** (V-11, mimari) — it. 6.1: gönderende NVENC için deneysel GPU yolu eklendi (`stream/gpuEncode`, **varsayılan kapalı**; 4K60 c2s p50 −1.5 ms, CPU −7 puan); alıcı tarafı açık (özel Qt API gerekir) | Gönderende staging okuması + NVENC'e yükleme, alıcıda D3D11VA → CPU aktarımı + Qt yüklemesi. 4K60'ta yakalama işleme ~1.15 ms, aktarım ~2.8 ms/kare, hat CPU ~%38 bir çekirdek (sentetik, `docs/PERFORMANCE_BASELINE.md` §8). Sıfır kopya D3D11 yolu (NVENC `hw_frames_ctx`, Qt RHI doku) büyük mimari değişiklik: GPU eşzamanlama doğrulaması ve AMF/QSV/x264 geri dönüşü gerekir; **kullanıcı onayı bekliyor** |
| C17 | ~~Yayın başlat/durdur döngüsünde bellek bandı (V-12)~~ **KAPANDI** (it. 6.1: 200 döngü canlı nesne 0, D3D canlı nesne 0; artış yığın commit'i) | `bench_video churn`: özel bellek ilk ~20 döngüde ~+75–100 MB artıp bantta kalıyor; tutamaç/GDI sabit. Sızıntı ile yığın/sürücü önbelleği ayırt edilmedi |
| C18 | AMF/QSV kodlayıcıları ölçülmedi | Test makinesinde etkin AMD/Intel kodlama donanımı yok (iGPU çıkışsız). NVENC ve x264 ölçüldü; AMF/QSV yolları yalnızca kod incelemesiyle |
| C19 | NVENC CBR gürültüde hedefi aşar (V-13) | Hedef, içeriğin kodlanabilir en düşük hızının altındayken (sıkıştırılamaz gürültü) 1080p 8 Mbps'te ×1.55, 4K 40 Mbps'te ×1.15; gerçek içerikte uzun vade hedefte. Değiştirilmedi |
| C20 | 4K yayında yeni izleyicinin IDR'si mevcut izleyicide gecikme sıçraması (V-14) | 2160p60 40 Mbps, 14 katılımda düşen 19–29 kare, s2p p99 ~295 ms; 1080p'de yok. Gelecek iş |
| C21 | Çok kullanıcılı sunucuda yoğun durum değişimi UI maliyeti (UI-08) | 1 000 kullanıcı + 20 sustur/sağırlaş değişimi/sn: %33 CPU, en uzun ana iş parçacığı bloğu 154 ms (offscreen). Oda ağacı ve oda üyeleri tek `usersChanged` ile tümden yeniden değerlendiriliyor; boştaki kullanıcılar hedefli (`KeyedListModel`). Gelecek iş: oda üyeleri için hedefli model |
| C22 | qmlcachegen AOT derleme oranı %41 | `app`/`appSettings`/`Theme` türsüz bağlam özellikleri olduğu için 3 472 işlevin 1 443'ü derleniyor; kalanlar yorumlanır. Türlü singleton/required property geçişi geniş QML değişikliği ister |
| C23 | UI ölçümleri yalnızca offscreen | It. 7 sayıları `QT_QPA_PLATFORM=offscreen` + yazılım render; gerçek pencere GPU kare süresi/VRAM ölçülmedi |

## D. Düzeltme önceliği önerisi
1. **A1–A6** (doküman/çöp dosya) — kaynak kod davranışını değiştirmez, hemen yapılabilir.
2. **C3** (CTest entegrasyonu) — testlerin her değişiklikte çalışması için en yüksek getiri; kaynak kod değişikliği
   minimum (`CMakeLists.txt` + `add_test` sarmalayıcı).
3. **C4** (mock sunucu güncellemesi) — sunucusuz geliştirme kalitesini artırır.
4. **C1/C2** (büyük dosyaları ayırma) — yalnızca işlevsel değişiklik yapılırken fırsatçı, tek başına büyük risk.
5. **B1** (uçtan uca şifreleme) — ayrı iterasyon; öneri `docs/SECURITY.md` §8.

## E. Bilinen yan etkiler (kullanım sırasında)
- Tek kopya (16.2'den beri): ikinci kez açılırsa yeni süreç çalışan kopyayı KAPATMAZ; pencereyi öne getirmesini ister
  (tepsiden gösterir, küçültmeden geri yükler) ve ~40 ms içinde çıkar (`SingleInstance::claimOrActivate`). Test için
  `TELSIZ_MULTI=1` ile atlanır; `TELSIZ_PROFILE_DIR` profilleri birbirinden bağımsızdır. Yükseltme anında bir kez: kilit
  kullanmayan eski sürüm (≤ 16.1) çalışıyorsa eski davranışla kapatılıp yerine geçilir. Windows ön plan kuralı pencereyi öne
  getirmeye izin vermezse görev çubuğu düğmesi yanıp söner (Qt/Windows varsayılanı). Gerçek masaüstünde **doğrulanmadı**.
- Pencere kapatılınca uygulama tepside yaşamaya devam eder (`setQuitOnLastWindowClosed(false)`); DLL güncellemesi için
  tepsiden **Çıkış** gerekir (build betiği bunu hatırlatır).
- `dist` klasöründen çalışan süreç DLL'leri kilitler; `build-windows.ps1` silmeden önce süreci kapatmayı dener.
- Windows 11'de süreç güç kısması (EcoQoS) ve 1 ms zamanlayıcı yalnızca **etkin medya** sürerken (ses kanalı, yayın,
  izleme) kapatılır/açılır (`platform::beginMediaActivity`, P-01): medya bitince sistem varsayılanına döner. Medya
  sürerken pencere küçültülmüş/örtülüyse pil tüketimi biraz artabilir (ölçülmedi).
- İletişim pencereleri (Ayarlar, oda düzenleme, görüntüleyici, hızlı geçiş, yayın kurulumu) ilk açılışta oluşturulur ve
  kapanınca bırakılır (it. 7): açılış ~30 ms daha uzun olabilir; kapatılan pencerenin kaydırma konumu gibi geçici
  durumu korunmaz (ayarlar `QSettings`'te, etkilenmez).
- Tema/açık-koyu geçişinde yeniden başlatma gerekmez, ama **grafik arka ucu** değişikliği yeniden başlatma ister
  (`main.cpp:60`).

## F. Performance Monitor (iterasyon 8)

- **Açık panel bütçesi karşılanmadı/gösterilemedi:** eşleştirilmiş offscreen ölçümde CPU farkı medyan +2,5 puan (ortalama
  +3,2; aralık +0,5…+6,4; bütçe +2) ve USS +10,6 MB (bütçe 10 MB). Gerçek GPU penceresinde ölçülmedi. Panel iç maliyetini
  (Canvas, 1 sn'de bir ~120 değerli QVariantMap) düşürmek ayrı bir iş olarak bırakıldı.
- **Kapalı panel CPU bütçesi (≤0,2 puan) dış ölçümle doğrulanamaz** (tur farkları -5…+1,4 puan gürültü); yalnızca öz ölçüm
  (≈86 µs/2 sn) ve mimari kısıt (yeni zamanlayıcı/iş parçacığı yok) dayanak.
- Ses/görüntü p99: `bench_audio perfcmp`, `bench_video --perfmon` ve aynı süreçte eşzamanlı ses+görüntü (7 tur) anlamlı regresyon
  göstermedi; < 1 histogram basamağındaki (~%12,5) farklar dışlanamaz. `rxM_` bekleme **maks.** medyanı monitörle 3,75 → 12–27 µs
  (p99 değişmedi, en çok 42 µs). Probe ayrı iş parçacığı (bench_audio) veya QTimer (bench_video); gerçek AppController/GUI
  yerleşimi ve QML özet maliyeti bu testlerde YOK.
- Açık panelde ayırma: video probe 1/tick (muhtemelen `StreamSender::stats()` dizgeleri), ses probe stres aralığında 12/471
  tick (kaynağı doğrulanmadı). Kapalı panelde 0.
- `test_receiver_lifetime_asan` bir tam `ctest` koşusunda bir kez düştü, sonra geçti; **neden belirlenmedi, ortam kaynaklı
  olduğu kesin değil** — açık risk.
- İterasyon 15 (2026-12-09): aynı test bir tam koşuda ve ardından yapılan tekil tekrarların yaklaşık yarısında düştü
  (`h264 (d3d11va)` yolunda `[window] bırakılan 0 kare` → "havuz tamponu tutulurken yeniden kullanılmadı"; ASan raporu
  yok). Testin kaynakları (`StreamReceiver.cpp`, `Platform.cpp`, test) `it14-base` ile aynı; taban ikilisiyle yan yana
  koşulmadı. Sıklık artışının nedeni belirlenmedi; **açık risk**.
- GPU/VRAM ölçümü (PDH + DXGI) yalnızca NVIDIA/Windows makinede denendi; AMD/Intel, çoklu GPU ve süreç GPU sayacı olmayan
  sürücüler **doğrulanmadı** (değer `Unsupported`/`Warmup` döner, 0 gösterilmez).
- Sağlık eşikleri başlangıç değerleridir (`PerfHealth.h` `Thresholds`); gerçek kullanımla ayarlanmalı.
- RTT değişimi ses jitter'ı, UDP ping kaybı medya kaybı DEĞİLDİR (panelde böyle etiketli).
- Sunucu tarafı istatistik istemciye taşınmıyor (protokol değişikliği gerekir). Rapordaki `transportEncrypted` bağlantı v5 ise `true` olur.
- Atomik sayaçlar relaxed okunur; aynı anda alınmış tutarlı kesit DEĞİLDİR.

### F.1 İterasyon 8.1 — gerçek kullanım düzeltmeleri (2026-12-06)

- **Düzeltildi — yanlış "Arayüz: Sorunlu":** Qt Quick yalnızca değişimde çizer; panelin 1 Hz güncellemesi dışında çizim yokken iki
  `frameSwapped` arası ≈1 sn olur. Eski kod bu aralığı donma sayıyordu (p95 ≈1048,6 ms → Sorunlu; gerçek takılma yoktu: render p95
  1,5 ms, ana iş parçacığı en uzun blok 2,8 ms). Şimdi (`UiMeter.h`, `PerfCollector.cpp`): >250 ms aralık "boşta bekleme boşluğu"
  sayacına gider; aktif kare aralığı yalnızca aktif akışta (≥5 aktif kare/sn) karara girer; render maliyeti ve ana iş parçacığı bloğu
  her zaman girer. **Aktif render TALEBİ ölçülemez** (Qt açığa vermez) — tahmin edilmez. Panel "Boşta" gösterir.
- **Düzeltildi — `signals: 2048`:** bit 11 = `SigMemoryGrowth` (arayüz değil). Tek seferlik büyük ayırma (4K yayın başlangıcı)
  sonrası bayrak kalıyordu; artık 120 sn eğimi >0,25 MB/sn **ve** son 40 sn eğimi >0,1 MB/sn gerekir.
- **Düzeltildi — `graphicsBackend` boş:** `QQuickWindow::sceneGraphBackend()` varsayılan RHI'de boştur; `rendererInterface()->graphicsApi()`
  kullanılır, sahne grafiği başlamadıysa `unknown`.
- **Düzeltildi — panel başlığı üst üste biniyordu:** başlık kendi satırında, düğmeler `Flow` içinde (sarar).
- **Düzeltildi (yalnızca test aracı):** `UiMetrics::closePopups` açılır pencere kapanırken silinen çocuk nesnelere ham işaretçiyle
  erişip çöküyordu (`QObject::inherits`, 0xC0000005); `QPointer` kullanılır.
- **4K yayın raporu (3840x2160, hedef 60 fps / gerçek 19,9; hedef 40 / gerçek 13,3 Mbps; NVENC; kodlama p99 4,6 ms; yakalama→gönderim
  p99 7,7 ms; düşen 0) — koda dayalı değerlendirme:** DXGI Desktop Duplication içerik değişmeyince kare üretmez
  (`CaptureWin.cpp` `AcquireNextFrame` zaman aşımı → `framesStatic`); gönderen durağan ekranda yalnızca ~500 ms'de bir son kareyi yeniden gönderir
  (`StreamSender.cpp` `framesResent`). Kodlama/gönderim süreleri 16,7 ms bütçenin çok altında ve düşme yok → düşük fps ve bitrate
  **boru hattı sınırı değil, içerik değişim hızıyla uyumlu**; ancak o oturumda `framesStatic` ölçülmediği için **kesin neden doğrulanmadı**
  (sonraki raporda static/resent sayaçları da okunmalı). Bellek: 4K BGRA kare ≈33 MB, NV12 ≈12,4 MB; private bytes (1184 MB) çalışma
  kümesinin (589 MB) iki katı — sürücü/NVENC/D3D ayırmaları dahil olabilir; **tek raporla sızıntı ya da hata sonucu çıkarılmaz**,
  `MemoryGrowth` bayrağı süregiden artışı ayrı izler. Video motoru yeniden tasarlanmadı.

### F.2 İterasyon 8.2 — arayüz sağlığı kalıcı düzeltme (2026-12-06)

- **Kök neden (kesin, kodla doğrulandı):** 8.1'de kare aralığı hâlâ karara giriyordu (250 ms boşluk + ≥5 kare/sn "aktif"). Gerçek rapor: ≈8,7–12 kare/sn,
  aralık ≈114,7 ms, render p95 0,575 ms, blok 2,7 ms → "aktif" sayıldı, p95 ≥66 ms → Sorunlu. Qt Quick isteğe bağlı çizer; düşük frekanslı
  çizim sağlıklıdır ve **render talebi ölçülemez**. Düzeltme: kare aralığı/FPS/uzun kare **yalnızca tanılama**; arayüz sağlığı yalnızca
  ana iş parçacığı meşguliyeti (blok ≥100 ms Yoğun, ≥250 ms Sorunlu) ve render işlem maliyeti p95 (≥33/66 ms) ile belirlenir. Eşik değişmedi.
- **~100–130 ms'lik çizimin kaynağı: ölçülmedi.** Kullanıcı makinesinde ölçüm yapılmadı. Kodda aday: `AppController::onTick` (50 ms) giriş seviyesi
  değiştikçe `inputLevelChanged` yayar, ancak yalnızca Ayarlar penceresi tüketir; diğer adaylar (animasyonlar, konuşma göstergeleri, panel)
  doğrulanmadı. Sağlık kararı bundan bağımsız olduğundan düzeltme gerektirmez.
- **Render süresi içeriği:** `beforeSynchronizing → frameSwapped` = senkron + çizim + present çağrısı; vsync/GPU beklemesi dahil olabilir, saf GPU işlem
  süresi DEĞİL (üst sınır). Eşikler vsync süresinin (≈16,7 ms) üzerinde.
- **`signals: 0` iken `health.ui: problem`:** tutarsızlık değil; sinyaller yalnızca `SigUiLongBlocks` (blok ≥100 ms) gibi sürdürülen koşullardır, sağlık ise
  ayrı bir pencere kuralıdır (eski kare aralığı kuralı yalnızca sağlığı etkiliyordu). Artık ikisi aynı ölçümlere dayanır.
- **Sağlık olayı gerekçesi:** arayüz Yoğun/Sorunlu olayları tetikleyen metrik, ölçülen değer, eşik, penceredeki geçerli/yükselmiş örnek sayısı ve süre ile
  kaydedilir (32'lik sabit halka; tanılama JSON `events`). Adaptive/Self-Healing yalnızca bu güvenilir ölçümlere (blok, render maliyeti) dayanmalıdır;
  kare aralığı/FPS müdahale girdisi OLMAMALI.

## G. Adaptive Engine (iterasyon 9, dal `adaptive-engine`)

- **Varsayılan: Gölge (yalnızca karar kaydı).** Aktif mod **deneysel**; gerçek kullanımda doğrulanmadı, varsayılan yapılmamalı. Mevcut ağ uyarlaması
  (`StreamSender::adaptTick`) her modda aynen çalışır ve bit hızı/FPS/FEC'in tek uygulayıcısı kalır; motor yalnızca geçici üst sınır (`setPolicyCeiling`) verir.
- **Ölçülebilir fayda sınırlı (bkz. `PERFORMANCE_BASELINE.md` §13):** Gerçek CPU darboğazında (4K60 x264, süreç 2 çekirdeğe sınırlı, aynı süreçte 8 konuşmacılı ses)
  aktif mod atılan kareyi %41 azaltır (≈2190 → ≈1265 / 75 sn) ve özel belleği ≈1110 → ≈664 MB'a indirir (30 fps'te daha az kare havuzu), CPU +/- gürültü (−1,2 puan, 3/3 çift
  hafif düşük). **Ses sürekliliği iyileşmedi** (çalma aşımı 235 / 258 / 219, underrun 24 üç modda aynı; yakalama/çalma p99 ≈25–31 ms), kodlanan fps (≈30,9),
  kodlama p99 ve yakalama→gönderim gecikmesi değişmedi: donanımın taşıyabileceği hız zaten kodlayıcıyla sınırlı ve bit hızı tavanı CPU darboğazını azaltmaz.
  **"Ses önceliği" hedefi bu iterasyonda kanıtlanmadı.** Bu yüzden Aktif mod varsayılan yapılmadı ve deneysel işaretli.
- **Etki gözlemi yalnızca uygulanabilirliği doğrular** (tavan geri okuması); kalitenin gerçekten iyileştiğini ölçmez. Shadow'da uygulanmayan sanal merdiven,
  kanıt sürdükçe L3'e kadar tırmanır (gerçek etki gözlenmediği için); bu yalnızca kayıttır.
- **Durağan ekranda restorasyon doğrulanamaz:** kodlama süresi örneği yoksa (`encodeP95` Valid değil) kanıt `Unknown` sayılır; sınırlı durumdaki motor, içerik yeniden
  hareketlenene kadar kalite yükseltmez ve panel "Ölçüm yetersiz" gösterir (müdahale yok, yanlış karar yok).
- **Tek yavaş izleyici:** `adaptTick` en kötü izleyiciye göre karar verir (mevcut davranış, değişmedi). İzleyici başına kalite sunucu protokolü ister → kapsam dışı.
- **Yeniden başlatma gerektiren müdahaleler:** çözünürlük değişimi, kodlayıcı değişimi (HW→SW), GPU yolu değişimi uygulanmadı. FPS tavanı mevcut encoder yeniden açma +
  IDR yolunu kullanır; uzun cooldown (30 sn) ile sınırlıdır. Kesinti kısa ama izleyicide tek IDR vardır.
- **`procCpuPct` birimi:** tek çekirdek eşdeğeri; çok iş parçacığında %100'ü aşar. Ses baskısı kuralındaki `85` eşiği (`Tuning::procCpuHigh`) bir başlangıç değeridir,
  gerçek donanımda ayarlanmamıştır. Ses baskısı sınıfı yalnızca sentetik girdiyle sınandı (gerçek ses aksaması üretilmedi).
- **Gerçek donanım doğrulanmadı:** gerçek DXGI ekran kaynağı, tam ekran oyun, TDR, çoklu GPU, AMD/Intel, gerçek ağ kaybı (netem yok), birden çok izleyici, uzun süreli
  (saatler) çalışma. Panel yerleşimi yalnızca offscreen `ui_regression` (QML uyarısı yok) ile sınandı; gerçek pencerede görsel doğrulama yapılmadı.
- **Düzeltilen eski hata (it. 9, `StreamSender::start`):** önceki yayından kalan uygulanmamış `pendingFps_/pendingBitrate_` yeni yayının ilk karesinde gereksiz encoder
  yeniden açmasına ve kodlayıcı fps'inin yakalama fps'inden ayrışmasına yol açabiliyordu; `start()` artık temizler (`test_adaptive_sender` regresyonu).
- Açık riskler değişmedi: `test_receiver_lifetime_asan` aralıklı başarısızlığı (bu iterasyonda tüm koşularda geçti, nedeni hâlâ belirlenmedi), paralel ses testi değişkenliği,
  medya/kontrol trafiğinde şifreleme ve TLS yok.

## H. Self-Healing Engine (iterasyon 10, dal `self-healing-engine`)

Varsayılan **Gölge**: yalnızca "yapılırdı" kaydı tutar. Aktif mod deneysel ve varsayılan yapılmadı. Plan: `docs/SELF_HEALING_ENGINE_PLAN.md`.

- **Doğrulanmadı (gerçek donanım/ortam):** fiziksel cihaz çıkarma/takma, WASAPI bildirimi, gerçek GPU sürücü sıfırlaması (TDR), gerçek ağ kaybı, gerçek mikrofonla H2. Test yalnızca null ses arka ucu,
  sentetik kaynak ve enjeksiyonla (`TELSIZ_FAULT`, test kancaları) yapıldı; kasıtlı donanım arızası oluşturulmadı.
- **H4 (kodlayıcı) uygulama düzeyinde sınanmadı:** `Sona.exe`'nin sentetik yakalaması yok; gerçek `StreamSender` ile `test_healing_sender` kapsar.
- **H5 (çözücü) uygulama düzeyinde sınanmadı:** `tools/mock_server.py --video` güncel istemcide kare tamamlamıyor (`framesComplete = 0`; sunucu aracı eski, istemci hatası kanıtlanmadı). Gerçek gönderici→alıcı hattı `test_healing_video` ile sınandı.
- **Ses algılama eşiği plandan farklı:** plan ≥2 ardışık örnek diyordu; uygulama 2 sn içinde 3 örnek ister (yanlış alarmı azaltır, tespiti ≈1 sn geciktirir).
- **H3 yayın varken müdahale etmez:** kendi yayını sürerken yeniden bağlanma yayını keseceği için yalnızca "kullanıcı müdahalesi gerekiyor" durumuna geçer (Blocked/UserAction).
- **Kısa uykudan sonra** (tick boşluğu >3 sn) şüphe ve doğrulama iptal edilir; gerçek bir arıza birkaç sn gecikmeyle algılanır (kasıtlı).
- **Kurtarma sırasında kısa kesinti kaçınılmaz:** H3 yeniden bağlanması ses odasından kısa süre düşer (mevcut yeniden bağlanma ve rejoin yolu), H5 yalnızca o yayını yeniden izler.
- `test_audio_engine` / `test_receiver_lifetime_asan` aralıklı başarısızlık riski değişmedi (neden belirlenmedi); bu iterasyonun tam koşusunda ikisi de geçti, ama risk kapanmadı.
- `TELSIZ_FAULT` yalnızca test içindir; üretimde ortam değişkeni verilmedikçe hiçbir etkisi yoktur (RT geri çağırmada tek relaxed atomik okuma).

## I. Kaynak yönetimi (iterasyon 11, dal `resource-management`)

- **Varsayılan Gölge:** `perf/resourceMode=1` hiçbir eylem uygulamaz; kazanç yalnız kullanıcı Aktif seçince (Performans → Kaynak yönetimi). Aktif'in gerçek kullanımda uzun süreli doğrulaması yapılmadı.
- **E3 faydası ölçülemedi** (boşta CPU farkı gürültü içinde); yalnız risksiz ve ucuz olduğu için kalır.
- **Örtülme (başka pencere altında) algılanmaz;** yalnız küçültme/tepsi ve sahne görünürlüğü. Odak dışı görünür pencere hiçbir şey yapmaz.
- **E2 gizliyken indirme ≤4/sn:** gösterilince son tutulan kare önce indirilir (ilk kare ≈5.5 ms, sentetik); yüzey havuzu tükenmesi görülmedi ama gerçek GPU/sürücü matrisinde doğrulanmadı. Yazılım çözmede aktarım yok, kazanç yalnız sunum.
- **Oyun modu / enerji profili YOK:** ölçüm kapısından geçmedi (PERFORMANCE_BASELINE §15); gerçek oyun veya batarya ömrü iddiası yapılmaz.
- `TELSIZ_FAULT_INJECTION` OFF paketlerde `TELSIZ_HIDE`/`TELSIZ_FAULT` hiçbir şey yapmaz; uygulama düzeyi senaryolar ON derleme ister (`C:\telsiz-build`).
- TSan çalıştırılmadı; `test_receiver_lifetime_asan` ve `test_audio_engine` aralıklı başarısızlık riski değişmedi (bu koşuda ikisi de geçti).


## J. İterasyon 12 (modüler mimari, dal `modular-architecture`)

- **Gerçek `StreamReceiver` TSan doğrulanmadı.** `test_receiver_set` sahte alıcıdır; ASan/UBSan/TSan başarısı gerçek decoder thread güvenliğinin kanıtı değildir. Gerçek alıcı: yalnız MSVC ASan (`test_receiver_lifetime_asan`) ve işlevsel testler.
- **`ReceiverSet` sahip iş parçacığı varsayımı:** `insert/take/takeAll` ve kilitsiz sahip okumaları yalnızca `AppController`'ın kurulduğu (GUI) iş parçacığından çağrılmalı; ihlal reddedilir ve `violations()` sayar (hata ayıklamada assert). `watchedStreams()` vb. okumalar `size()` ile kilitlidir.
- **H4/H5 alıcı kurtarması için uygulama düzeyi senaryo yok** (`healing_app_scenarios.py` izlenen yayın içermiyor).
- **F2 ve F4 otomatik testsiz** (canlı oturum/özel alan gerekir).
- **`ConversationStore` yapılmadı:** sohbet/okundu/yazıyor durumu hâlâ `AppController` içinde (53 kullanım yeri modellerle iç içe). `AppController` ~2.8k satır.
- Güvenlik tabanı değişmedi: düz metin TCP/UDP, TLS yok, çevrimdışı parola tahmini mümkün, `TELSIZ_AUTOCONNECT`/`TELSIZ_AUTOUPLOAD` ortam değişkenleri, etkinlik QML'inde `parent` zinciriyle `app.activities` erişimi ve kısıtsız XHR/dosya URL'leri (ayrıntı `MODULAR_ARCHITECTURE_PLAN.md`).

## K. İterasyon 13 (SQLite depolama, dal `sqlite-storage`; deneysel, varsayılan kapalı)

- **Checkpoint durağı:** sqlite modunda bekleyen WAL ≥ 250 kare (≈ 1 MB) olunca saniyelik bakımda PASSIVE checkpoint ağ döngüsünde `fsync` yapar: tekil durak **≈ 2.5–4.3 ms** (4K60+25 izleyici + fırtına, 20 sn: 6 checkpoint, en uzun 3.1–4.3 ms; üç tekrar). Döngü p99.9 ≈ 1.4–1.5 ms, maks 3.8–4.5 ms; medya kaybı 0. **Tek seferlik 33 ms'lik bir döngü maksimumu** (p99.9 21 ms, ses maks 21 ms) tek bir koşuda görüldü, 3 tekrarda yeniden üretilemedi; nedeni **kanıtlanmadı** (WSL2 zamanlayıcı/ana makine gürültüsü şüpheli). Ölçüm WSL2; gerçek diskte farklı olabilir. Gerekirse tek checkpoint iş parçacığı (plan §6) ayrı iş.
- **WAL büyümesi sınırlı DEĞİL:** `journal_size_limit` (64 MB) yalnızca WAL sıfırlandıktan sonra dosyayı keser; açık bir okuyucu (uzun okuma, yedek) WAL'ın sıfırlanmasını engeller ve WAL yazma hızıyla büyür. Ölçüm (≈ 9 mesaj/sn, 15 sn açık okuyucu): +1.7–1.9 MB (≈ 13 KB/mesaj). Doğrusal **ekstrapolasyon** (ölçülmedi): okuyucu açık kaldıkça 256 MB'a ≈ 20 bin mesajda ulaşılır. Sunucu 256 MB üstünde `WAL>256MB uyarı` sayacını artırır (stats logu); otomatik müdahale yok. Sunucu içinde uzun okuma yoktur; risk dışarıdan açık bırakılan `sqlite3`/yedek bağlantılarıdır.
- **Güç kaybı:** WAL+`synchronous=NORMAL`; son checkpoint'ten sonraki commit'ler güç kaybında yok olabilir, veritabanı tutarlı kalır. Süreç çökmesinde (SIGKILL) kayıp yok (testli). Fiziksel güç kesintisi **test edilmedi**.
- **Geri dönüş sınırı:** `--export-files` ile alınan düz dosyalar yalnız o anı içerir; SQLite'a yazılan sonraki değişiklikler eski dosyalarda yoktur. Eski dosyaları yeniden açmak geri dönüş değildir.
- **Yazma yükseltmesi** ≈ 10 KB WAL/mesaj; veritabanı dosya boyutunun ≈ 1.32 katı. SQLite şifreleme yapmaz (düz dosyayla aynı gizlilik düzeyi).
- **`server_integrity.py` sqlite modunda çalışmaz** (düz dosya yollarına `/dev/full` symlink'i); karşılığı `test_sqlite_store.cpp` + `server_crash.py` (sqlite). Sunucu düzeyi ENOSPC enjeksiyonu sqlite için **yok**.
- **Oda silme geçmişi silmez** (mevcut davranış korundu): sqlite'ta `messages` satırları kalır.
- **Yedekleme zamanlaması yok:** `--backup` elle/cron ile çalıştırılır. Yedek ile bozulma arası kayıp açıktır. TLS/parola hashing/E2EE iterasyon 15.
- **`ChatEntry.channelId` diskten yüklenen kayıtlarda 0** (iki arka uçta aynı, kablo uyumu için korundu).
- Yeni yapılandırma anahtarı `storage`: **eski ikili bilinmeyen anahtarı reddeder** (C-08 sınıfı) — geri dönüşte satırı silin.
- G7 (F+ bellek içi ofset dizini): **analitik değerlendirme, benchmark yapılmadı**; F+ prototiplenmedi (gerekçe plan dosyasında).

### K.1 İterasyon 13.1 eklemeleri
- **`--backup`/`--restore` tam sunucu yedeği DEĞİLDİR:** yalnızca `sona.db` (dosya dizini metadata'sı dahil). `files/<id>.bin`, `profiles/*.img`, `uploads/`, `activity-data/` dışarıda; db yedeği ile bu dizinler farklı anlarda alınırsa metadata/içerik ayrışabilir. `--verify-db` ayrışmayı raporlar. Tam yedek için sunucu durdurulup veri dizini kopyalanır.
- **Güç kaybı:** WAL+NORMAL'da son checkpoint'ten sonraki commit'ler kaybolabilir (db tutarlı kalır); süreç çökmesinde kayıp yok (testli). Dosya arka ucu güç kaybında hem kayıp hem tutarsızlık riski taşır (fsync yok). Fiziksel güç kesintisi testi **yok**.
- **Yarım `--export-files` hedefi** `EXPORT_INCOMPLETE` taşır ve hiçbir arka uç onunla başlamaz; elle silinip yeniden alınmalıdır.
- Yalnız `lastSeen`/profil yazma hataları sessizce yeniden denenir (anlık görüntü güncellenmez); mesaj, DM, oda, yeni hesap hataları istemciye bildirilir ve belleği değiştirmez.
- Birim testinin elle derlediği `sqlite3.o`, sunucudaki `SQLITE_OMIT_DEPRECATED`/`SQLITE_OMIT_SHARED_CACHE` bayraklarını içermez.

## L. İterasyon 14 (Plugin SDK / etkinlik ortamı, dal `plugin-sdk`)

- Etkinlik ortamı **sandbox değil**: aynı süreç. Sonsuz döngü/bellek patlaması Sona'yı dondurur/çökertir.
- Etkinlik `grabToImage().saveToFile()` ile istediği yola PNG yazabiliyor (testte kanıtlı); `Canvas.save()` ve
  `TextInput.paste()` ile pano okuma engellenemiyor (test edilmedi).
- Paket imzası yok: sunucu yöneticisine güvenilir (it. 15 ile paket ağda TLS ile korunur).
- Yetenekler yalnız istemcide uygulanır; sunum yetkisi gibi roller sunucuda zorlanmaz.
- Gerçek pencerede etkinlik gömme doğrulanmadı: açılır pencere varken etkinlik gizlenir; `Popup` kullanmayan
  katmanlar altında kalabilir.
- `QtMultimedia`, `QtQml.XmlListModel`, `QtQml.StateMachine` kullanan üçüncü taraf paketler artık açılmaz.
- `test_receiver_lifetime_asan` bu iterasyonda bir tam koşuda yine düştü ("havuz tamponu tutulurken yeniden
  kullanılmadı"), tekrarında geçti; nedeni hâlâ belirlenmedi.
- `scripts/test-server-linux.sh` sonuç matrisi ilk hatadan sonraki başarısızlıkları GEÇTİ gösteriyordu (düzeltildi);
  eski iterasyon matrisleri bu açıdan yeniden okunmalı.

## İterasyon 15 sonrası açık riskler (yukarıdaki eski "TLS yok" notlarının yerine geçer)

- Güvenlik sınırları, doğrulanmayanlar ve sapmalar: `docs/SECURITY.md` §1, §7, §8.
- Aralıklı testler açık: `test_audio_engine` (`aecfrac`; tabanda da 5/6 başarısız), `test_resource_video`
  (`d1.xfers > d0.xfers`; güncel 7/8, taban 8/8), `test_receiver_lifetime_asan`.
- Anahtarsız bağlantı (CA sertifikası, ilk girişte ad): gerçek Let's Encrypt alan adı/IP alımı ve yenilemesi,
  IP sertifikası doğrulama türü/portu, certbot ≥ 5.4 gereksinimi ve gerçek 22.04 kurulumu **doğrulanmadı** (`docs/SECURITY.md` §11).
  IP sertifikası 160 saat geçerli: yenileme 6 günden uzun başarısız olursa sunucu herkese kapanır.
- Bağımsız güvenlik incelemesi yapılmadı.

## M. İterasyon 15.2 (dal `media-quality-experience`)
- **A:** gerçek ağda sahte geri bildirim tetikleyicisi, 30–40 Mbps gerçek iki makine testi, Kalite Öncelikli/Sabit gerçek doğrulaması, pacer tabanı 6→12 Mbps ve NACK sınırının gerçek VPS CPU/RTX/ses etkisi **doğrulanmadı** (`MEDIA_QUALITY_EXPERIENCE_PLAN.md` A-V1..A-V7). Sabit Kalite gerçek kapasitenin üstünde kare kaybı üretir (fiziksel sınır).
- **B:** üretimdeki PPTX hatasının kök nedeni **kanıtlanmadı**; yalıtım ayrıcalıksız (ayrı kullanıcı/ad alanı/cgroup yok); Landlock yoksa `auto` modu uyarıyla yalıtımsız çalışır; içerik önbelleği, sürükle-bırak, yükleme yüzdesi yok.
- **C:** güncellemeden sonra Anket/Bilgi Yarışması/XOX listeden kalkar (eski davranış: `activities_allow = *`).
- **D:** gerçek platform yanıtları/bot korumaları doğrulanmadı; Sahibinden/Instagram/Amazon büyük olasılıkla yedek karta düşer; metaveri diske yazılmaz; "gizle" kalıcı değil; kart yüklenince yükseklik değişir (iskelet sabit, içerik değil).
- Linux sunucu paket testi (`scripts/test-server-linux.sh`, WSL Ubuntu): önceki "14/22 atfedilmemiş başarısızlık" **kök nedeni bulundu**: test venv'inde `cryptography` modülü yoktu (taban sürümde de aynı). Kurulunca E–H dahil son sürüm **56 geçti / 0 başarısız / 2 atlandı**, taban (`it15-base`) 52/0/2.

### M2. İterasyon 15.2 E–H kapsam kesintileri ve açıklar
- **F:** parola KDF'si scrypt (Argon2id OpenSSL 3.0'da yok). Moderatör rolü sınırlı komut kümesi; ince taneli rol düzenleme paneli yalnız mevcut rol/yetki mekanizmasını gösterir. Panel sayfaları metin tablo tabanlı; grafik yok.
- **F:** Panel yalnız ekran görüntüsü (offscreen, fontsuz) ile 3 sayfada görsel denendi; kalan sayfalar derlendi ve sunucu testlerinden geçti, gerçek masaüstünde gözden geçirilmedi.
- **F:** `panel.conf` gerçek systemd altında denenmedi (yalnız salt-okunur dizin testi). Aynı anahtar `panel.conf`'ta varsa `server.conf` elle düzenlemesini geçersiz kılar.
- **B:** üretim kerneli 5.15 = Landlock ABI 1; ABI 1'e kıstırılmış düzenekte dönüşüm çalıştı, gerçek 5.15'te denenmedi. Ubuntu 22.04'te `landlock` LSM listesinde değilse `require` dönüşümü reddeder, `auto` yalıtımsız çalışır.
- **Paket:** WSL'de derlenen sunucu ikilisi Ubuntu 22.04'te çalışmaz (GLIBC 2.38); kaynak + `install.sh` kullanılır. Sunucu kaynağı GCC 11.5 ile derlendi; Asio 1.18/OpenSSL 3.0.2 başlıklarıyla denenmedi.
- **Geri alma:** eski 2.12 ikilisinin yeni veriyle (`reads` "x:" anahtarları) çalışması denenmedi.
- **E–H:** `tools/mock_server.py` ve `tests/server_smoke.py` yeni mesajları kapsamıyor; kapsam `tests/server_admin.py`'de.
- **E–H** tek commit (`e48ac8c`): dosyalar iç içe olduğundan paket başına bölünemedi.

### M3. İterasyon 15.2.1 (sohbet motoru ve embed)
- Düzeltildi: kartların sonraki mesajların üstüne binmesi; "En yeni mesajlara git" sonrası sona inmeme / düğmenin geri gelmesi /
  ikinci tıklamada yukarı kayma; her temsilciden (önbellek tamponu dahil) önizleme isteği; metaverinin her açılışta yeniden indirilmesi.
  D maddesindeki "metaveri diske yazılmaz" ve "kart yüklenince yükseklik değişir" notlarının yerine geçer: metaveri L2 diske yazılır
  (DM ve no-store hariç); görsel yeri en-boy oranıyla ayrılır, ama oran bilinmeden önce (ilk yükleme) iskelet → kart boy değişimi kalır
  ve takip kipinde sona, geçmiş kipinde çapaya göre düzeltilir.
- Tekerlek girdisi `MouseArea.onWheel` ile işaretlenir (olay listeye geçer). Dokunmatik yüzey/kinetik kaydırma gerçek donanımda
  **doğrulanmadı**.
- Geçmiş kipinde çapa kaybolursa (mesaj silindi) ekranda en yakın mesaja geçilir; bu anda tek karelik kayma olabilir.
- `PreviewService` disk süpürmesi oturum başına bir kez (ilk yazımdan sonra) çalışır; çok uzun açık kalan oturumda 128 MB bir sonraki
  açılışta uygulanır (o oturumda bütçe aşılabilir, üst sınır ≈ oturumda yazılan küçük resimler).
- Ölçüm sınırı: önce/sonra ölçümü ağsız (`TELSIZ_LINKPREVIEW_OFFLINE`) yapıldı; eski sürümdeki ağ gecikmesi ve ana iş parçacığı
  ayrıştırma maliyeti bu düzenekte görünmez (yalnız istek sayısı farkı ölçülebildi).
- Sunucu adı/simgesi yalnız owner yönetici: 15.2.1 sunucusu kurulmadan kısıt etkin değildir.

## L. İterasyon 15.2.2 (UI cilası, hızlı açılış, eklenti yönetimi)
- Açılış ölçümleri offscreen + yazılım çizimiyle alındı: bu kipte sahne çizimi GUI iş parçacığında olduğu için oturum sonrası
  kalan ~130 ms'lik kesinti sohbet temsilcilerinin oluşturulması + ana görünümün ilk tam çizimini birlikte içerir. Gerçek GPU'lu
  (threaded render loop) pencerede çizim payı render iş parçacığına geçer; gerçek makinede kesinti süresi **doğrulanmadı**.
- QML motoru + `Main` yüklemesi (~120 ms, ilk kareden önce) değişmedi; otomatik girişte `MainView` artık ilk yüklemede kurulduğu
  için ilk kare ~20 ms gecikir (giriş ekranı hiç gösterilmez). Asenkron `Loader` denendi: Qt tamamlama evresini tek seferde
  yaptığından daha uzun (470–620 ms) kesinti verdi, geri alındı.
- Giriş ekranında boşta CPU ~%20 (offscreen yazılım çizimi): `ConnectView` arka plan parıltı animasyonu sürekli yeniden çizer;
  yalnız ekran görünürken çalışır (tasarım gereği, değiştirilmedi). Otomatik girişte bu ekran hiç oluşturulmaz.
- Windows'ta kapalı yerel porta bağlanma 2–9 sn sürer (işletim sistemi SYN yeniden denemesi); bu sürede ana arayüz + "Bağlanılıyor"
  şeridi ve İptal görünür, arayüz donmaz.
- Tekerlek hızlanması yalnız klasik çentikte (angleDelta ±120'nin katı, pixelDelta 0, değiştirici yok). Yüksek çözünürlüklü
  tekerlek ve dokunmatik yüzey Qt varsayılan yolunda kalır (hızlanma yok). Qt Flickable dokunmatik yüzey dizisinin ilk birkaç küçük
  adımını eşik olarak yutar (test: ilk 3 olay 0 px, sonra 1:1). Gerçek fare/dokunmatik yüzeyle **doğrulanmadı**.
- `chat_embed_regression` kaydırma evresinin `busy_max` değeri bu düzenekte çok gürültülü (taban `15ab214`: 219–994 ms; yeni:
  443–835 ms); eşik konmadı, regresyon ölçütü olarak kullanılmaz.
- Eklenti yükleme: biçim yalnız ZIP (stored/deflate). `.tar.gz` panelden yüklenemez (CLI `sona-admin etkinlik-kur` destekler).
  ZIP64, şifreli ve çok diskli arşivler reddedilir. Dosya adları yalnız yazdırılabilir ASCII olabilir.
- Eklenti güncellemesi için tek adımlı geri alma yok (ucuz değildi): başarısız kurulumda eski paket geri konur, başarılı kurulumdan
  sonra eski sürüm silinir. Çalışan oturumun paketi güncellenemez/kaldırılamaz (önce durdurulur).
- Varsayılan etkinlikler (`cizim`, `sunum`) panelden kaldırılamaz, yalnız kapatılabilir. Sunucu klasörüne elle konmuş eski paketler
  panelden açılamaz (yalnız `server.conf`).

## N. İterasyon 16.1 (dal `advanced-performance`; uygulama/arayüz/açılış performansı)
- Giriş ekranı parıltısı artık ~15 Hz adımlanır ve 20 sn girdi yoksa durur. Uyandıran girdiler: fare hareketi (pencere üstünde),
  odak öğesi değişimi, pencere etkinleşmesi. Odak değiştirmeden yalnız klavyeyle yazmak duran parıltıyı uyandırmaz (tasarım:
  hedef boşta sabit sahne). 15 Hz adım gerçek ekranda gözle görülür takılma üretiyor mu **doğrulanmadı** (offscreen ölçüm).
- Boşta CPU'nun kalan payı (~%2, null ses arka ucuyla) ses DSP iş parçacığı: yakalama açıkken sesli kanal dışında da AEC +
  RNNoise çalışıyor. 16.1'de değiştirilmedi; 16.2 P0. Fiziksel aygıtla boşta değer ölçülmedi.
- Otomatik girişte ~125–150 ms GUI kesintisi (software-offscreen) sürüyor: kenar çubuğu kullanıcı satırları + sohbet temsilcileri +
  yerleşim/sahne eşitlemesi arasında dağınık; tek başına anlamlı bir düzeltme bulunamadı (`ADVANCED_PERFORMANCE_PLAN.md` "16.1
  sonuçları"). Gerçek GPU penceresinde değer **doğrulanmadı**.
- Ölçüm sınırı: makine eşzamanlı kullanılırken `busy_max` 300–1000 ms aykırı değerler verir; 20 ms'den küçük farklar bu düzenekte
  ayırt edilemez. Gerçek mikrofon kullanımı yasak olduğu için ses aygıtı açılışının açılış yolundaki payı ölçülmedi.

## O. İterasyon 16.2 (dal `advanced-performance`; ses yaşam döngüsü, sıcak yol profili, tek kopya)
- Ses kanalı dışında yakalama DSP'si uyur, ama mikrofon cihazı AÇIK kalır (kullanıcı kararı B): Windows mikrofon gizlilik simgesi
  giriş ekranında da Sona'yı gösterir (önceki davranış). Kanal dışında cihazı kapatmak (A) gerçek WASAPI ile doğrulanmadan yapılmadı.
- Kanal içinde susturulmuş/sağırlaştırılmışken DSP bilinçli olarak çalışır (AEC sürekliliği, susturma açılınca ilk hece): ~%1.2–2 CPU.
- Ayarlar penceresi açıkken (seviye göstergesi) ve mikrofon testi sırasında kanal dışında da DSP çalışır. Ayarlar penceresinin
  açık/kapalı olması `onOpened/onClosed` ile izlenir; pencere hiç kapanmadan yok edilirse talep motor durana kadar kalır (zararsız).
- Ses kanalına katılımda (DSP uyanışı ile ilk geri çağrı arası) en çok ~10 ms ilk yakalama verisi atılabilir (bayat veri temizliği
  yarışı); `lifecycle` testinde ilk paket ilk 20 ms çerçevesinde gidiyor. Fiziksel aygıtla **doğrulanmadı**.
- Boşta CPU sayıları null ses arka ucuyla; gerçek WASAPI geri çağrılarının boşta maliyeti **ölçülmedi** (geri çağrılar sürer, halkaya
  yazılmaz).
- `test_audio_engine drain` aralıklı: 16.1 ikilisinde de 3 koşunun 1'inde "sıçrama sonrası fazla gecikme kaldı" (13–20 ms > 12 ms);
  yalnız çalma yolu, 16.2 değişikliğiyle ilgisiz. `aecfrac` aralıklılığı sürüyor. `test_audio_engine` tam koşusu tek başına > 10 dk.
- `test_receiver_lifetime_asan` 16.2 tam `ctest`inde ve 4 tekrarda düştü (d3d11va `[window]`: "bırakılan 0 kare", "havuz tamponu
  tutulurken yeniden kullanılmadı"); ikili 2026-12-09'dan beri değişmedi ve 16.1 `ctest`inde geçmişti → ortam bağımlı (§ önceki
  maddeler), neden hâlâ belirlenmedi. Yazılım çözücü yolu geçiyor.
- Tek kopya: Windows ön plan kuralı (ikinci süreç `AllowSetForegroundWindow` izni verir) gerçek masaüstünde **doğrulanmadı**
  (testler offscreen). Birincil yanıt vermezse (askıda) ikinci süreç ~4 sn deneyip uyarıyla çıkar (yeni kopya açmaz).
- Görüntü: sentetik hareketli içerikte gerçek bit hızı hedefin üstünde (1080p 8 Mbps → ~12.4 Mbps; 4K 40 → ~45.8 Mbps); 16.1 ile
  aynı, 16.2'de dokunulmadı (yalnız kayıt).

## P. İterasyon 16.3 (dal `advanced-performance`; SIMD, LTO/PGO, sunum dönüştürme)
- **H3 — mikrofon cihazı / gizlilik simgesi gerçek donanımda doğrulanmadı.** Kod değişmedi (16.2 kararı B: kanal dışında cihaz açık,
  DSP uyur). Gerçek Windows masaüstünde, kulaklık + mikrofonla yapılacak prosedür (izole profil: `TELSIZ_PROFILE_DIR`):
  1. Sona'yı aç, giriş ekranında bekle: görev çubuğundaki mikrofon simgesi Sona'yı gösterir (beklenen, B). Görev Yöneticisi'nde
     Sona CPU'su ~%0–0.3 (DSP uyuyor) olmalı.
  2. Bir ses kanalına katıl, hemen "bir-iki-üç" de: karşı tarafta ilk hece kesilmemeli (otomatik `lifecycle` testinde katılım → ilk paket
     < 20 ms; gerçek cihazda yalnız kulakla değerlendirilir, ayrı ölçüm noktası yok).
  3. Kanaldan ayrıl: CPU tekrar boşta düzeyine inmeli (≤ 5 sn); mikrofon simgesi kalır (B).
  4. Ayarlar → Ses: giriş/çıkış cihazını değiştir, seviye göstergesi yeni cihazdan gelmeli; kanala dönünce ses yeni cihazdan.
  5. Kanal içindeyken mikrofonu çıkar/tak (USB) ve Windows varsayılan cihazını değiştir: ses ≤ 3 sn içinde geri gelmeli, uygulama
     donmamalı.
  6. Uyku/uyanma (kanal içinde ve dışında): uyanınca ses kendiliğinden geri gelmeli; aksi hâlde günlükteki `AudioEngine` satırları
     ve `HealthMonitor` olayları kaydedilir.
  7. Sonuç `docs/HANDOFF.md` "gerçek donanım" tablosuna (tarih, cihaz, Windows sürümü, geçti/kaldı) yazılır.
- **Sunum dönüştürme (üretim 134 hatası):** kök neden LO 7.3 + 22.04 üzerinde **doğrulanmadı** (ortam yok). Önde gelen hipotez:
  soffice'e verilen RLIMIT_AS 4 GiB, görsel ağırlıklı sunumda LibreOffice'in sanal alanını tüketti → ayırma başarısız → abort
  (WSL LO 26.2'de AS düşürülerek 134 ve sessiz görsel kaybı yeniden üretildi). Düzeltme sonrası doğrulama: `sudo sona-sunum-tani`
  (sentetik dosyayı yeni ve eski sınırla dönüştürür). Eski sınırla da BAŞARILI çıkarsa kök neden başka yerdedir (çıktıdaki
  "çıktı sonu" satırı LO yığınının tamamını içerir) — hipotez yanlış sayılır.
- Landlock ABI 1 (çekirdek 5.15): yalnız dosya sistemi erişimini sınırlar; ağ kısıtı seccomp'tan (AF_INET/AF_INET6 soket engeli),
  sinyal/IPC/soyut UNIX soket kısıtı YOKTUR. LibreOffice aynı kullanıcı (telsiz) altında çalıştığı için sunucu sürecine sinyal
  gönderebilir (değişmedi, önceki durum).
- Bellek bütçesi tüm süreç ağacının RSS toplamıdır (~40 ms örnekleme): çok hızlı büyüyen bir tahsis örnekler arasında bütçeyi kısa
  süre aşabilir; çekirdek OOM'unda dönüştürücü `oom_score_adj=1000` ile önce seçilir. systemd `MemoryMax` hâlâ `infinity`
  (değiştirilmedi; yönetici isterse drop-in ile ekleyebilir).
- Panelde yalnız `convert_sandbox`/`convert_timeout` görünür; `convert_mem_mb`/`convert_vm_mb` yalnız `server.conf`'tan (yeni panel
  alanı yeni özellik sayıldığı için eklenmedi).
- `server_network` (Linux, release-sqlite) "yavaş istemci sonrası sunucu canlı" bir kez düştü (bekçi bağlantısı reset; sunucu yavaş
  istemciyi doğru kesti), tekrarda 3/3 geçti. Ağ koduna 16.3'te dokunulmadı; neden belirlenmedi (aralıklı).
- Kanal içi süreç CPU'su (null ses) 16.2 ile aynı ölçülür: RNNoise SIMD kazancı (~%0.3 çekirdek) bu ölçümün çözünürlüğü altında;
  kazanç `bench_audio stages` ile görülür.

## Q. İterasyon 17 (dal `reliability-engineering`; stres, hata enjeksiyonu, soak altyapısı)
Ayrıntı ve sayılar: `docs/RELIABILITY_ENGINEERING_PLAN.md` §11. Tüm ölçümler WSL2'de SENTETİK yüktür; VPS kapasitesi değildir.
- **Çözüldü — `server_network` aralıklı hatası (önceki §P maddesi):** kök neden test fikstürüydü (yavaş istemci kapanışının TLS
  üzerinden okunması → yük altında bekçinin sahte `ConnectionResetError`'u; çekirdekte bağlantı ESTABLISHED). Ham soketle düzeltildi;
  yük altında 12/12. Sunucu davranışı doğruydu. OpenSSL/CPython iç mekanizması ayrıca doğrulanmadı.
- **Çözüldü — okumayan istemciler sunucuyu yavaşlatıyordu (O4):** profil resmi yanıtı paylaşımlı çerçeve (RSS 685 → 132 MB, ses p99
  91 → 3 ms, 40 istemci altında).
- **Çözüldü — `sona-sunum-tani` hizmetle aynı anda ikinci soffice ağacı başlatıyordu (F6):** `<data_dir>/convert.lock` (`flock`).
  Tanı aracı hizmetin dönüştürmesi bitene kadar bekler ("sırası bekleniyor" satırı); çalışma süresi buna göre uzayabilir
  (`sona-sunum-tani` RuntimeMaxSec 900). Kilit açılamazsa (izin) kilitsiz devam + `UYARI` satırı.
- **AÇIK — F-320 karma profil:** 320 istemci (10'luk odalar, 3 konuşmacı, 1080p60 yayın, sohbet/geçmiş/DM) ses kaybı %1.20 / video %1.28
  (eşik %1). CPU %58, üreteç doygun değil, döngü maks 121 ms. Kök neden **bulunamadı**; iterasyon 19. B3-500'deki kayıp üreteç
  doygunluğuyla karışık (⚠), sunucu sınırı olarak yorumlanmamalı.
- **AÇIK — F3 toplam gönderim kuyruğu bütçesi yok:** oturum başına 16 MB sınırı var, toplam yok. Paylaşılan çerçevelerde (yayın, profil
  resmi) bellek tekrarlanmıyor; paylaşılmayan çerçevelerde (DM/geçmiş yanıtı) kuramsal üst sınır oturum sayısı × 16 MB. Büyüme **kanıtlanmadı**
  → bütçe eklenmedi.
- **İstemci tamamlama (§12 plan):** R3 uygulama düzeyinde yeniden bağlanma, R5 ses yaşam döngüsü, R6 alıcı/çözücü ömrü, 17.8 Windows istemci soak koşucusu ve
  kısa S5 sızıntı turu **yapıldı**, istemci ürün hatası **bulunmadı**. Aşağıdakiler hâlâ **doğrulanmadı / yapılmadı**:
  - **S4/V-14 (C20):** sonuçsuz (makine yüklüyken NVENC 2160p60'ta 28.8 fps); boşta makinede yeniden ölçülmeli.
  - **R2:** gerçek `Sona.exe`'nin bozuk ağdaki uygulama düzeyi davranışı (QualityController/AdaptivePolicy kararları, IDR fırtınası, kuyruk) ölçülmedi; burst kaybı yok.
  - **R4:** çok istemcili yeniden bağlanma fırtınası ve F7 titreşim ölçülmedi (tek istemci geri çekilmesi ölçüldü).
  - **S5 kapsamı:** DM aç/kapat, gömme, etkinlik başlat/bitir, dosya iptali, yönetici paneli döngüleri yok; yalnız ≈10 dk'lık kısa tur.
  - **S7 UI dayanıklılığı** bu turda koşulmadı. **Yönetici oturumunun** uygulama içinde yeniden bağlanması dinamik olarak doğrulanmadı; yeniden izleme
    (`rewatch_`) dışarıdan doğrulanmadı; dosya aktarımı yeniden bağlanmada devam etmiyor (politika), bütünlüğü ölçülmedi.
  - A-09 (gerçek mikrofon, seçili cihaz) ve AMD/Intel GPU: gerçek donanım gerekir. **Uzun soak (1 sa/24 sa/72 sa) koşulmadı**; sızıntı ve uzun süreli kararlılık hakkında
    kanıt yok. Windows istemci soak koşucusu medya alımını sürmez.
- Soak/stres sınırları: root yok → netem/cgroup/gerçek disk dolması yok (ağ bozulması üreteç tarafında; disk dolması yalnız mevcut
  `/dev/full` testleri). RSS eğimi ölçütü 20 dk'dan kısa pencerede yalnız bilgi. `server_crash_loop.py` güç kaybı kanıtı değildir.
- LibreOffice, `soffice.bin` dışarıdan SIGSEGV alınca kendini yeniden başlatıp çoğunlukla doğru sonuç üretir (WSL LO 26.2); SIGKILL'de
  "motor beklenmedik şekilde kapandı (sinyal 9)" hatası döner. Üretimdeki LO 7.3'te **ölçülmedi**.

## R. İterasyon 19 (nihai denetim)

Açık maddeler ve gerekçeleri: `docs/FINAL_SECURITY_AUDIT.md` §3, `docs/TECHNICAL_DEBT_REGISTER.md`. Öne çıkanlar: AUD-NET-004 (ölçülmedi), AUD-SANDBOX-002, AUD-SYSD-001, AUD-AUTH-002/004, F-320 kök nedeni bulunamadı, Linux parola saklama yalnız gizleme.

## S. İterasyon 21 (yerelleştirme)

Çalışırken dil değişimi ve çevrilmeyen metin sınırları: `docs/LOCALIZATION_GUIDE.md` §Sınırlar. Mevcut logo/simge dosyalarının kaynak ve lisans kaydı yoktur (`docs/BRAND_GUIDE.md`).

## S2. İterasyon 21.1 (30 dil, font, Unicode)

- 28 katalog yapay zekâ çevirisidir; ana dil incelemesi yok.
- Çalışırken dil değişince Han (Çince/Japonca/Korece) glif biçimi sırası yeniden başlatınca güncellenir.
- Offscreen (FreeType) görüntülerinde Tamil/Telugu/Gujarati kutu çizilir; Windows'un kendi motorunda doğru
  çizilir (it. 21.2, `FONT_ARCHITECTURE.md`). Fiziksel ekranda **doğrulanmadı**.
- İt. 21.2 kimlik politikasının açık noktaları: `UNICODE_SUPPORT.md` (eski adlar, sınırlı benzerlik eşlemesi;
  sunucu güncellenmeden etkin değil).
- `test_i18n_unicode` offscreen platformda çöküyor (segfault); yalnız yerel Windows platformunda koşulur.
- `test_audio_engine` `drain` alt testi tam CTest sırasında bir kez zamanlama eşiğini aştı; tek başına geçti.
- Paket `qoffscreen.dll` içermez: paketli `Sona.exe` offscreen ile çalıştırılırsa Qt hata penceresi açar.
- Başka sınırlar: `GLOBAL_LANGUAGE_SUPPORT.md` §Sınırlar.

## T. İterasyon 18 (otomatik güncelleme)

- Gerçek GitHub yayını, yönlendirme adresleri ve oran sınırı davranışı **doğrulanmadı** (yalnız yerel taklit, test anahtarı).
- Eski 2.13.0 kurulumları kendini güncelleyemez (`sona-files.json` ve `SonaUpdater.exe` yok): ilk paket elle kurulur.
- TUF uyumlu değil: tek imza, ayrı rol anahtarı ve uzaktan iptal yok.
- Süre sonu sistem saatine güvenir; 180 gün yeni yayın yoksa istemci "süresi dolmuş" der.
- `update/state/*` kullanıcı ini dosyasındadır; aynı kullanıcıyla çalışan saldırgan kapsam dışı (derleme sırasının altına düşüremez).
- Exe'ler Authenticode imzalı değil; SmartScreen/virüs tarayıcı davranışı doğrulanmadı.
- Gerçek elektrik kesintisi, `RunOnce` kurtarma girdisi ve güncelleyici ileti kutuları doğrulanmadı.
- ETag yalnız bellekte; her açılışta ilk denetim tam yanıt alır.
- Güncelleyicinin iletileri Qt Linguist dışında küçük sabit TR/EN tablosudur.
- Linux: yalnız ortak çekirdek derlendi/sınandı; Qt'li Linux istemcide güncelleme arayüzü derlenmedi.
- Etkin iş listesi (görüşme, yayın, aktarım…) için otomatik test yok.
- `release.yml` / CI yok; yayın yerelden elle yapılır.

## U. İterasyon 22 (GitHub hazırlığı; dal `github-readiness`)

- Güncelleme kodu incelemesi: `docs/UPDATER_SECURITY_REVIEW.md`. UPD-01 (eski CMake önbelleği) `prepare-release.ps1`
  denetimiyle kapatıldı (uçtan uca çalıştırılmadı); UPD-02…06 açık.
- Linux istemcisi Qt ≥ 6.7 ister; Ubuntu 22.04/24.04 sistem Qt paketleri yetmez (derleme denenmedi).

## V. İterasyon 24.1 (lisans ve kaynak hazırlığı)

- Windows ikili yayını engelli: `RELEASE_BLOCKERS.md`.
- `d3dcompiler_47.dll` pakete konmuyor (sistem kopyası); gerçek pencereli D3D11/D3D12 açılışı bu değişiklikten sonra
  **doğrulanmadı** (ekran kullanılmadı).
- Kullanılmayan Qt Quick denetim stilleri paketten çıkarıldı; yalnız offscreen kopyada denendi.
- `avcodec-63.dll` kullanılmayan patent kapsamlı kodekleri de içerir (yeniden derlenmedi).
- `REUSE.toml` `reuse lint` ile denetlenmedi; SBOM'lar resmî SPDX doğrulayıcıdan geçmedi.

