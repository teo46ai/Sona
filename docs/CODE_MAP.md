# Kod Haritası

> Amaç: tam dosyayı okumadan doğru dosyaya gitmek. Satır numaraları **2.11.0'a aittir**; kod değişince kayar —
> sembol adından `Grep` ile yeniden bul. Dosya satır sayıları: `Grep`/`wc -l`.

## 1. "Nereye bakmalıyım?" tablosu

| Özellik / sorun | İlk bakılacak yer |
|---|---|
| Ekran paylaşımı kalite politikası (Kalite Öncelikli/Sabit/Dengeli), kalıcılık+kapasite kanıtı | `client/src/video/QualityController.h` (saf), `StreamSender.cpp` `adaptTick`, `tests/test_quality_controller.cpp` |
| Sunum (PPTX/ODP/PDF) dönüştürme, ön doğrulama, yalıtım | `server/src/convert/PresentationCheck.h`, `ChildSandbox.h`, `Server.cpp` `runConversion`/`runProcess`/`convertSelfTest` (`--convert-test`, `main.cpp`); teşhis `server/optional/presentation/sunum-tani.sh`; CMake `SONA_ENABLE_PRESENTATION` (varsayılan OFF); testler `tests/test_presentation_check.cpp`, `test_child_sandbox.cpp`, `server_presentation.py` |
| Etkinlik allowlist (`activities_allow`) | `server/src/Server.h` `activityAllowed`, `Server.cpp` (katalog/başlat/manifest/dosya), `Config.h` |
| Sohbet bağlantı önizleme kartları | `client/src/app/linkpreview/` (`UrlPolicy`, `AddressPolicy`, `Adapters`, `SafeFetcher`, `PreviewService` — L1/L2 önbellek + öncelikli kuyruk, `LinkImageProvider` — `image://linkpreview`), `client/qml/LinkPreviewCard.qml`, `ChatView.qml` (`linksLoader`, `previewTimer` görünür satır istekleri); tehdit modeli `docs/THREAT_MODEL.md` §6 |
| Sohbet kaydırma (takip/geçmiş kipi, çapa, "En yeni mesajlara git") | `client/qml/ChatView.qml` (`follow`, `pinToEnd`, `captureAnchor`/`restoreAnchor`, `geometryReport`), `ChatModel::rowOfMessage`; test `tests/chat_embed_regression.py` |
| Performans izleme (CPU/RAM/GPU/ağ/ses/görüntü/UI, sağlık, panel, tanılama JSON) | `client/src/perf/` (`PerfSnapshot.h`, `PerfHealth`, `PerfCollector` Qt'siz; `UiMeter.h` kare/blok ölçümü (boşta ≠ donma); `PerfMonitor` Qt kabuğu; `SystemStats_win.cpp`), `client/qml/PerformanceDialog.qml`, `Sparkline.qml`; bağlantı `AppController::onSlowTick` |
| Bağlantı kurma, oturum, yeniden bağlanma | `client/src/app/AppController.cpp:247` (`connectToServer`), `:390` (`onDisconnected`), `:399` (`scheduleReconnect`), `client/src/net/ControlClient.cpp:159` |
| Kimlik doğrulama | `client/src/net/ControlClient.cpp` (`Challenge`/`AuthResult`), `server/src/Server.cpp:442` (`handleHello`), `:493` (`handleAuth`), `common/Sha256.h:109` |
| Sohbet gönderme/alma, geçmiş, okundu | `AppController.cpp:684` (`sendChat`), `:755` (`onChatMessage`), `:808` (`onChatHistory`), `:625` (`markSeen`); sunucu `Server.cpp:739` (`ChatSend`), `:776` (`RequestHistory`), `:815` (`MarkRead`), `Storage.h:120` |
| Özel mesaj | `AppController::openDm`, `onDmHistory`; `Server.cpp:798`, `server/src/Storage.h:176` (`dmFile`) |
| Odalar (oluştur/sil/düzenle) | `Server.cpp:1080` (`CreateChannel`), `:1101` (`UpdateChannel`), `:1140` (`DeleteChannel`); `ChannelModel` (`app/Models.h`), `qml/RoomEditDialog.qml` |
| Ses: mikrofon, cihaz, VAD/PTT | `client/src/audio/AudioEngine.cpp` (`start`, `openDevices`, `processLoop`; 16.2 DSP talep kapısı `setDspDemand`/`dspDemand_`: ses kanalı, mikrofon testi, `setLevelMeterDemand` ← `AppController::setLevelMeterActive` ← `SettingsDialog`), `AppController.cpp:966` (`applyAudioSettings`), `AudioEngine.h` (`Config`) |
| Ses: jitter/loss | `client/src/audio/JitterBuffer.cpp`, `AudioEngine.cpp` (`onVoicePacket`) |
| Gürültü engelleme | `client/src/audio/NoiseSuppressor.cpp`; CMake `TELSIZ_RNNOISE` |
| Ses filtreleri (HP/transient/gate) | `client/src/audio/VoiceFilters.cpp` |
| Yankı engelleme (AEC) | `AudioEngine.cpp` (`processEcho`, `refRing_`); SpeexDSP bağlama: `client/CMakeLists.txt:85` |
| Bildirim sesleri | `client/src/audio/SoundLibrary.cpp`, `SoundSynth.cpp`, `AppController::cue`/`soundForSlot`, `client/qml/SoundPicker.qml` |
| Ekran yakalama (kaynak listesi/önizleme) | `client/src/video/ScreenCapture.h` (`enumerateCaptureSources`, `captureThumbnail`), `CaptureWin.cpp`, `CaptureX11.cpp`, `AppController::captureSources` |
| Yayın başlat/durdur, kodlayıcı | `client/src/video/StreamSender.cpp` (`encoderOrder`, `openEncoder`), `AppController.cpp:1284` (`startStream`) |
| Yayın izleme, istatistik | `client/src/video/StreamReceiver.cpp`, `client/qml/StreamStage.qml`, `StreamTile.qml` |
| Kayıp kurtarma (FEC/NACK) | `client/src/video/Packetizer.h`, `StreamReceiver.cpp` (`tryRecover`, `sendNacks`), `server/src/Server.h` (`RtxCache`), `Server.cpp:1656` (`handleNack`) |
| Dosya yükle/indir | `client/src/net/FileTransferManager.cpp`, `client/qml/FileCard.qml`, `TransferList.qml`; sunucu `Server.cpp:1297` (`UploadBegin`), `:1429` (`DownloadBegin`), `:1205` (`enforceQuota`) |
| Profil/avatar/arka plan | `AppController::setProfilePreset`/`setProfileImageFile`, `client/src/app/ImageProviders.cpp`; sunucu `Server.cpp:884` |
| Etkinlik (istemci) | `client/src/app/ActivityManager.cpp` (`prepare`, `loadView`, `approve`, `onMessage`), `client/qml/ActivityPanel.qml`, `ActivityTile.qml` |
| `.sona` bağlantı dosyası | yazan `server/src/ConnectionExport.h`, `server/telsiz-admin.sh`; okuyan `client/src/app/ConnectionFile.cpp`, `AppController::openConnectionFile`; biçim `docs/en/connection-files.md` |
| Paylaşım vurgusu (kırmızı çerçeve, yalnız Windows) | `client/src/platform/ShareHighlight.{h,cpp}` |
| Sunucu kurulum sihirbazı | `server/install.sh`, `server/build-jobs.sh`; test `tests/install_setup.py` |
| Etkinlik kısıtlı ortamı / paket doğrulama | `client/src/app/ActivityHost.cpp`, `client/src/app/ActivityPackage.cpp`, `client/qml/ActivityRoot.qml`; SDK `sdk/`, `tools/activity_lint.py` |
| Etkinlik (sunucu) | `Server.cpp:1941` (`handleActivity`), `server/src/Activities.h`; paketler `server/activities/` |
| Sunum dönüştürme | `Server.cpp:2301` (`runProcess`), `:2329` (`runConversion`), `:2224` (`finalizeActivityUpload`) |
| Pencere (çerçevesiz, sürükleme, DPI) | `client/src/platform/WindowFrame.cpp`, `client/qml/TitleBar.qml`, `client/src/main.cpp:127` |
| Tepsi, otomatik başlatma, kısayol | `client/src/app/TrayController.cpp`, `client/src/platform/AppIdentity.cpp`, `client/src/main.cpp:52` |
| Tema/renkler | `client/qml/Theme.qml` (5 tema × 7 vurgu) |
| Ayarlar ekranı | `client/qml/SettingsDialog.qml` (1718 satır), `client/qml/SliderRow.qml`, `ToggleSwitch.qml`, `ComboRow.qml` |
| Global tuş / bas-konuş | `client/src/platform/Platform.cpp` (`isNativeKeyDown`), `AppController::eventFilter`, `setPttKey` |
| Grafik arka ucu, GPU seçimi | `client/src/main.cpp:60` |
| Kalıcı veri biçimi | `server/src/Storage.h` |
| Kaynak yönetimi (iterasyon 11) | `client/src/resource/ResourcePolicy.{h,cpp}` (saf karar), `AppController::runResource/applyResource/setResourceMode/setStageVisible/setWindowState`, `main.cpp` `syncWin` (pencere durumu), `MainView.qml` `stageVisible`, `StreamReceiver::setHiddenPaused`, panel `PerformanceDialog.qml` `perfResource` |
| Self-Healing Engine (iterasyon 10) | `client/src/healing/RecoveryPolicy.{h,cpp}` (saf politika), `AppController::runHealing/setHealingMode/healingStatus/applyFaultInjection`, algılayıcılar: `AudioEngine::deviceHealth`, `StreamSender::fatalRecoveries/grantFatalReopen`, `StreamReceiver::serial`; panel: `PerformanceDialog.qml` "Kendi kendini onarma" |
| Adaptive Engine (karar katmanı, iterasyon 9) | `client/src/adaptive/AdaptivePolicy.{h,cpp}` (saf politika), `AppController::runAdaptive/setAdaptiveMode/adaptiveStatus`, `StreamSender::setPolicyCeiling` + `adaptTick` (tek uygulayıcı), panel: `PerformanceDialog.qml` "Uyarlamalı motor" |

## 2. Dosyalar ve satır sayıları (yaklaşık)

### Kök
| Dosya | Satır | İçerik |
|---|---|---|
| `client/CMakeLists.txt` | 278 | Qt, FFmpeg, Opus, SpeexDSP, RNNoise, miniaudio; `TELSIZ_QML_FILES`; ses gömme |
| `server/CMakeLists.txt` | 31 | Yalnızca Asio |
| `CMakeLists.txt` | 25 | `telsiz_common` INTERFACE; sunucu `NOT WIN32` |
| `vcpkg.json` | — | FFmpeg (nvcodec/amf/qsv/x264/gpl), Opus, SpeexDSP |

### `common/`
| Dosya | Satır | Sembol |
|---|---|---|
| `Protocol.h` | 386 | `Msg` (1–39, 100–133, 200–213), `Udp` (1–8), `Writer`, `Reader`, `makeFrame`, `writeUdpHeader`, `parseUdpHeader`, `computeAuthProof`→`Sha256.h` |
| `Sha256.h` | 124 | `Sha256::update/finish`, `computeAuthProof`, `constantTimeEqual` |

### `client/src/app/`
| Dosya | Satır | Ana semboller |
|---|---|---|
| `AppController.cpp` | 2267 | Oturum (`connectToServer`, `onAuthenticated`, `onDisconnected`, `scheduleReconnect`), odalar, sohbet (`sendChat`, `onChatMessage`, `onChatHistory`), okundu (`markSeen`, `readersOf`), ses (`applyAudioSettings`, `toggleMute`, `joinVoice`), yayın (`captureSources`, `startStream`, `watchStream`, `ownStreamStats`), dosya (`sendWithAttachments`, `clipboardAttachments`), profil, ses kitaplığı, pencere/tepsi |
| `AppController.h` | 481 | QML API'si (Q_PROPERTY/INVOKABLE), durum alanları |
| `ActivityManager.cpp` | 1184 | Paket indirme, SHA-256 doğrulum, görünüm (`loadView`), `ActivityApi` sınırları, test kipi (`startLocal`), konsol |
| `ActivityManager.h` | 354 | `ActivityApi` (etkinlik API'si), `ActivityAppProxy`, `ActivityManager`; `kActivityApiVersion = 4` |
| `ActivityFiles.cpp` | 400 | Etkinlik dosya yükleme/indirme (ayrı TCP) |
| `Models.cpp` | 350 | `ChannelModel`, `ChatModel`, `StreamModel`, `KeyedListModel` (anahtarlı hedefli liste farkı; boştaki kullanıcılar) |
| `UiMetrics.cpp` | ~600 | Geliştirme ölçümü (`TELSIZ_UI_METRICS`, `TELSIZ_UI_BENCH`): kare/render/meşguliyet, sinyal hızı, nesne sayımı, senaryo adımları |
| `ChatFormat.cpp` | ~250 | `chatfmt::format`: sohbet metni → RichText HTML (kaçış, bağlantı, @etiket tam ad, satır içi kod, markdown alt kümesi, kod bloğu); `chatfmt::formatRich`: uzun metin / ``` blokları → segment listesi (kod birebir, en çok 40 segment, büyük düz metin tek blok); `test_ui_models`, `test_long_message` sınar |
| `CodeTools.cpp` | ~260 | `CodeHighlighter` (QSyntaxHighlighter; python, c/cpp, rust, js/ts, powershell, bash, json, yaml; yalnız renk, metne dokunmaz; 100 000 karakter üstü ve 2000 karakter üstü satır düz) + `codeTools.attach` (QML) |
| `MessageBody.qml`, `CodeBlock.qml` | ~60 / ~140 | Uzun/kod içeren mesaj gövdesi: metin + kod blokları; kod bloğu: dil etiketi, "Kodu kopyala" (ham kod, çit yok), daralt/genişlet (önizleme 20 satır), satır kaydırma, yatay kaydırma |
| `Settings.cpp` | 215 | `defaults()` (anahtar→değer), kayıtlı sunucular (`servers/list`), INI tür düzeltme |
| `ImageProviders.cpp` | 443 | Vektör ikon yolları, avatar/banner, dosya ikonu, parıltı |
| `SecureStore.cpp` | 96 | DPAPI / makine anahtarlı gizleme |
| `TrayController.cpp` | 139 | Tepsi menüsü |
| `SingleInstance.cpp` | 183 | Tek kopya: `QLockFile` ile birincil seçimi, ikinci başlatma `activate` → pencere öne (16.2); `takeOver` (eski "quit" devri) yalnız yükseltme/açık yeniden başlatma |
| `AppIdentity.cpp` | 178 | Başlat menüsü kısayolu, AUMID |

### `client/src/net/`
| Dosya | Satır | Ana semboller |
|---|---|---|
| `ControlClient.cpp` | 471 | `handleFrame` (sunucu→istemci mesajları), `connectToServer`, `send`, ping |
| `MediaTransport.cpp` | 263 | `open`, `recvLoop`, `sendHello`, `sendPing`, QoS |
| `FileTransferManager.cpp` | 1007 | `pumpUpload`, `startDownload`, `saveTo`, `ensurePreview`, `openOrFetch`, önbellek kaydı (`registry_`) |

### `client/src/audio/`
| Dosya | Satır | Ana semboller |
|---|---|---|
| `AudioEngine.cpp` | ~1100 | `start`, `startHeadless` (cihazsız test), `openDevices`, `recoverDevices`/`onDeviceStopped` (cihaz kaybı), `processLoop`, `processFrame10/20`, `processEcho`, `onCapture/onPlayback/onLoopback`, `mixRemote` (jitter boşaltma), `rebuildEncoder`, `playCue/playClip`, `metrics`/`resetMetrics`/`setStageTiming` |
| `JitterBuffer.cpp` | ~165 | `push`, `pop` (FEC/PLC), hedef gecikme, fazla gecikme boşaltma isteği (`drainRequested`/`drainDone`), sayaçlar |
| `VoiceFilters.cpp` | 350 | `HighPassFilter`, `TransientSuppressor`, `LevelGate` |
| `NoiseSuppressor.cpp` | — | RNNoise sarmalayıcı (x86 SIMD yolu: `client/third_party/rnnoise_compat/rnn_x86_select.c`, `TELSIZ_RNN_ARCH`) |
| `SoundLibrary.cpp` | 176 | `pcm`, `importFile`, ses listesi |
| `SoundSynth.cpp` | 345 | Yumuşak ses sentezi, ses temaları |
| `RingBuffer.h` | — | `SpscRing` |
| `ClockDrift.h` | ~550 | A-09 AEC saat sapması (DENEYSEL; `AudioEngine::Config::aecDriftComp` varsayılan kapalı): `RateEstimator` (geri çağrı zaman damgasından ağırlıklı regresyonla cihaz hızı + belirsizlik), `driftStep`, `FracResampler` (16 musluk Kaiser sinc, 256 faz), `EchoRefAligner::pull` (eski davranışla birebir yol + faz dönünce kesirli yeniden örnekleme, `refLag` gecikme ölçümü, tek seferlik artırım, servo, takılma sonrası atım; `AlignerParams` aday parametreleri, `outPos0` tanılaması) |
| `AudioMetrics.h` | — | `audiometrics::Histogram`/`Counter`: gerçek zamanlı güvenli tek yazıcılı sayaçlar (Performance Monitor tabanı) |

### `client/src/video/`
| Dosya | Satır | Ana semboller |
|---|---|---|
| `StreamSender.cpp` | 674 | `encoderOrder`, `applyEncoderOptions`, `openEncoder`, `setupGpuFrames` (GPU yolu: D3D11 `hw_frames_ctx`), `captureLoop` (GPU/CPU dalı), `encodeLoop` (IDR hız sınırı `kMinKeyIntervalUs`, ölçüm için `TELSIZ_MIN_IDR_MS`), `sendEncoded`, `pacerLoop` (4096 yuvalı `paceRing_`), `adaptTick` |
| `StreamReceiver.cpp` | 869 | `StructDecoder` (hw), `onPacket`, `tryRecover`, `sendNacks`/`nackIntervalUs`, `deliverFrame` (yaşa dayalı kuyruk sınırı), `decodeLoop`, `FramePool` + `AvFrameVideoBuffer` (kopyasız sunum, Qt ≥ 6.8), `feedbackSample` |
| `CaptureWin.cpp` | 1011 | DXGI Desktop Duplication (`acquireCompose`; staging Map doğrudan `RawFrame`, `unmapStaging`; GPU yolu `gpuDevice`/`captureGpu`/`gpuOutView`), `PrintWindow`, `enumerateCaptureSources`, `captureThumbnail`; `TELSIZ_CAPTURE_SYNTHETIC` altında sentetik GPU kaynağı (yalnızca `bench_video`) |
| `VideoMetrics.h` | 140 | `videometrics::SenderMetrics`/`ReceiverMetrics`: tek yazarlı kilitsiz görüntü hattı sayaçları (GPU yolu: `gpuSyncUs`, `gpuFrames`, `readbackBytes`, `uploadBytes`), `snap`/`since` aralık özetleri; `live()` canlı nesne sayaçları (V-12) |
| `CaptureX11.cpp` | 325 | MIT-SHM + XFixes |
| `Packetizer.h` | 57 | `packetizeFrame` (şablon, gönderici + testler) |
| `ScreenCapture.h` | 98 | `RawFrame`, `CaptureSource`, `ScreenCapturer`, `computeTargetSize` |

### `client/src/adaptive/` (iterasyon 9; plan: `docs/ADAPTIVE_ENGINE_PLAN.md`)
| Dosya | Satır | Ana semboller |
|---|---|---|
| `AdaptivePolicy.h/.cpp` | ~230 + ~330 | Qt'siz, saf, tahsissiz karar durum makinesi: `Input`/`fromSnapshot` (PerfSnapshot'tan yalnızca karar girdileri), `State::step` (oturum/mod yönetimi, Warmup, kanıt `classify` Good/Neutral/Bad/Unknown, `wantDown`/`wantUp` pencereleri, cooldown, restore ×2 freni, Active uygulama doğrulaması `pendingVerify_`), `Decision`/`DecisionRing<16>`, `Tuning` eşikleri. Medya motoruna dokunmaz; yalnızca geçici tavan (`ceilKbps/ceilFps`) önerir |

### `client/src/healing/` (iterasyon 10; plan: `docs/SELF_HEALING_ENGINE_PLAN.md`)
| Dosya | Satır | Ana semboller |
|---|---|---|
| `RecoveryPolicy.h/.cpp` | ~330 + ~560 | Qt'siz, saf, tahsissiz karar durum makinesi: `Input` (ses/ağ/gönderici/alıcı girdileri), `State::step` (H1 AudioUnusable, H2 AudioStall, H3 UdpDead, H4 EncoderFatal, H5 DecoderStuck; iz başına `Phase` Healthy→Suspected→Verifying→Cooldown→Blocked), devre kesici (iz başına 2 başarısızlık, 10 dk'da 3 eylem), `reportApplyFailed`, `EventRing<32>`, `Counters`, `Tuning`. Medya motoruna dokunmaz; yalnızca `Action` (`RequestAudioRecovery`, `ReconnectControl`, `ArmEncoderToken`, `Rewatch`) önerir |

### `client/src/runtime/` (iterasyon 12 / E1)
- `RuntimeCoordinator.{h,cpp}` — Qt'siz `runtime::Coordinator` (üç politika durumu, modlar, `healHold_`, uygulama durumu) + soyut `runtime::Host`. `AppController::RtHost` (AppController.cpp, ctor öncesi) uygular. `tick()` sırası healing → adaptive → resource.
- `tests/test_runtime_coordinator.cpp` — sahte Host ile Gölge/Aktif/nesil/`recoveryHold` testleri.

### `client/src/video/ReceiverSet.h` (iterasyon 12 / E2) ve `client/src/app/HistoryMerge.h` (E3-lite)
- `ReceiverSet<R>` — alıcıların tek sahibi; `withLocked/forEachLocked` (ağ), `insert/take/takeAll/getOwner/forEachOwner` (ana iş parçacığı). `tests/test_receiver_set.cpp`.
- `mergeHistory()` — sohbet/DM geçmiş birleştirme (`onChatHistory`/`onDmHistory` ortak). `tests/test_history_merge.cpp`.
- `scripts/qml-api-surface.py` + `tests/qml_api_surface.txt` — QML/C++ API yüzeyi tabanı.

### `client/src/platform/` ve kök
| Dosya | Satır | İçerik |
|---|---|---|
| `WindowFrame.cpp` | 391 | `WM_NCCALCSIZE`/`WM_NCHITTEST`, yerleşim kaydı |
| `Platform.cpp` | 200 | `initialize`, `beginMediaActivity`/`endMediaActivity` (etkin medyada `timeBeginPeriod(1)` + Windows 11 güç kısması kapatma, P-01), `isNativeKeyDown`, `adapterIndexForPoint`, `nowMs` |
| `main.cpp` | 224 | Başlangıç, grafik arka ucu, `TELSIZ_*` ortam değişkenleri, QML motoru |

### `client/qml/` (toplam ~9.3k satır)
| Dosya | Satır | Rol |
|---|---|---|
| `SettingsDialog.qml` | 1718 | Tüm ayarlar sayfaları |
| `ChatView.qml` | 868 | Sohbet listesi, mesaj eylemleri, ekler |
| `ChannelSidebar.qml` | 565 | Odalar + kişiler + çevrimiçi |
| `ConnectView.qml` | 401 | Bağlantı ekranı |
| `MainView.qml` | 359 | Ana düzen |
| `StreamTile.qml` | 357 | Yayın kutucuğu (ızgara/odak) |
| `FileCard.qml` | 379 | Dosya kartı, önizleme |
| `RoomEditDialog.qml` | 372 | Oda düzenleme |
| `SoundPicker.qml` | 352 | Ses seçici |
| `StreamSetupDialog.qml` | 342 | Yayın başlatma |
| `ActivityTile.qml` / `ActivityPanel.qml` | 326 / 326 | Etkinlik kataloğu ve sahne kutusu |
| `MemberCards.qml` | 279 | Kişi kartları |
| `ImageViewer.qml` | 291 | Tam ekran görüntüleyici |
| `StreamStage.qml` | 224 | Sahne (ızgara/odak/tam ekran) |
| `Main.qml` | 224 | `ApplicationWindow`, kök fonksiyonlar |
| `QuickSwitcher.qml` | 197 | Ctrl+K |
| `Theme.qml` | 157 | Singleton tema |
| `ProfileCard.qml` | ~150 | Profil kartı (Main'de tek örnek, `window.showProfile`) |
| `ConfirmDialog.qml` | ~80 | Ortak onay penceresi (`window.confirm(opts, fn)`) |
| `MentionPopup.qml` | ~90 | Sohbet girişinde @ otomatik tamamlama |
| `ChatSearch.qml` | ~110 | Ctrl+F yüklü mesajlarda arama (`app.searchLoaded`) |
| `DevicePopover.qml` | ~70 | Mikrofon/kulaklık sağ tık hızlı cihaz seçimi |
| `TitleBar.qml`, `Toast.qml`, `Avatar.qml`, `Banner.qml`, `Icon.qml`, `IconButton.qml`, `PrimaryButton.qml`, `TextInputField.qml`, `ToggleSwitch.qml`, `SliderRow.qml`, `ComboRow.qml`, `AppMenu.qml`, `AppMenuItem.qml`, `AttachmentTray.qml`, `ReadReceipts.qml`, `EmojiPicker.qml`, `UserRow.qml`, `UserPanel.qml`, `RoomIcon.qml`, `ThinScrollBar.qml`, `FadeEdges.qml`, `FileIcon.qml`, `TransferList.qml`, `ActivityImports.qml` | <200 | Bileşenler |

### `server/src/`
| Dosya | Satır | Ana semboller |
|---|---|---|
| `Server.cpp` | 2423 | `start`, `handleHello/Auth`, `handleReady` (:723), `handleFile` (:1285), `handleUdp` (:1692), `handleNack` (:1656), `housekeeping` (:1757), `handleActivity` (:1941), `finalizeActivityUpload` (:2224), `runConversion` (:2329), `actConverted`, `stopConversions` |
| `Server.h` | 311 | `Session` (TCP durum makinesi), `RtxCache`, `Server` üyeleri |
| `Storage.h` | 800 | **çift modlu fasad** (`storage=file|sqlite`): `init` (STORAGE_OWNER, `.sona.lock`), `close`, `maintenance`, `noteRead/dropReads`, `scanMaxMessageId`; `loadChannels`, `loadRecent`, `loadBefore`, `append`, `markDeleted`, `loadAccounts`, `loadReads`, `loadFiles`, `atomicWrite` |
| `StorageTypes.h` | 70 | `Account`, `Profile`, `StoredFile`, `ReadMap`, `cleanField`, `hexEncode/Decode` (iki arka uç ortak) |
| `Sqlite.h` | 150 | RAII `sq::Db`, `sq::Stmt`, `sq::Tx` (BEGIN IMMEDIATE; yıkıcıda ROLLBACK) |
| `SqliteStore.h` | 620 | `open` (pragma doğrulama, şema v1), `appendMessage`, `loadBefore` (keyset), `findEntry`, `dmPeers`, `saveAccount/Profile/File/Channel`, `saveReads`, `checkpoint`, `integrityOk`, `convCh/convDm` |
| `Migrate.h` | 560 | `migrate::run` (--migrate-sqlite), `digestDb`, `backup`, `restore`, `exportFiles` |
| `Activities.h` | 191 | `ActivityRegistry::scan`, `find`, `validId` |
| `Config.h` | 96 | `load` |
| `main.cpp` | 210 | CLI, `--reset`, `--release-user`, `--delete-user`, `--list-users`, `--migrate-sqlite`, `--verify-db`, `--backup`, `--restore`, `--export-files` |

## 3. Ayarlar anahtarları (`Settings.cpp:defaults()`)

| Önek | Anahtarlar |
|---|---|
| `audio/` | inputDevice, outputDevice, inputGain(%), outputVolume(%), noiseSuppression, noiseStrength(%), voiceMode(0/1/2), vadThreshold(dB), bitrate(kbps), fec, musicMode, pttKey, pttKeyName, pttReleaseMs, cues, echoCancel, lowLatency, highPass, transientSuppression(0/1/2), distanceGate, distanceGateDb |
| `stream/` | resolution(720/1080/1440/0), fps, bitrate(kbps), encoder(auto/nvenc/amf/qsv/mf/x264/openh264/videotoolbox), cursor, audio, gpuEncode (deneysel NVENC D3D11 yolu, varsayılan false) |
| `ui/` | lastChannel, chatWidth, sidebarWidth, streamLayout(0 ızgara/1 odak), closeToTray, trayHintShown, notifications, graphicsApi(auto/d3d11/d3d11-blit/d3d12/opengl/vulkan/software), startMenuShortcut, dnd, autostart, startHidden, theme, accent, density(0 rahat/1 kompakt), collapsed/dms, collapsed/online, geometry, placement, recentEmojis |
| `streamVolume/` | `streamVolume/<ad>` yayın başına ses (%), StreamTile yazar; revizyon dışı |
| `volumes/` | `volumes/<ad>` kişi ses seviyesi (%); revizyon dışı |
| `files/` | askLocation, saveDir, registry, local (dahili) |
| `sound/` | theme, volume, clipMessage, clipStream, clipJoin, messages, mentions |
| `perf/` | adaptiveMode (Adaptive Engine: 0 kapalı, **1 gölge (varsayılan)**, 2 aktif-deneysel). `TELSIZ_ADAPTIVE=off\|shadow\|active` geliştirici/acil geçersiz kılma (arayüzden değiştirilemez), `TELSIZ_ADAPTIVE_LOG=1` karar günlüğü |
| `perf/` | healingMode (Self-Healing Engine: 0 kapalı, **1 gölge (varsayılan)**, 2 aktif-deneysel). `TELSIZ_HEALING=off\|shadow\|active` geçersiz kılma, `TELSIZ_HEALING_LOG=1` günlük (`HEALING …`, 10 sn'de bir `HEALING_STATUS`), `TELSIZ_FAULT=udp_drop[:S],enc_err:N,dec_stall[:S],audio_stall[:S],audio_openfail:N` (yalnızca test hata enjeksiyonu) |
| `perf/` | resourceMode (Kaynak yönetimi: 0 kapalı, **1 gölge (varsayılan)**, 2 aktif). `TELSIZ_RESOURCE=off\|shadow\|active` geçersiz kılar |
| `stream/` (15.2) | qualityMode (0 Kalite Öncelikli varsayılan, 1 Sabit, 2 Dengeli) |
| `ui/` (21.1) | language (system \| 30 dil kodu), fontFamily, chatFont, fontScale(100), chatFontSize(14) |
| `ui/` (15.2) | linkPreviews (varsayılan açık), linkPreviewsGeneric (varsayılan **kapalı**) |
| `activities/` (15.2) | developer (varsayılan kapalı: "klasörden test et"), approved |
| `servers/` | `servers/list` (JSON) |
| dahili | `transfers/`, `files/registry`, `files/local`, `files/saveDir`, `volumes/`, `streamVolume/` — `Settings.cpp` `internalPrefixes` (QML `appSettings.get` bağlamalarını yeniden değerlendirmez) |

`activities/approved`: çalıştırma onayı verilen paketler (`sunucu|kimlik|içerik özeti`).
Etkinlik testleri: `tests/test_activity_package.cpp`, `tests/test_activity_host.cpp`, `tests/server_activity.py`.

## 3b. Güvenlik (iterasyon 15)
| Konu | Dosya |
|---|---|
| Sunucu TLS bağlamı, sertifika komutları, parmak izi | `server/src/Tls.{h,cpp}` |
| İstemci TLS, parmak izi denetimi, CA/pin kipi (`sona.trustMode`, `sona.trustProblem`) | `client/src/net/SecureSocket.{h,cpp}`; durum `ControlClient::trustProblem`, `AppController::trustSummary/clearSavedPinAndReconnect`, `Settings::clearServerPin` |
| İlk girişte ad sorma (`failCode=1`) | `Server::authFail`/`handleAuth`, `ControlClient::nameRequired`, `AppController::submitUsername`, `client/qml/NameDialog.qml` |
| Sertifika yeniden yükleme (SIGHUP + dosya damgası) | `Server::reloadTls/pollTlsFiles`, `server/src/main.cpp` |
| Güvenilir sertifika alma/yenileme/geri alma | `server/telsiz-cert.sh` (`sona-admin sertifika-al|durum|geri-al`) |
| UDP paket koruması, tekrar penceresi | `common/MediaCrypto.h`, `common/crypto/Aead{,Cng,OpenSsl}*` |
| Testler | `tests/server_tls.py`, `server_udp_crypto.py`, `server_capture.py`, `secure_socket_test.py`, `test_media_{crypto,transport}.cpp`, `sona_client.py` |

## 4. Test araçları
| Dosya | Ne test eder |
|---|---|
| `tests/test_audio_pipeline.cpp` | Opus → jitter/kayıp → JitterBuffer → çöz sürekliliği |
| `tests/test_audio_engine.cpp` | Cihazsız üretim `AudioEngine`: paketleme, VAD ön-tampon, 25 konuşmacı miks, RT ayırma=0, kilit fırtınası, klip, sağırlık, AEC ERLE, başlat/durdur, saat sapması, jitter sıçraması/boşaltma (+`drainclick` A-07 süreksizlik ölçümü), cihaz kurtarma (+A-12 seçili cihaza dönüş), A-09 (`ratest`, `fracres`, `aecsim`, `aeclong`, `aecfrac`, `aeccausal` nedensellik payı darbe doğrulaması) |
| `tests/aec_sim.h` | A-09 bileşen simülasyonu: sanal zaman, iki saat (kesirli/adım modeli), geri çağrı jitter'ı/takılma, üretim `EchoRefAligner` + gerçek SpeexDSP AEC |
| `tests/bench_audio.cpp` | Ses benchmark'ı (`all/stages/mix/churn/profile/quality/aec/aecsim/aecprof/aecdiag/wakeup/hw/hwaec/hwloss`); `audio_harness.h`/`audio_runner.h` ortak düzenek |
| `scripts/test-audio-linux.sh` | Linux ses paketi: ASan/UBSan/LSan + TSan + C malloc sayımı (`-Wl,--wrap`) |
| `tests/test_voice_filters.cpp` | HP, transient bastırma, level gate sayısal doğrulama |
| `tests/test_video_recovery.cpp` | Gerçek H.264 → FEC + NACK + sıralı teslim kurtarma (argv: kayıp, FEC K, tek yön ms, jitter, kopya, tohum, RTX önbellek yuvası) |
| `tests/test_adaptive_policy.cpp` | Adaptive Engine saf politika: sentetik zaman serileri, sahte monoton saat (kararlı, tek kötü örnek, ısınma, merdiven + restorasyon, salınım, restore ×2 freni, durağan ekran, 8.1/8.2 UI-bellek-GPU3D-ping regresyonları, GPU Stale/Unsupported, geçersiz MState, aynı `seq`, oturum nesli, modlar, kullanıcı sınırı, uygulama başarısızlığı, ses baskısı, halka, `step()` maliyeti) |
| `tests/test_recovery_policy.cpp` | Self-Healing saf politika: sahte monoton saat; uzun sağlıklı koşu (müdahale 0), geçici/sürekli hata, Gölge, A-08 etkin, kapalı motor, uyku boşluğu, UDP (başarı, Deferred, kendi yayını, kullanıcı kesmesi, aynı seq), kodlayıcı jetonu, çözücü (takılı, sessiz-sağlıklı, keyReq yok, alıcı kayboldu), bütçe, mod geçişleri, `step()` maliyeti |
| `tests/test_healing_audio.cpp` | Gerçek `AudioEngine` (null arka uç): H1 Aktif/Gölge, H2 (`stallCallbacksForTesting`), sessize alınmış ve seçili mikrofon yok → müdahale yok |
| `tests/test_healing_sender.cpp` | Gerçek `StreamSender` (sentetik kaynak, x264; Windows): jetonsuz hata yayını bitirir, jetonlu yerinde yeniden açar, jeton tek kullanımlık, `start()` sıfırlar |
| `tests/test_healing_video.cpp` | Gerçek `StreamSender` → `StreamReceiver` (yazılım çözücü; Windows): H5 takılı çözücü → yeniden izle → gerçek kare ilerlemesiyle başarı; veri yok/Gölge'de müdahale yok |
| `tests/healing_app_scenarios.py` | Uygulama düzeyi (CTest dışı): gerçek `Sona.exe` offscreen + `tools/mock_server.py` + `TELSIZ_FAULT`; sağlıklı, H1, H2, H3, Gölge, yanlış parola, sunucu yok |
| `tests/test_adaptive_sender.cpp` | Gerçek `StreamSender` (sentetik GPU kaynağı, x264; Windows): tavan kullanıcı hedefini aşmaz, ağ algoritması tavan içinde çalışır, FPS tavanı encoder yeniden açma yolunu kullanır, `start()/stop()` tavanı ve bekleyen değişiklikleri temizler |
| `tests/bench_video.cpp` | Görüntü hattı benchmark'ı (Windows, CTest dışı): `run` (sentetik/ekran kaynak, NVENC/x264…, N izleyici, `--keystorm`, `--join`, `--loss-at`, `--dump`; GPU yolu satırı, bit hızı pencereleri), `list`, `sleep [sn] [media]`, `churn` (canlı nesne, yığın, VRAM, D3D canlı nesne raporu); PDH GPU motorları/VRAM, CPU, sayfa hatası, `new`/kare |
| `tests/test_receiver_lifetime.cpp` | R1 kopyasız sunum kaynak ömrü (d3d11va + yazılım çözücü; `_asan` varyantı MSVC ASan) |
| `tools/video-quality.py` | `bench_video --dump` dökümleri: Y/U/V PSNR, Y SSIM, BT.709 renk çubuğu farkı |
| `scripts/bench-video.py` | `bench_video` 10 profil (720p30…4K60, statik/kaydırma/hareket, 4 izleyici) + özet tablo |
| `scripts/bench-recovery.py` | Kurtarma matrisi (`--seeds`, `--video-only`; gösterilmeyen kare ve geç RTX sütunları) |
| `tests/test_long_message.cpp` | `formatRich` (1000 satır python birebir, 5000 satır log, 2000 satır C++, bozuk/eksik çit, segment sınırı), `CodeHighlighter` (metin değişmez, süre sınırı), `Writer::lstr`/`Reader::lstr` |
| `tests/server_long_chat.py` | Sunucu: 13 metin türü, tam azami bayt / +1, UTF-8 bayt sayımı, bozuk UTF-8/çerçeve, DM, geçmiş + yeniden başlatma (dosya ve SQLite), silme, bayt hız sınırı, eski istemci kısaltma notu; `server_long_chat_compat.py`: eski sunucu |
| `tests/test_ui_models.cpp` | `KeyedListModel` sinyal doğruluğu/hedefli güncelleme, `ChatModel` ekleme/okuyan, `ChatFormat` (etiket, bağlantı, kaçış, markdown), kanal okunmamış/etiket sayacı |
| `tests/ui_regression.py` | Gerçek ikili offscreen: QML uyarısı, iki turlu QObject sızıntısı, gizle/göster, temiz çıkış (CTest) |
| `scripts/bench-ui.py` | UI benchmark senaryoları (başlangıç, boşta, sohbet 100/1k/10k, ölçek, pencereler, yeniden bağlanma, arka plan) |
| `scripts/ui-screens.py` | 14 UI durumunu piksel piksel karşılaştırır: iki ikili (`--a/--b`) ya da kayıtlı taban (`--save-baseline`/`--baseline`), `--scale` yüksek DPI |
| `tools/ui_synth_server.py` | Sentetik v4 sunucu (UI ölçümü/regresyonu için) |
| `tests/server_smoke.py` | Çalışan sunucuya 25+ adımlı protokol testi |
| `tools/mock_server.py` | Python protokol sunucusu, `--video` ile ffmpeg test yayını |

### İterasyon 13 araçları ve testleri (SQLite depolama)
`tools/storage_gen.py` (sentetik veri), `tools/storage_bench.cpp` + `scripts/bench-storage-linux.sh` (dosya vs SQLite süreç içi), `scripts/bench-storage-media-linux.sh` + `tools/sfu_bench.cpp --chat-rate/--hist-rate/--dm-rate/--room/--hist-max-id` (medya yükü altında),
`tests/server_storage.py` (karakterizasyon, `SONA_STORAGE=file|sqlite`), `tests/test_sqlite_store.cpp`, `tests/migration_test.py`. Sunucu yapılandırması: `storage = file|sqlite` (`Config.h`). Döngü gecikme sondası: `SONA_LOOP_PROBE=1` (`Server::loopProbeTick`).

## İterasyon 15.2 E–H eklemeleri
| Özellik | Dosya |
|---|---|
| Admin deposu, denetim, sınırlayıcı, atomik config yazımı | `server/src/Admin.h` |
| Admin komutları, yasaklar, genel bakış, ayarlar | `server/src/ServerAdmin.inl` (`Server.cpp` sonunda include) |
| `ClearDm`/`DmCleared`, `CreateChannel` renk/simge | `server/src/Server.cpp`, `common/Protocol.h` |
| Admin CLI (`--admin-*`) | `server/src/main.cpp`, `server/telsiz-admin.sh` |
| İstemci köprüsü | `client/src/app/AdminController.{h,cpp}` |
| Panel arayüzü | `client/qml/Admin*.qml` (`AdminPanel`, `AdminLoginDialog`, 11 sayfa) |
| DM bölümü / "Sohbeti sil" | `client/qml/ChannelSidebar.qml` |
| Oda oluşturma | `client/qml/RoomEditDialog.qml` (`creating`), `Main.qml createRoom()` |
| Test | `tests/server_admin.py` |

## Yerelleştirme (it. 21)

| Konu | Dosya |
|---|---|
| Dil seçimi, çalışırken değişim | `client/src/app/LanguageManager.{h,cpp}` |
| Kataloglar | `client/i18n/sona_en.ts`, `sona_tr.ts` (yalnız çoğul) |
| Qt'siz çekirdek için `QT_TRANSLATE_NOOP` | `client/src/app/TrNoop.h` |
| Denetim / güncelleme | `tools/check_translations.py`, `scripts/i18n-update.ps1` |
| Ayar | `ui/language` (`system` \| 30 dil kodu) |

## Otomatik güncelleme (it. 18)

| Konu | Dosya |
|---|---|
| Manifest, imza, politika, arşiv (Qt'siz) | `common/update/`, `cmake/SonaUpdate.cmake` |
| İstemci durumu, GitHub, açılış artıkları | `client/src/update/`, `qml/UpdatePanel.qml`, `UpdateDialog.qml` |
| Güncelleyici (journal, geri alma) | `updater/` |
| Yayın araçları, testler | `tools/update_release.py`, `scripts/prepare-release.ps1`, `tests/update/` |

Ayarlar: `update/enabled`, `update/autoDownload`, `update/channel`; durum (varsayılanlarda yok):
`update/state/{lastCheck,highestSeen,failedSequence}`.
