# Nihai lisans uyumluluğu (İterasyon 24.1, 2026-12-13)

Hukuki görüş değildir ve garanti vermez. Açık engeller: `RELEASE_BLOCKERS.md`. Önceki kanıtlar:
`LICENSE_OBLIGATIONS.md` (it. 20.1).

## 1. Proje lisans yapısı

`LICENSE` (kök) dizin haritasıdır: `client/`, `updater/` GPL-3.0-or-later; `server/` AGPL-3.0-or-later; `common/`,
`sdk/`, `tools/`, `scripts/` MIT; sesler CC0-1.0; belgeler CC-BY-4.0. Metinler `licenses/` içinde (`LICENSES/`
yerine: Windows dosya sistemi iki adı ayırmaz; `reuse lint` uyumu iddia edilmez ve çalıştırılmadı). Dizin eşlemesi
`REUSE.toml`; dosya başlarına toplu SPDX satırı eklenmedi. Katkı: DCO 1.1. Sahip onayı 2026-12-13, telif satırı
"Sona contributors". Yapay zekâ yardımıyla yazılan kodun telif korumasının kapsamı hukuk sistemine göre değişir;
değerlendirilmedi. `common/` içindeki tek üçüncü taraf bağımlılığı miniz (MIT; yalnız istemci/güncelleyici).

Eklenti: SDK'nın MIT olması, istemci sürecinde yüklenen eklentiyi GPL'den muaf tutmaz. İstisna taslağı
uygulanmadı (`license-proposal/PLUGIN_EXCEPTION.draft.md`).

## 2. Bileşen tablosu

| Bileşen | Lisans | Doğrulama kaynağı | Yükümlülük | Durum | Yayına etkisi |
|---|---|---|---|---|---|
| Sona kaynağı | GPL/AGPL/MIT | sahip onayı | metin, kaynak | tamam | yok |
| Qt 6.8.3 (dinamik) | LGPL-3.0 | Qt SBOM, kaynak arşivleri | metin, atıf, kaynak, DLL değiştirme | tamam; barındırma açık | ikili: RB-09 |
| Qt içi üçüncü taraf | çeşitli izin verici | `qt_attribution.json` | atıf | `licenses/qt/` | yok |
| FFmpeg 9.1 | GPL-2.0-or-later | DLL içi dizgi, `--enable-gpl`, nonfree/version3 yok | kaynak, yama, yapılandırma | tamam; barındırma açık | ikili: RB-09 |
| x264 0.165.3222 | GPL-2.0-or-later | kaynak başlıkları; nesne listesi | kaynak | tamam | RB-09 |
| libvpl 2.17.0 / AMF / nv-codec-headers | MIT | vcpkg copyright | metin | tamam | yok |
| Opus, SpeexDSP | BSD-3-Clause | vcpkg copyright | metin | tamam | yok |
| RNNoise kodu | BSD-3-Clause | `COPYING` | metin | tamam | yok |
| RNNoise modeli | **belirtilmemiş** | #284, #286 | bilinmiyor | **açık** | **ikili: RB-05** |
| miniaudio 0.11.21 | Unlicense / MIT-0 | commit denetimi | yok/metin | tamam | yok |
| miniz 3.0.2 | MIT | URL_HASH | metin | tamam | yok |
| VC++ çalışma zamanı 14.51 | Microsoft Distributable Code | VS 2026 Distributable List | değiştirmeden, koşullarla | tamam | RB-11 notu |
| dxcompiler, dxil 1.8.2502.11 | Microsoft Distributable Code (kaynak UIUC/NCSA) | Windows SDK REDIST listesi; özet eşleşmesi | aynı | tamam | RB-11 notu |
| d3dcompiler_47 | — | pakete konmuyor | yok | tamam | yok |
| Noto Sans (18 TTF) | OFL-1.1 | font dosyaları, `FONT_ARCHITECTURE.md` | metin; tek başına satılmaz | tamam | yok |
| Sesler (10) | CC0-1.0 | sentez betiği | yok | tamam | yok |
| Çizgi ikonlar (101) | ISC + MIT | lucide-static 1.91.0 (SHA-512) | metin | tamam | yok |
| Logo | marka, lisanslanmadı | sahip beyanı | — | tamam (beyana dayalı) | yok |
| Qt çeviri katalogları | LGPL-3.0 | Qt | Qt ile aynı | tamam | yok |
| SQLite 3.54.1 (sunucu) | public domain | `SQLITE_VERSION.txt` | yok | tamam | yok |
| Asio, OpenSSL (sunucu) | BSL-1.0, Apache-2.0 | sistem paketi | dağıtılmaz | tamam; 22.04 sürümü doğrulanmadı | yok |
| Yerleşik etkinlikler, SDK örnekleri | GPL (istemci içinde) / MIT | depo içi, üçüncü taraf kaynak görülmedi (ad taraması) | — | tamam | yok |

