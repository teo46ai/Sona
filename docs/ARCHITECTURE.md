# Mimari

> Kapsam: sistem sınırları, modüller, iş parçacıkları, veri akışları. Dosya/satır düzeyi için `CODE_MAP.md`,
> mesaj düzeyi için `PROTOCOL.md`. Bilgiler `CLAUDE.md` oluşturulurken kaynak koddan doğrulandı (sürüm 2.11.0).

## 1. Sistem sınırları

İki bağımsız çalıştırılabilir, tek bir ortak protokol başlığı (`common/Protocol.h`, Qt bağımlılığı yok):

```
[Sona.exe / sona-desktop]  ──TCP 7777 (kontrol)──►  [telsiz-server]
                           ──TCP 7777 (dosya, ayrı bağlantı)──►
                           ──UDP 7777 (ses/görüntü)──►
```

Kök `CMakeLists.txt` sunucuyu **yalnızca `NOT WIN32`** durumunda derler (`CMakeLists.txt:23`). Sunucu Windows'ta
derlenmez; Windows istemcisi Linux'ta da derlenir.

## 2. Modüller ve sorumlulukları

### `common/` — ortak (Qt'siz)
| Dosya | Sorumluluk |
|---|---|
| `Protocol.h` | Sabitler, `Msg` (TCP) / `Udp` enum'ları, `Channel`/`User`/`ChatEntry`/`DmPeer`, `Writer`/`Reader`, `makeFrame`, UDP başlığı, seq karşılaştırma |
| `Sha256.h` | Bağımlılıksız SHA-256, `computeAuthProof`, `constantTimeEqual` |

### `client/src/`
| Katman | Bileşenler | Sorumluluk |
|---|---|---|
| Köprü | `app/AppController` | QML ↔ ağ/ses/video; ~130 `Q_INVOKABLE`/`Q_PROPERTY`; oturum durumu, odalar, DM, okundu, tepsi, pencere |
| | `app/Models` | `ChannelModel`, `ChatModel`, `StreamModel` (`QAbstractListModel`) |
| | `app/Settings`, `app/SecureStore` | QSettings (INI) + şifreli kayıtlı sunucular (Windows DPAPI) |
| | `app/ImageProviders` | `image://icon`, `profile`, `fileicon`, `capthumb`, `glow` |
| | `app/TrayController`, `app/SingleInstance` | Sistem tepsisi; tek kopya (ikinci başlatma pencereyi öne getirir) |
| Etkinlik | `app/ActivityManager`, `app/ActivityApi`, `app/ActivityFiles` | Paket indirme/doğrulama, sandbox'lı QML görünümü, dosya yükle/indir |
| Ağ | `net/ControlClient` | TCP kontrol, Challenge/Auth, ping/RTT, sunucu saati |
| | `net/MediaTransport` | UDP, kendi alım iş parçacığı, Hello (2 sn), QoS |
| | `net/FileTransferManager` | Ayrı TCP; devam ettirilebilir yükleme/indirme, önizleme önbelleği |
| Ses | `audio/AudioEngine` | Yakalama/çalma, DSP zinciri, Opus, miks |
| | `audio/JitterBuffer`, `NoiseSuppressor`, `VoiceFilters`, `RingBuffer.h` | Uyarlamalı jitter buffer, RNNoise, 3 filtre, SPSC |
| | `audio/SoundLibrary`, `SoundSynth` | Bildirim sesi kitaplığı/sentez |
| Görüntü | `video/ScreenCapture.h`, `CaptureWin.cpp`, `CaptureX11.cpp` | Kaynak listeleme + yakalama arka uçları |
| | `video/StreamSender`, `Packetizer.h` | Yakala → kodla → FEC'le → pace et |
| | `video/StreamReceiver` | Birleştir → FEC → NACK → sıralı teslim → çöz → `QVideoFrame` |
| Platform | `platform/Platform`, `WindowFrame`, `AppIdentity` | Öncelikler, global tuş, winsock/timer; yerel çerçevesiz pencere; AUMID/Başlat menüsü |
| UI | `qml/*.qml` (46 dosya, ~9.3k satır) | `Main.qml` (kök), `Theme.qml` (singleton), ekranlar/diyaloglar |

