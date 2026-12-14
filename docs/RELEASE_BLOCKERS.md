# Yayın engelleri (İterasyon 24.1, 2026-12-13)

Tek kayıt: `licenses/blockers.json`. `tools/release_gate.py` onu okur; `scripts/prepare-release.ps1` derlemeden ve
imzadan **önce** durur, `scripts/build-windows.ps1` yerel pakete `NOT-FOR-PUBLIC-DISTRIBUTION.txt` koyar.
Atlatma seçeneği yoktur; engel yalnız kanıtla kayıt güncellenerek kapanır. Hukuki görüş değildir.

## Açık

| ID | Konu | Durum | Kaynak yayını | İkili / güncelleme | Kapatmak için |
|---|---|---|---|---|---|
| RB-05 | RNNoise model ağırlıklarının lisansı | PENDING UPSTREAM CONFIRMATION | engellemez (model depoda yok) | **engeller** | Bakımcı yanıtı (`license-proposal/RNNOISE_UPSTREAM_QUESTION.md`) ya da model kararı |
| RB-08 | `SOURCE_CODE.md` sürüm etiketi yer tutucusu (depo adresi 24.2'de, iletişim 24.5'te dolduruldu) | PENDING USER APPROVAL | engellemez | **engeller** | İlk ikili yayında etiketi doldur |
| RB-09 | Karşılık gelen kaynağın barındırılması | PENDING USER APPROVAL | engellemez | **engeller** | Kaynak arşivlerini ikiliyle aynı GitHub sürümüne ekle |
| RB-10 | H.264 (ve ikilideki diğer kodeklerin) patent durumu | PENDING LEGAL REVIEW | engellemez | **engeller** | Hukuk danışmanlığı ve sahibin yazılı kararı |
| RB-11 | GPL ikilisi ile Microsoft Distributable Code koşulları | PENDING LEGAL REVIEW | engellemez | engellemez (belgelenmiş risk) | Hukuki inceleme |
| RB-12 | Eklentiler için GPL istisnası | PENDING LEGAL REVIEW | engellemez | engellemez | Üçüncü taraf eklenti ekosisteminden önce karar |

## Çözüm seçenekleri (24.3; hiçbiri uygulanmadı, sahip kararı bekliyor)

**RB-05**
- A. Upstream teyidi: `license-proposal/RNNOISE_UPSTREAM_QUESTION.md` metnini sahip gönderir. Ses değişmez; yanıt süresi belirsiz.
- B. RNNoise 0.1.1: ağırlıklar Git'te, BSD-3 `COPYING` altında. API benzer; model çok daha küçük. AVX2/SSE4.1 yolları ve
  `rnn_x86_select.c` kullanılmaz; kalite ve CPU **ölçülmedi** (0.2'ye göre kalite düşüşü beklenir).
- C. 0.2'yi COPYING ve Debian örneğine dayanarak dağıtmak: yalnız hukuki görüşle; kayıt bu dayanakla kendiliğinden kapanmaz.
- **Sahip kararı (24.7):** ürün profili RNNoise 0.2 (SIMD yollarıyla) olarak kalır; 0.1.1'e geçilmez; OFF seçeneği korunur.
  RB-05 açık kalır.
- D. `TELSIZ_RNNOISE=OFF`: yapay zekâ gürültü engelleme kalkar (özellik kaybı). Derleme 24.3'te denendi.
- E. CC0 veriyle kendi modelini eğitmek: en büyük iş; veri kümelerinin lisansı ayrıca doğrulanmalı.

**RB-10** Teknik çözümü yoktur; hukuki değerlendirme ve yazılı karar gerekir. FFmpeg 24.5'te minimal profile daraltıldı
(yalnız `h264` decoder ve beş H.264 encoder'ı); bu patent sorusunu çözmez. Via LA AVC/H.264 programında yılda ilk
100.000 kodek birimi için birim ücreti sıfırdır ([program sayfası](https://via-la.com/licensing-programs/avc-h-264/),
2026-12-14). Bu, lisans alan için bir ücret kademesidir; **otomatik lisans muafiyeti değildir**. Ücretsiz, ticari olmayan,
self-hosted GPL dağıtımı için koşullar doğrulanmadı; proje sahibi Via LA'ya soracak.

**RB-11 / DirectX** `d3dcompiler_47.dll` Windows SDK `Redist\D3D\x64` içinde, dağıtılabilir; Windows 10/11 sistem kopyası
taşıdığı için pakete eklemenin yararı yok, **eklenmemesi önerilir**. Windows SDK lisansı, Distributable Code **kaynağının**
"Excluded License" altına sokulmasını yasaklar; dosyalar ikili ve değiştirilmeden dağıtılıyor (hukuki inceleme). Seçenek:
VC++ DLL'lerini paketten çıkarıp Microsoft'un Visual C++ Redistributable kurulumunu istemek (kullanıcıya kurulum adımı).

## Kapanan

| ID | Konu | Kanıt |
|---|---|---|
| RB-01 | Proje lisansı | Sahip onayı 2026-12-13; `LICENSE`, `licenses/`, `REUSE.toml` |
| RB-02 | Lisansı belirsiz 42 ses | 10 özgün CC0 ses; eski adlar pakette yok (`test_sound_assets`) |
| RB-03 | İkon kökeni | 101 ikon `lucide-static` 1.91.0'dan üretiliyor (`ICON_SOURCES.md`) |
| RB-04 | Logo sahipliği | Sahip beyanı (bağımsız kanıt yok) |
| RB-06 | Microsoft DLL'leri | VS 2026 Distributable List ve Windows SDK REDIST listesi |
| RB-07 | Qt atıfları | `licenses/qt/` resmî modül kaynak arşivlerinden (durum: DOCUMENTED LIMITATION) |
