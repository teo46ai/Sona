# Yayın kontrol listesi

> **İterasyon 24.1 güncellemesi (2026-12-13):** bu belgedeki lisans durumu eskidir. Güncel durum: `FINAL_LICENSE_COMPLIANCE.md`, `RELEASE_BLOCKERS.md`.
> `licenses/PENDING.md` kaldırıldı; tek engel kaydı `licenses/blockers.json`.
> **24.2:** depo <https://github.com/teo46ai/Sona> (private), yerel `C:\Sona-Public-Clean` (24.7), güncelleme deposu `cmake/repository.json`.
> Kaynak kapısı açık engel göstermiyor; ikili ve güncelleme yayını engelli. Kaynak push edildi (24.7); release ve üretim anahtarı yok.

Tarih: 2026-12-12 (it. 22). `[x]` yalnız kanıtı olan maddeler içindir. Hukuki görüş değildir.
"Engel" sütunu: **K** herkese açık kaynak yayını, **P** ikili paket dağıtımı, **S** "kararlı" etiketi.

## Lisans ve varlıklar

| | Madde | Engel | Durum / kanıt | Kapanma koşulu |
|---|---|---|---|---|
| [ ] | Proje lisansı | K, P | `LICENSE` yok; öneri `docs/license-proposal/` | Sahibi seçer; `LICENSE` + SPDX başlıkları eklenir |
| [ ] | Telif sahipliği ve katkı modeli (DCO/CLA) | K | Karar yok; yapay zekâ yardımlı kodun etkisi değerlendirilmedi | Sahibin teyidi |
| [ ] | FFmpeg/x264 (GPL) | P | GPL yapılandırma doğrulandı; kaynak teklifi ve barındırma adresi boş | `SOURCE_CODE.md` dolu, kaynak arşivleri erişilebilir |
| [ ] | Qt LGPL | P | Dinamik bağlı, LGPL metni pakette; Qt'nin dahili atıfları yok | Atıf metinleri pakette |
| [ ] | RNNoise model ağırlıkları | P | Upstream lisans belirtmiyor (NOASSERTION) | Lisans netleşir ya da model değiştirilir/çıkarılır |
| [ ] | Microsoft DLL'leri | P | Koşullar doğrulanmadı; D3DCompiler_47 için koşul bulunamadı | Koşul doğrulanır, metinler eklenir ya da DLL çıkarılır |
| [ ] | miniz lisansı ve kaynak doğrulaması | P | `licenses/miniz-MIT.txt` pakette; arşiv SHA-256 sabit (`cmake/SonaUpdate.cmake`) | SBOM'da (bu iterasyonda eklendi); upstream özetini bağımsız karşılaştır |
| [ ] | Logo ve ikonlar (PNG/ICO, çizgi ikon geometrileri, `docs/*.png`) | K, P | Köken kaydı yok | Kaynak beyanı ya da değiştirme |
| [ ] | Bildirim sesleri (`sounds/`) | K, P | Hak durumu bilinmiyor; adaylar onay bekliyor | Belgele, değiştir ya da çıkar |
| [ ] | Kodek (H.264) patent konusu | P | Değerlendirilmedi | Hukuki görüş |
| [ ] | SBOM | P | SPDX 2.3, elle derlenmiş; resmi doğrulayıcı kullanılmadı | Yayınlanacak paketin kendi özetleriyle yeniden üret, `documentNamespace` gerçek adres |

## Depo ve gizlilik

| | Madde | Engel | Durum | Kapanma koşulu |
|---|---|---|---|---|
| [ ] | Kaynak kodu gizliliği (IP, alan adı, kişisel yol, yazar kimliği) | K | Çalışma ağacında yer tutucu; özel geçmişte duruyor | Temiz geçmişli depo + noreply kimliği |
| [ ] | Public repository aktarımı | K | Prosedür ve dry-run envanter hazır; uygulanmadı | `docs/PUBLIC_REPO_TRANSFER.md` |
| [ ] | `SECURITY.md` bildirim kanalı | K | Metin hazır; GitHub ayarı açılmadı | Private vulnerability reporting etkin |
| [x] | Davranış kuralları | — | `CODE_OF_CONDUCT.md` yürürlükte (sahip onayı 2026-12-14); bildirim adresi `sona.opensource@gmail.com` | — |