### `server/`
| Dosya | Sorumluluk |
|---|---|
| `src/Server.cpp/.h` | Tek Asio döngüsü; TCP oturumları, kimlik doğrulama, sohbet/DM, profiller, okundu, yayın abonelikleri, UDP SFU, NACK RTX, dosya bağlantısı, etkinlik oturumu, sunum dönüştürme |
| `src/Storage.h` | Düz dosya kalıcılığı (oda, geçmiş, DM, hesap, profil, dosya, okundu) |
| `src/Activities.h` | Etkinlik paketi tarayıcı (5 sn'de bir, SHA-256 sürüm) |
| `src/Config.h` | `anahtar = değer` yapılandırma dosyası |
| `src/main.cpp` | CLI argümanları, yönetim komutları (`--reset`, `--list-users`, ...) |
| `activities/` | Yerleşik tek paket (`cizim`) + `README.md`; isteğe bağlı sunum `server/optional/presentation/` (`SONA_ENABLE_PRESENTATION=ON`) |

## 3. İş parçacıkları (istemci)

```
Ana iş p. (Qt event loop)     UI, AppController, ControlClient, FileTransferManager, ActivityManager
  ├─ MediaTransport.alım      UDP recv döngüsü → handler → AudioEngine.onVoicePacket / StreamReceiver.onPacket
  ├─ AudioEngine.proc          mikrofondan gelen SPSC → AEC → HP → transient → RNNoise → VAD → Opus → sender
  │  (miniaudio callback)     yakalama/çalma geri çağrıları halkalara yazar/okur
  ├─ StreamSender.yakalama    kaynak → GPU NV12/ölçek → "son kare" posta kutusu
  ├─ StreamSender.kodlayıcı   H.264 → parçala + FEC → pace kuyruğu
  ├─ StreamSender.pacer       token bucket → UDP
  └─ StreamReceiver.çözme     (yayın başına) H.264 çöz → QVideoFrame
```
Sunucu **tek iş parçacıklıdır**: tüm durum tek `io_context` içinde, kilit yok. Tek istisna: sunum dönüştürme
(`convertThread_`, üye duruma dokunmaz; sonuç `asio::post(io_, …)` ile ana döngüye döner — `Server::actStartConvert`).

## 4. Ana veri akışları

### 4.1 Ses gönderme
`miniaudio 10 ms capture` → `SpscRing captureRing_` → `processLoop` (proc iş p.) → **AEC** (`processEcho`, hoparlör
referansı `refRing_`, SpeexDSP) → kazanç → 80 Hz HP → transient bastırma → RNNoise → seviye ölçümü → uzak ses kapısı
→ VAD/PTT → 10/20 ms Opus (FEC) → `sender_` → `MediaTransport.send` → UDP `Voice`.
Paket: `[u16 seq][u32 ts][u8 flags][opus…]`. Sıra `AudioEngine::processFrame10/20` içinde (kod doğru kaynaktır).

### 4.2 Ses alma
UDP `Voice` → `onVoicePacket` → kullanıcı başına `Remote` (jitter buffer) → çalma geri çağrısı `mixRemote` →
FEC/PLC çöz → miks → yumuşak limiter → `outputVolume`.

### 4.3 Görüntü gönderme
`enumerateCaptureSources` → `StreamSender::start` → yakalama (DXGI/PrintWindow/X11) → "en son kare" posta kutusu
(kodlayıcı geride kalırsa eski kare atılır) → kodlayıcı sırası: NVENC → AMF → QSV → MediaFoundation → x264 →
OpenH264 → `packetizeFrame` (≤1200 B, XOR FEC K) → pacer (token bucket ≈2.5× hedef) → UDP `Video`.
Uyarlama: izleyicilerden `StreamFeedbackFwd` (kayıp, ham kayıp, kuyruk gecikmesi) → `adaptTick` ~2 sn'de bir.

### 4.4 Görüntü alma
UDP `Video` → `StreamReceiver` birleştirme → FEC onarımı → eksik parçalar için `VideoNack` (sunucu `RtxCache`'ten
yeniden gönderir) → sıralı teslim → çözme iş parçacığı (donanım varsa D3D11VA/DXVA2/VAAPI/VideoToolbox/CUDA, yoksa
yazılım) → `QVideoFrame` → QML `VideoSink`.

### 4.5 Oturum
`connectToServer` → TCP `Hello` → `Challenge(nonce, serverName)` → `Auth(ad, proof, deviceId)` →
`AuthResult(userId, udpToken, udpPort)` → `ServerState(odalar, kullanıcılar)` → UDP `Hello(udpToken)` → `HelloAck`.
Yeniden bağlanma: üstel bekleme, ses odası ve izlenen yayınlara dönüş.

## 5. Durum sahipliği ve sınırlar

- **AppController** tek sahiptir: `users_`, `channels_`, `history_`, `dmHistory_`, `dmConvs_`; izlenen yayın alıcıları `receivers_` (`ReceiverSet<StreamReceiver>`, tek sahip `unique_ptr`).
  Ağ katmanları geri çağrı/sinyal ile bunu besler; ağ modülleri UI durumunu tutmaz. Adaptive/Self-Healing/Kaynak yönetimi durumu ve uygulaması `runtime::Coordinator`'dadır (`rt_`; `AppController::RtHost` adaptörü).
- **AudioEngine** kendi iç durumunu (`voices_`, `streams_`) `remoteMutex_` ile tutar; UI'dan yalnızca ayar/komut alır.
- **StreamSender/Receiver** ayrı nesneler; `receivers_` (`video/ReceiverSet.h`) kendi muteksini tutar: ağ iş parçacığı yalnız `withLocked/forEachLocked`, ana iş parçacığı tek yazıcıdır; alıcı yıkımı (decoder join) kilit dışında. Kurallar başlık yorumunda; ayrıntı `docs/MODULAR_ARCHITECTURE_PLAN.md`.
- **Etkinlik görünümü** ayrı `QQmlContext` içinde yaşar; `activity` (`ActivityApi`) ve `app` (`ActivityAppProxy`)
  dışında ana nesnelere erişemez.
- **Sunucu** tüm durumu üye alanlarında tutar (`Server.h`), doğrudan diske atomik yazan `Storage`'ı kullanır.

## 6. Bağımlılık haritası

| Katman | Bağımlılık |
|---|---|
| Qt 6.4+ | Core, Gui, Widgets, Svg, Quick, QuickControls2, Multimedia, Network |
| FFmpeg | avcodec, avutil, swscale (vcpkg manifest: nvcodec/amf/qsv yalnız windows&x64, x264, gpl) |
| Opus | ses kodeği |
| SpeexDSP | isteğe bağlı AEC (`TELSIZ_HAVE_SPEEXDSP`) |
| miniaudio 0.11.21 | `FetchContent` |
| RNNoise 0.2 | `FetchContent` (SHA-256 sabitli), `-DTELSIZ_RNNOISE=OFF` |
| Asio | sunucu (header-only, `libasio-dev`) |
| LibreOffice + poppler | sunucuda Sunum etkinliği (çalışma zamanı) |
| Windows | d3d11, dxgi, dwmapi, winmm, ws2_32, crypt32, qwave, shlwapi, uuid, propsys… |
| Linux istemci | X11, Xext, Xfixes, Xrandr |

## 7. Genişleme noktaları

| Ne eklemek istiyorsun | Dokunulacak yerler |
|---|---|
| Yeni TCP mesajı | `Protocol.h` (`Msg`) → `ControlClient` (gönder/al) → `Server::handleReady` → `AppController` → gerekirse `mock_server.py`, `server_smoke.py` |
| Yeni oda özelliği | `Protocol.h` (`Channel`, `UpdateChannel`), `Server::handleReady`, `Storage::saveChannels`, `ChannelModel`, `RoomEditDialog.qml` |
| Yeni ses filtresi | `audio/VoiceFilters.{h,cpp}` → `AudioEngine::processFrame*` → `AudioEngine::Config` → `Settings.cpp` (`audio/*`) → `SettingsDialog.qml` |
| Yeni QML ekranı | `client/qml/X.qml` → `client/CMakeLists.txt` (`TELSIZ_QML_FILES`) → `Main.qml` |
| Yeni etkinlik | Kod gerekmez: `docs/ACTIVITY_API.md` (paket sunucuya yüklenir) |
| Yeni bildirim sesi | `sounds/` klasörüne dosya (42 dosya derlemeye gömülü) |
