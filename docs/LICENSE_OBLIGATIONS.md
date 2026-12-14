# Lisans Kanıtları ve Yükümlülük Kaydı (İterasyon 20.1)

> **İterasyon 24.1 güncellemesi (2026-12-13):** bu belgedeki lisans durumu eskidir. Güncel durum: `FINAL_LICENSE_COMPLIANCE.md`, `RELEASE_BLOCKERS.md`.

Hukuki görüş değildir. Her madde: kanıt → sonuç → güven düzeyi. "DOĞRULANMADI" = kanıtlanamadı.

## 1. x264 — GPL sürümü ve GPLv3 uyumu

| Kanıt | Bulgu |
|---|---|
| Kullanılan revizyon | vcpkg port `x264` **0.165.3222**, kaynak commit `b35605ace3ddf7c1a5d67a2eb553f034aef41d55` (`C:\vcpkg\ports\x264\portfile.cmake`, `REF`); arşiv SHA-512 `bfac118d…16eebe`, yerel `C:\vcpkg\downloads\` dosyasının SHA-512'si portfile ile **aynı** |
| Yerel kaynak arşivi incelemesi (arşiv ayrı bir dizine açıldı) | `COPYING` = GPLv2 metni. GPL başlığı taşıyan 224 `.c/.h/.cpp` dosyasından **223'ü** "either version 2 of the License, or (at your option) any later version" ifadesini içerir; ifadenin geçtiği dosya sayısı 225. Başlıkta "GPL-2.0-only" ifadesi yok; GPLv3'e özgü başlık yok |
| İstisna | `extras/getopt.c` GPL başlıklı ama "any later version" içermiyor; `extras/` içindeki bu dosya vcpkg ikilisine (`libx264-165.dll`, kütüphane) **girmez** (kütüphane `common/ encoder/ ...` kaynaklarından derlenir) — bu çıkarım derleme betiği okunarak değil dizin yapısından; **kesin doğrulama yapılmadı** |
| vcpkg port bildirimi | `ports/x264/vcpkg.json`: `"license": "GPL-2.0-or-later"` |
| İzin verici alt bileşenler | `common/x86/x86inc.asm`, `x86util.asm`, ppc/loongarch dosyaları ISC/BSD tarzı üçüncü taraf başlıklar taşır (GPL ile birleşebilir) |
| Ticari ikili lisans | Başlıkta "also available under a commercial proprietary license" notu var (x264 LLC); Sona kullanmıyor |
| Transitif | x264 `vcpkg-make` (derleme aracı) bağımlıdır (derleme aracı); çalışma zamanı bağımlılığı yok |

**Sonuç:** x264 0.165.3222 kütüphanesi **GPL-2.0-or-later** (güven: yüksek, kaynak başlıkları okunarak; `extras/getopt.c` istisnası notlu). FFmpeg 9.1 `--enable-gpl` ve `--enable-version3` olmadan "GPL version 2 or later" üretir (DLL içindeki dizgi). Bu iki bileşen GPLv3 altında birleştirilip dağıtılabilir (GPL-2.0-or-later → GPL-3.0 seçimi), dolayısıyla **istemci için GPL-3.0-or-later modeli teknik olarak uyumludur**. SBOM `licenseDeclared` değeri buna göre `GPL-2.0-or-later` yapıldı.

## 2. FFmpeg — GPL yapılandırması ve kaynak yükümlülüğü

- Mevcut `gpl` + `x264` korunur; encoder kaldırılmadı, kalite/motor değişmedi.
- Yükümlülük: tam karşılık gelen kaynak, yamalar, yapılandırma ve derleme betikleri → `SOURCE_CODE.md` (vcpkg commit `99541cc9…`, `ports/ffmpeg` içindeki 12 yama, arşiv SHA-512, yapılandırma dizgisi). Barındırma adresi ve yazılı teklif **doldurulmadı**.
- LGPL FFmpeg'e geçiş (x264'süz) **yapılmadı** (kullanıcı kararı: kalite ve encoder korunur).

## 3. RNNoise — kod ve model ayrı

| Konu | Durum |
|---|---|
| Kod | BSD-3-Clause (`COPYING`, yerel `C:\telsiz-build\_deps\rnnoise-src\COPYING`; Valin, Amazon, Mozilla, Xiph.Org, Borgerding) |
| Gömülü model | `src/rnnoise_data.c` (4 901 426 bayt) SHA-256 **`DECE58EABCA6A722A0BD9DBC8DFADBA27ABAC1271760FAD65E1071F54717DC78`**; v0.2 kaynak tarball'ının parçasıdır |
| Upstream kayıtları | **xiph/rnnoise #284** ("Please state the license of the distributed model weights", açık, son etkinlik 2026-12-09, bakımcı yanıtı **yok**) ve **#286** (ticari kapalı kaynak kullanım sorusu, açık, yanıt **yok**) — alt ajan okuması, yetkili yeniden doğrulama önerilir |
| Kayıtlardaki hash'ler | #284: `rnnoise_data-0b50c45.tar.gz` için dosya SHA-256 `4ac81c5c…4b43` (v0.2, rev `904a876d…`); "current model_version on main" için `0a8755f8…8b37`. Bunlar **model tarball'ı** özetleridir; Sona'nın kullandığı `rnnoise_data.c` ayrı bir dosyadır ve **bu özetlerle doğrudan karşılaştırılamaz** (eşleşme iddia edilmez). Yerel kaynakta `model_version` dosyası bulunmadı |
| Eğitim verisi | #284'te CC BY-SA 4.0 OpenSLR derlemleri ve kaynağı belirsiz gürültü/RIR dosyaları sorgulanıyor; bakımcı yanıtı yok |
| Sonuç | Kod: BSD-3. **Model ağırlıkları: lisans upstream tarafından belirtilmemiş → SBOM'da `NOASSERTION`.** Dağıtım riski yayın engeli listesinde. Lisans tahmin edilmedi; ses kalitesi ve SIMD (`vec_avx.h` vb.) yollarına dokunulmadı |

## 4. Microsoft yeniden dağıtılabilirleri (Windows paketi)

Gerçek sürümler (`Get-Item … VersionInfo`, paket `C:\sona-it19-test\Sona`): `dxcompiler.dll` 1.8.2502.11; diğerlerinin dosya sürümü bu iterasyonda ayrıca okunmadı. Resmî sayfalar (alt ajan okuması, yeniden doğrulama önerilir):

| Bileşen | Resmî durum |
|---|---|
| `vcruntime140*.dll`, `msvcp140*.dll`, `concrt140.dll`, `vccorlib140.dll` | Microsoft Learn (*Redistributing Visual C++ Files*, 2026-04-15): dağıtım "lisanslı Visual Studio kullanıcılarıyla sınırlıdır ve Microsoft Yazılım Lisans Koşullarına tabidir"; VS 2022 redist sayfası değiştirilmemiş kopya dağıtımına izin verir (`VC\redist`); önerilen yol Redistributable paketi, uygulama yerel kopya "servis nedeniyle önerilmez" ama mümkün. **Bu dört DLL adıyla açık izin cümlesi sayfada bulunmadı**; VS lisans metni (Distributable Code) ayrıca okunmalı → **DOĞRULANMADI (koşullu)** |
| `d3dcompiler_47.dll` | Resmî yeniden dağıtım koşulu **bulunamadı** → **DOĞRULANMADI**; Qt'nin `windeployqt` ile getirdiği dosya; kaldırılabilirliği (Qt RHI D3D11 gereksinimi) test edilmedi |
| `dxcompiler.dll`, `dxil.dll` | DirectXShaderCompiler deposu: "University of Illinois Open Source License" (LICENSE.TXT ve ThirdPartyNotices.txt bu iterasyonda okunmadı); `dxil.dll` "signing binary". Yeniden dağıtım şartı için açık ek metin bulunamadı → **DOĞRULANMADI** |

Paket bu nedenle `NOT-FOR-PUBLIC-DISTRIBUTION.txt` ile işaretlenir (`licenses/PENDING.md`).

## 5. Qt LGPL-3.0 yükümlülükleri (ayrı kayıt)

| Yükümlülük | Durum |
|---|---|
| Qt'nin LGPL-3.0 (GPL-3.0 ile birlikte) metinleri paketle | `licenses/Qt-LGPL-3.0.txt`, `licenses/GPL-3.0.txt` hazır (gnu.org'dan) |
| Qt kullanımı bildirimi + lisans | `THIRD_PARTY_NOTICES.md` |
| Qt kaynak kodu erişimi | `SOURCE_CODE.md` §3 (qtbase commit `c07c2d5a…`, resmî 6.8.3 arşivleri) |
| Kullanıcının Qt'yi değiştirebilmesi / yeniden bağlama | Dinamik DLL; uygulama ikilisi yeniden derlenmeden Qt DLL'leri değiştirilebilir. QML modülleri `qrc` içinde derlenmiş olsa da Qt kütüphaneleri ayrı DLL; **uygulama–Qt DLL uyumluluğu (aynı 6.8.x) yeterlilik testi yapılmadı** |
| Tersine mühendisliğe izin (LGPLv3 §4) | Ürün lisansı ile çelişen kısıt yok; EULA yok |
| Qt'nin dahili üçüncü taraf kodları (libpng, freetype, harfbuzz, pcre2, zlib, …) atıfları | Qt SBOM'unda listeli; kaynak ağacındaki `LICENSES/` metinleri pakete **konmadı** → `licenses/PENDING.md` |
| Qt Multimedia FFmpeg eklentisi | Pakete **girmez** (`build-windows.ps1` kaldırır; yalnız `windowsmediaplugin.dll` var) |

## 6. H.264 patent lisansı (ayrı kayıt)

Telif lisansı (GPL/MIT) patent lisansı değildir. H.264/AVC için patent havuzu (ör. Via LA) lisansı ve ücret yükümlülükleri x264/FFmpeg lisans metinlerinin dışındadır; AMD AMF, NVIDIA ve Intel donanım kodlayıcıları da kendi koşullarına tabidir (AMF `copyright` dosyası: "AMD does not provide a license … to any standards"). Via LA AVC/H.264 sayfasında kodek ürünleri için yılda ilk 100.000 birimin ücreti sıfır gösteriliyor (2026-12-14); bu bir ücret kademesidir, lisanssız kullanım izni ya da otomatik muafiyet değildir. **Hukuki/patent değerlendirmesi yapılmadı; uygulanacak koşullar bilinmiyor.** Dağıtım öncesi bir hukuk danışmanına sorulmalıdır (özellikle ticari dağıtım ve birden çok ülke).

## 7. Transitif bağımlılıklar (kayıt)

| Doğrudan | Transitif | Lisans | Çalışma zamanı mı |
|---|---|---|---|
| FFmpeg 9.1 | x264 (DLL), libvpl (DLL), nv-codec-headers (başlık), AMF (başlık) | GPL-2.0+, MIT, MIT, MIT | x264 ve libvpl DLL (evet), başlıklar (derleme zamanı) |
| FFmpeg | `vcpkg-make`, `pkgconf`, `vcpkg-cmake*`, `vcpkg-tool-meson`, `ffmpeg-bin2c` | derleme araçları | **Hayır** (pakete girmez; `pkgconf-*.dll` betikte çıkarılır) |
| Qt | pcre2, zlib, libpng, libjpeg-turbo, freetype, harfbuzz, double-conversion, md4c, tinycbor, … | çeşitli izin verici | Qt DLL'leri içinde |
| Qt (Windows) | d3dcompiler_47, dxcompiler, dxil, MSVC çalışma zamanı | Microsoft / UIUC | Evet |
| Sunucu | OpenSSL → libc, zlib; Asio → (OpenSSL başlıkları) | Apache-2.0, glibc LGPL | Sistem paketi |
