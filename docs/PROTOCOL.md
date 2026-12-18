# Protokol (v5)

> Tek doğruluk kaynağı: `common/Protocol.h` (Qt'siz). Değişiklik yaparken **istemci + sunucu + test araçları** aynı anda
> güncellenmelidir. Aşağıdakiler kaynaktan doğrulanmıştır; şüphede `Protocol.h` esas alınır.

## 0. v5: güvenli taşıma (aşağıdaki v4 tanımlarının üzerine)

- **TCP (kontrol ve dosya):** yalnız TLS 1.3, ALPN `sona/5`, 0-RTT ve oturum sürdürme yok. Şifresiz v4 istemciye tek
  `AuthResult(ok=0)` döner. İstemci sunucuyu parmak izi (sertifika SPKI SHA-256) ya da sistem güven deposuyla doğrular.
- `Hello.version = 5`. `AuthResult.udpToken = 0`.
- **MediaKeys (134, S→İ):** `AuthResult`'tan hemen sonra ve anahtar yenilemede.
  `u32 connId, u8 epoch, u8 suite(1=AES-256-GCM), c2sKey[32], c2sIv[12], s2cKey[32], s2cIv[12], fileToken[32]`.
- **FileHelloV5 (214):** `u32 userId, fileToken[32]`. Eski `FileHello` (200) kabul edilmez.
- **UDP:** `[0xA8][u8 epoch][u32 connId][u48 ctr] || AES-256-GCM(v4 iç paketi) || etiket[16]`; AAD = 12 baytlık başlık;
  nonce = iv XOR (00000000 || ctr big-endian). Ek yük 28 bayt, tel en çok 1228 bayt. Ayrıntı: `common/MediaCrypto.h`.
  İç `Hello` jeton taşımaz (u64 0). Tekrar penceresi 1024 paket. Sunucu adres değişimini yalnız doğrulanmış ve o ana
  dek en yeni pakette, saniyede en çok bir kez kabul eder.
- **Anahtar yenileme:** 12 saat (`rekey_seconds`) ya da 2^30 pakette sunucu `epoch+1` gönderir. İstemci hemen yeni
  anahtarla gönderir; sunucu ilk yeni paketi görünce kendi gönderimini geçirir; eski anahtar 5 sn daha kabul edilir.
- **Uyumluluk:** sunucu yalnız v5 kabul eder. İstemci v4'ü yalnız kullanıcının "Eski sunucu (şifresiz)" seçimiyle konuşur.
- Bu taşıma şifrelemesidir; uçtan uca şifreleme **değildir** (sunucu içeriği görür).

## 1. Uyumluluk kuralları
1. `proto::kProtocolVersion = 4`. `Hello` içindeki sürüm sunucunun sürümüyle **birebir** eşleşmezse oturum reddedilir
   (`Server.cpp:handleHello`).
2. Çerçeve biçimi değişmez: `[u32 len][u16 type][payload]`, `len = 2 + payload` (little-endian). Maks. `kMaxTcpFrame`
   = 4 MiB (el sıkışmada 1024 B).
3. Mevcut bir mesaja **alan eklemek yalnızca sonuna** yapılabilir; çıkarmak/sırayı değiştirmek eski istemcileri kırar.
   `Reader` kısa tamponda `ok() == false` olur, sunucu mesajı sessizce işlemez — bu yüzden yeni alanlar isteğe bağlı
   okunmalı (`if (r.remaining() >= n)`).
4. UDP: `[0xA7][type][2 B rsv][u32 userId][gövde]`, toplam ≤ **1200 B**. Sunucu `userId` alanına **güvenmez**,
   gönderen uç noktayı `udpMap_` ile eşler ve alanı kendisi yazar (`Server.cpp:handleUdp`).
5. Mesaj türü numaraları **hiç yeniden kullanılmaz.** Bir tür kaldırılsa numarası boş bırakılır.
6. Sıra numaraları 16/32-bit sarmalıdır → `proto::seqNewer`, `seq32Newer` kullan, `<` ile karşılaştırma yapma.

## 2. TCP kontrol kanalı

### 2.1 El sıkışma
```
İstemci → Hello(u16 protoVersion, str clientName)
Sunucu  → Challenge(bytes[32] nonce, str serverName)
İstemci → Auth(str username, bytes[32] proof, bytes[32] deviceId)   // v4: deviceId
Sunucu  → AuthResult(u8 ok, str reason, u32 userId, u64 udpToken, u16 udpPort)
Sunucu  → ServerState(...) + her oda için ChannelMeta + ServerInfo
```
- `proof = SHA256(nonce ‖ SHA256(utf8(şifre)))` — `proto::computeAuthProof`, sabit zamanlı karşılaştırma.
- **Cihaz kimliği (v4):** `deviceIdFor(ad)` = ad başına makineden türetilen 32 bayt; sunucu yalnızca SHA-256'sını
  saklar (`accounts.tsv`). Bir ad ilk bağlanan cihaza bağlanır; başka cihaz reddedilir → `--release-user <ad>`.
  Aynı cihazdan yeniden bağlanırsa eski oturum düşürülür; farklı cihazdan ad kullanımda ise reddedilir.
- Hatalı şifre: IP başına 5 dakikalık pencere, **5** hatalı denemeden sonra 60 sn engel (`kMaxFailures = 5`,
  `kBanTime = 60 sn`).
- İstemci el sıkışma/ping zaman aşımı: `kTimeoutMs = 15 000` (`ControlClient.cpp:23`). Sunucu el sıkışması 10 sn,
  boşta 45 sn (`kHandshakeTimeout`, `kIdleTimeout`).

### 2.2 İstemci → Sunucu (1–39)
| # | Mesaj | Yük |
|---|---|---|
| 1 | Hello | u16 ver, str clientName |
| 2 | Auth | str ad, bytes32 proof, bytes32 deviceId |
| 3 | JoinChannel | u32 channelId |
| 4 | LeaveChannel | — |
| 5 | ChatSend | u32 channelId, str text (≤ 4000 bayt, eski biçim) |
| 6 | SetState | u8 flags (Muted=1, Deafened=2, Streaming=4) |
| 7 | StreamStart | u16 w, u16 h, u8 fps, u8 hasAudio |
| 8 | StreamStop | — |
| 9 | StreamSubscribe | u32 streamerId |
| 10 | StreamUnsubscribe | u32 streamerId |
| 11 | KeyframeRequest | u32 streamerId |
| 12 | Ping | u64 clientTimeMs |
| 13 | RequestHistory | u32 ch, u64 beforeMessageId (0 = en yeni) |
| 14 | CreateChannel | str name |
| 15 | DeleteChannel | u32 ch |
| 16 | DmSend | str toName, str text |
| 17 | RequestDmHistory | str peerName, u64 beforeId |
| 18 | RequestDmList | — |
| 19 | SetProfile | u8 kind, str descriptor (`"" | "preset:N"`) |
| 20 | SetProfileImage | u8 kind, u32 len, bytes (≤1.5 MB JPEG/PNG) |
| 21 | RequestProfileImage | str ad, u8 kind |
| 22 | StreamFeedback | u32 streamerId, u16 loss‰, u32 rxKbps, u16 rawLoss‰, u16 queueDelayMs |
| 23 | StreamQuality | u32 kbps, u8 fps, u8 degraded |
| 24 | DeleteMessage | u32 ch (DM ise 0), str dmPeer, u64 messageId (yalnızca kendi) |
| 25 | Typing | u32 ch, str dmPeer |
| 26 | SetServerInfo | str name, u8 iconOp, str preset, bytes image — yalnız Admin Paneli oturumu açık **owner** yönetici (sunucu ≥ 15.2.1; aksi `Error`). Eski sunucular `allowChannelEdit` ile izin verir |
| 27 | UpdateChannel | u32 ch, str name, u32 color, str icon (`"" | "preset:x" | "emoji:x"`) |
| 28 | MarkRead | u32 ch, str dmPeer, u64 messageId |
| 29 | ActivityList | — |
| 30 | ActivityStart | str activityId |
| 31 | ActivityJoin | — |
| 32 | ActivityLeave | — |
| 33 | ActivityStop | — |
| 34 | ActivityManifestReq | str id |
| 35 | ActivityFileReq | str id, str path, u32 offset |
| 36 | ActivitySend | str type, str to, str payload (JSON) |
| 37 | ActivitySet | str key, str value (JSON, "" = sil) |
| 38 | ActivityDeleteFile | u64 fileId |
| 39 | ActivityClearPrefix | str prefix (`_` ile başlayamaz) |

Yan not: etkinliğe dosya (sunum) yükleme dosya bağlantısından yapılır — `UploadBegin(dmTo = "#etkinlik", caption = "slides")`.

### 2.3 Sunucu → İstemci (100–133)
| # | Mesaj | Yük |
|---|---|---|
| 100 | Challenge | bytes32 nonce, str serverName |
| 101 | AuthResult | u8 ok, str reason, u32 userId, u64 udpToken, u16 udpPort |
| 102 | ServerState | u16 nCh, Channel*, u16 nUser, User* |
| 103/104/105 | UserJoined / UserLeft / UserUpdate | User / u32 / User |
| 106 | ChatMessage | ChatEntry |
| 107 | ChatHistory | u32 ch, u64 beforeId, u8 hasMore, u16 n, ChatEntry*n |
| 108/109 | StreamStarted / StreamStopped | u32 uid, u16 w, u16 h, u8 fps, u8 audio / u32 uid |
| 110 | KeyframeNeeded | — (yayıncıya) |
| 111 | Pong | u64 clientTimeMs, u64 sunucuSaatiMs |
| 112 | Error | str message |
| 113/114 | ChannelAdded / ChannelRemoved | Channel / u32 |
| 115 | DmHistory | str peer, u64 beforeId, u8 hasMore, u16 n, ChatEntry*n |
| 116 | DmList | u16 n, {str name, u64 lastTs, str avatar, str banner}*n |
| 117 | ProfileImage | str ad, u8 kind, str desc, u32 len, bytes |
| 118 | StreamFeedbackFwd | u32 viewerId, u16 loss‰, u32 rxKbps, u16 rawLoss‰, u16 queueDelayMs |
| 119 | StreamQualityInfo | u32 uid, u32 kbps, u8 fps, u8 degraded |
| 120 | FileRemoved | u64 fileId |
| 121 | MessageDeleted | u32 ch, str dmPeer, u64 messageId, str byName |
| 122 | TypingInfo | u32 ch, str dmPeer, u32 userId, str name |
| 123 | ServerInfo | str name, str iconDesc (`"" | "preset:N" | "img:rev"`) |
| 124 | ChannelMeta | u32 ch, str name, u32 color, str icon |
| 125 | ReadState | u32 ch, str dmPeer, u16 n, {str ad, u64 messageId}*n |
| 126 | ReadUpdate | u32 ch, str dmPeer, str ad, u64 messageId |
| 127 | ActivityCatalog | u16 n, {id, name, description, icon, version, u16 min, u16 max}*n (≤500) |
| 128 | ActivityStatus | u8 active, str id, name, icon, version, entry, host, starter, u64 startedMs, u16 max, u16 n, {ad}*n |
| 129 | ActivityFileChunk | str id, str path, u32 offset, u32 total, u32 len, bytes |
| 130 | ActivityManifest | str id, str version, str entry, u16 n, {path, u32 size, str sha256hex}*n |
| 131 | ActivityEvent | str from, str type, str payload |
| 132 | ActivityStateKey | str key, str value, str by |
| 133 | ActivitySnapshot | u16 n, {key, value}*n |

### 2.4 Dosya bağlantısı (200–213) — aynı porta **ayrı TCP**
| # | Mesaj | Yük |
|---|---|---|
| 200 | FileHello | u32 userId, u64 sessionToken (= udpToken) |
| 201 | FileHelloOk | — |
| 202 | UploadBegin | str uploadKey, str fileName, u64 size, u32 ch, str dmTo, str caption |
| 203 | UploadReady | str uploadKey, u64 offset (devam noktası) |
| 204 | UploadRejected | str uploadKey, str reason |
| 205 | UploadChunk | str uploadKey, u64 offset, kalan bayt = veri |
| 206 | UploadDone | str uploadKey, u64 fileId |
| 207 | UploadCancel | str uploadKey |
| 208 | DownloadBegin | u64 fileId, u64 offset |
| 209 | DownloadInfo | u64 fileId, u64 size, str name |
| 210 | DownloadError | u64 fileId, str reason |
| 211 | DownloadChunk | u64 fileId, u64 offset, kalan bayt |
| 212 | DownloadDone | u64 fileId |
| 213 | DownloadCancel | u64 fileId |

## 3. UDP medya kanalı

Başlık: `[0xA7][type][2 B rsv][u32 userId]` (8 bayt, `kUdpHeaderSize`).

| type | Ad | Gövde | Hedef |
|---|---|---|---|
| 1 | Hello | u64 udpToken | sunucu; istemci 2 sn'de bir tekrarlar (NAT eşlemesi) |
| 2 | HelloAck | — | istemci |
| 3 | Voice | **u16 seq, u32 ts, u8 flags, opus…** | aynı ses odasındaki diğerleri (sağırlaştırılmışlar hariç) |
| 4 | StreamAudio | Voice ile aynı (stereo Opus) | yayıncının aboneleri |
| 5 | Video | **u32 frameId, u16 fragIdx, u16 fragCount, u8 flags, u8 rsv, u32 ptsMs, h264…** | aboneler |
| 6 | Ping | u64 timeMs | sunucu geri yansıtır |
| 7 | Pong | u64 timeMs | — |
| 8 | VideoNack | u32 streamerId, u32 frameId, u16 n, u16 fragIdx*n (0xFFFF = karenin tamamı) | izleyici → sunucu (sunucu `RtxCache`'ten yeniden gönderir) |

- `VoiceFlags`: `VoiceSpeaking=1`, `VoiceFrame10ms=2`. Süre: 10 veya 20 ms (960 örnek @ 48 kHz).
- `VideoFlags`: `VideoKeyframe=1`, `VideoFec=2` (gövde: `[u16 uzunluk XOR][grup yüklerinin XOR'u]`, fragIdx = grup no,
  rsv = grup boyu K), `VideoRetransmit=4` (sunucu yeniden gönderimi işaretler).
- Ses paketi gövde ofsetleri: seq @0, ts @2, flags @6 (`kAudioHeaderSize = 8 + 7`).
- Video parça başına ≤ `kVideoMaxFragment` = 1200 − 22 − 2 → FEC paketi de ≤1200 B kalır.
- Sunucu Voice'u yalnızca kullanıcı bir odadaysa ve `Muted|Deafened` değilse iletir; Video/StreamAudio yalnızca
  `FlagStreaming` varsa ve abonelere gider.
- NACK hız sınırı: izleyici başına saniyede 600 paket, 300 birikim (`nackTokens`). `cnt ≤ kMaxNackEntries` (96).
  RTX önbelleği: yayıncı başına 2048 yuva (≈8 Mbps'te ≈2 sn).

## 4. Veri yapıları

```cpp
struct Channel { u32 id; str name; u32 color; str icon; };                 // color 0 = varsayılan, değilse 0xFFRRGGBB
struct User    { u32 id; str name; u32 channelId; u8 flags;
                 u16 streamWidth, streamHeight; u8 streamFps, streamHasAudio;
                 str avatar, banner;            // "" | "preset:N" | "img:<rev>"
                 u32 streamKbps; u8 streamDegraded; };
struct ChatEntry { u32 channelId; u64 messageId; u32 userId; str userName; u64 timestampMs; str text;
                   str toName; u64 fileId; str fileName; u64 fileSize; u8 fileAvailable; u8 deleted; };
struct DmPeer  { str name; u64 lastTs; str avatar, banner; };
```
`Channel` kaydında `color`/`icon` **yok**; bunlar ayrı `ChannelMeta` ile taşınır (`ServerState` sonrası her oda).

## 4b. Uzun mesajlar (2.14.1; protokol sürümü v5 DEĞİŞMEDİ)

`Writer::str` u16 uzunluklu olduğundan 65 535 bayttan uzun metin taşıyamaz; 4000 baytlık eski sınır buradan geliyordu ve istemci uzun metni **ayrı mesajlara bölüyordu**. 2.14.1 bölmeyi kaldırır: tek mantıksal mesaj tek mesajdır (tek kimlik, tek zaman damgası, tek geçmiş kaydı).

| Tür | Ad | Gövde |
|---|---|---|
| 44 (C→S) | ClientCaps | u32 flags (bit0 = `kCapLongChat`); kimlik doğrulamadan hemen sonra, geçmiş isteklerinden önce |
| 45 (C→S) | ChatSendLong | u32 channelId, u32 len, bayt[len] |
| 46 (C→S) | DmSendLong | str toName, u32 len, bayt[len] |
| 138 (S→C) | ServerCaps | u32 maxChatBytes, u32 flags; AuthResult'tan sonra (herkese gönderilir, eski istemci yok sayar) |
| 139 (S→C) | ChatMessageLong | ChatEntry, `text` u32 uzunluklu (yalnız `ClientCaps` gönderen istemciye) |
| 140 / 141 (S→C) | ChatHistoryLong / DmHistoryLong | ChatHistory / DmHistory, girişler `ChatEntryLong` |

Kurallar: sunucu metni **bayt** olarak sayar (≤ 262 144 bayt, geçerli UTF-8; ham gövde ≤ 2×). CRLF ve tek CR → LF (belgelenmiş tek normalleştirme); TAB, boş satır, baştaki/sondaki boşluk, girinti **korunur**; TAB/LF dışındaki denetim karakterleri atılır; yalnız boşluktan oluşan mesaj gönderilmez. Sınır aşımında mesaj hiç gönderilmez (kısmi mesaj yok) ve hata döner. TCP çerçeve sınırı (4 MiB) yeterlidir; parçalama/yeniden birleştirme yoktur.

Uyumluluk (hepsi `tests/server_long_chat*.py` ile sınandı): yeni istemci + yeni sunucu → uzun mesaj; yeni istemci + eski sunucu → `ServerCaps` gelmez, istemci 4000 bayt sınırında kalır, uzun metni göndermez ve "bu sunucu desteklemiyor" der (eski sunucu `ClientCaps`/`ChatSendLong`'u yok sayar, bağlantıyı kesmez); eski istemci + yeni sunucu → uzun mesaj tek giriş olarak ≤ 4000 baytta kesilip "[Mesaj kısaltıldı…]" notuyla gelir (asla birden fazla mesaj). Sunucu sınırları: oturum başına 1 MiB birikim / 128 KiB/sn bayt bütçesi, uzun mesajlar için sunucu geneli 4 MiB / 1 MiB/sn, mevcut mesaj hızı (8 birikim, 1.5/sn) korunur; her alıcıya tek paylaşılan çerçeve üretilir (`sendChat`); gönderim kuyruğu sınırı (`kMaxOutBytes`) yavaş okuyucuyu keser.

## 5. Kritik kısıtlar ve sınırlar

| Sabit | Değer |
|---|---|
| `kMaxTcpFrame` | 4 MiB |
| `kMaxUdpPacket` / `kVideoMaxFragment` | 1200 B / 1176 B |
| `kAudioSampleRate`, `kAudioFrameSamples` | 48000, 960 (20 ms) |
| `kMaxChatLength` / `kMaxNameLength` / `kMaxChannelName` | 4000 / 32 / 64 bayt (`kMaxChatLength`: yalnız eski `str` mesajları) |
| `kMaxChatBytes` | 262 144 bayt (256 KiB, UTF-8) — uzun sohbet metni; satır sınırı yok |
| `kHistoryTextBudget` | 2 MiB metin / geçmiş yanıtı ve oda başına bellek geçmişi |
| `kFileChunk` | 256 KiB |
| `kMaxProfileImage` | 1536 KiB |
| `kHistoryPage` | 100 |
| `kActivityChunk` / `kActivityValueMax` | 128 KiB / 60 000 bayt |
| Sohbet hızı | token bucket: 8 birikim, 1.5/sn |
| Etkinlik mesajı | kişi başı 60/sn (`set`+`send`), anahtar ≤128 ad, ≤1024 anahtar, toplam 2 MB |
| Etkinlik dosyası | ≤200 MB, yalnızca katılımcılar, oturum bitince silinir |
| Metin temizleme | sunucu `sanitize`, `validUtf8`, kontrol karakterleri reddedilir |
| Şifreleme | **yok** — kimlik doğrulama dışında TCP/UDP düz metin (bilinen sınır) |

## 6. Mesaj eklerken kontrol listesi
- [ ] `common/Protocol.h` → `Msg`/`Udp` numarası + yorum + `Writer`/`Reader` metodu (gerekiyorsa)
- [ ] `client/src/net/ControlClient.cpp` → gönderen kolaylık + `handleFrame` alıcı
- [ ] `server/src/Server.cpp` → `handleReady` / `handleFile` / `handleActivity`; yetki ve hız sınırı
- [ ] `client/src/app/AppController.cpp` → durum güncellemesi + QML bildirimi
- [ ] `tools/mock_server.py` (yalnızca v2 seviyesinde) ve `tests/server_smoke.py`
- [ ] `docs/PROTOCOL.md` (bu dosya) + `docs/CODE_MAP.md` ilgili satır