## 3. Qt, FFmpeg, x264

- Dağıtılan Qt modülleri LGPL-3.0 seçeneklidir; Qt SBOM'unda GPL-only olanlar derleme araçları ve test
  kütüphaneleridir, pakete girmez. Qt Online Installer ile kurulan açık kaynak modüller kullanılır; ticari modül yok.
- Güncelleyici yalnız resmî manifesti doğrular; uygulamanın, fork'un ya da değiştirilmiş Qt DLL'lerinin çalışmasını
  engellemez. Güncelleme uygulanırsa paket dosyaları yenilenir. Değiştirilmiş DLL ile çalışma test edilmedi.
- FFmpeg yeniden derlenmedi; `--enable-version3` gerekmez (GPL-2.0-or-later, GPL-3.0 seçilebilir). `extras/getopt.c`
  açık noktası kapandı: yalnız x264 komut satırı aracında.

## 4. H.264 ve diğer patent konuları (açık, RB-10)

Telif lisansı patent lisansı değildir; ücretsiz/açık kaynak olmak muafiyet sağlamaz (böyle bir iddia yoktur).
Uygulama yalnız H.264 kodlar/çözer (x264, NVENC, AMF, QSV, Media Foundation) ve Opus kullanır. Ancak
`avcodec-63.dll` yerleşik kodlayıcı/çözücüleri kapatmadan derlenmiştir: HEVC, AAC, MPEG-4 gibi **kullanılmayan**
patent kapsamlı kodekler de ikilidedir. Seçenek (sahip kararı; yapılmadı): FFmpeg'i yalnız gereken kodeklerle
derlemek. Kaynaklar (içerikleri bu çalışmada incelenmedi):
<https://www.via-la.com/licensing-programs/avc-h-264/>, <https://accessadvance.com/>.
Geliştirme, kaynak dağıtımı, ücretsiz ve ticari ikili dağıtım ayrımı ülkeye göre değişir: hukuk danışmanı gerekir.

## 5. RNNoise modeli

2026-12-13 denetimi: #284 ve #286 açık; #284'teki üç yorumun hiçbiri bakımcıdan değil. v0.2 arşivinde yalnız
`COPYING` (BSD-3) var; model için ayrı ifade yok. Kod lisansının ağırlıklara uygulandığı varsayılmadı. Sahip kararı:
model korunur, ikili yayını engelli kalır.

## 6. Kaynak, SBOM, aktarım

- Karşılık gelen kaynak: `tools/make_source_bundle.py`; `SOURCE_CODE.md`. Bit düzeyinde yeniden üretilebilirlik yok.
- SBOM: `sbom/` (kaynak, Windows, sunucu). `tools/check_sbom.py` yapısal denetimdir; **resmî SPDX doğrulayıcı
  çalıştırılmadı**.
- Temiz depo: `tools/public_export.py`, `PUBLIC_REPO_TRANSFER.md`. Eski sesler yalnız özel Git geçmişinde kalır.

## 7. Ayrı hazır olma durumları

| Alan | Durum |
|---|---|
| Kaynak kodu yayını | kayıtlı engel yok |
| Windows ikili dağıtımı | engelli (RB-05, 08, 09, 10) |
| Sunucu kaynak dağıtımı | kayıtlı engel yok |
| Otomatik güncelleme yayını | engelli (ikiliyle aynı) |
| Teknik kararlılık | uzun soak ve fiziksel donanım doğrulamaları yok (`KNOWN_ISSUES.md`) |
| Bağımsız güvenlik denetimi | yapılmadı |
| Hukuk ve patent | değerlendirilmedi |