## Doğrulama

| | Madde | Engel | Durum |
|---|---|---|---|
| [x] | Windows derleme (test paketi, güncelleme kapalı) | — | It. 18: `C:\sona-it18-test`; CTest 49 testten 47 geçti, `update_updater` atlandı, `qml_api_surface` taban güncellenince geçti |
| [ ] | Temiz herkese açık depodan Windows derlemesi | P | Yapılmadı |
| [ ] | Linux istemci derlemesi (güncel sürüm) | P (Linux) | Doğrulanmadı; Qt ≥ 6.7 gerekir |
| [ ] | Ubuntu 22.04 sunucu derleme/kurulum | S | Doğrulanmadı |
| [ ] | Uzun soak (1/24/72 sa) | S | Koşulmadı |
| [ ] | Gerçek donanım (mikrofon, AMD/Intel GPU, TDR, ağ kaybı, ekran paylaşımı kalitesi) | S | Eksik |
| [ ] | `test_audio_engine` süresi (~618 sn) | — | Açık teknik borç |
| [ ] | 28 çeviri kataloğunun ana dil incelemesi (it. 21.1: yapay zekâ çevirisi) | P | Yapılmadı |
| [ ] | Fiziksel IME, RTL ve emoji doğrulaması | P | Yapılmadı |
| [x] | Noto fontları OFL metni ve bildirimleri pakette | — | It. 21.1 |
| [ ] | Karşılaştırmalı benchmark | — | Yapılmadı; README'de karşılaştırma iddiası yok |

## Güncelleme

| | Madde | Engel | Durum |
|---|---|---|---|
| [ ] | Birincil + yedek üretim anahtarı | P (güncellemeli) | Üretilmedi (`docs/FIRST_GITHUB_RELEASE.md` §3–5) |
| [ ] | Gerçek GitHub güncelleme testi (yönlendirme, hız sınırı, iki sürüm, geri alma) | S | Yapılmadı |
| [x] | Güncelleme kodu sınırlı kaynak incelemesi | — | Kritik bulgu yok; `docs/UPDATER_SECURITY_REVIEW.md` (UPD-02…06 açık) |
| [ ] | Gerçek elektrik kesintisi, RunOnce, virüs tarayıcı kilidi | S | Doğrulanmadı |
| [ ] | Release paketi | P | Yayın paketi üretilmedi |

## `NOT-FOR-PUBLIC-DISTRIBUTION.txt` ne zaman kalkar

`scripts/build-windows.ps1`, `licenses/PENDING.md` içinde `#` ile başlamayan satır varsa dosyayı pakete koyar. Satır
yalnız madde **gerçekten** çözülünce silinir (silmek çözmek değildir). Koşullar:

1. Proje lisansı seçilmiş ve `LICENSE` eklenmiş.
2. `sounds/` hak durumu belgelenmiş ya da dosyalar değiştirilmiş/çıkarılmış.
3. Logo, ikon ve çizgi ikon geometrilerinin kökeni belgelenmiş ya da değiştirilmiş.
4. RNNoise model lisansı netleşmiş ya da model kaldırılmış.
5. Microsoft DLL koşulları doğrulanmış, metinler pakette.
6. Qt dahili üçüncü taraf atıfları pakette.
7. `SOURCE_CODE.md` adres ve yazılı teklif alanları dolu.
8. FFmpeg/x264/Qt kaynak arşivlerinin barındırma yeri belirlenmiş.
9. Kodek patent konusu hakkında bilinçli karar verilmiş.

Dosyanın kalkması paketin hukuken uygun olduğunu göstermez; yayın öncesi hukuki inceleme önerilir.
