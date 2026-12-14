# Bağımlılık Envanteri (İterasyon 20)

> **İterasyon 24.1 güncellemesi (2026-12-13):** bu belgedeki lisans durumu eskidir. Güncel durum: `FINAL_LICENSE_COMPLIANCE.md`, `RELEASE_BLOCKERS.md`.

Tarih: 2026-12-12 · Sona istemci 2.13.0 / sunucu 2.12.0 · HEAD başlangıcı f921c12.
Bu belge **hukuki görüş değildir**; teknik envanterdir. "DOĞRULANMADI" = yerelde kanıtlanamadı, tahmin edilmedi.

## 1. Kapsam ve yöntem

| Kaynak | Ne için kullanıldı |
|---|---|
| `vcpkg.json`, `client/CMakeLists.txt`, `server/CMakeLists.txt`, `tests/CMakeLists.txt` | Bildirilen bağımlılıklar |
| `C:\telsiz-build\vcpkg_installed\vcpkg\status` ve `x64-windows\share\*\copyright` | vcpkg gerçek sürümler/lisans metinleri |
| `C:\telsiz-build\_deps\{miniaudio,rnnoise}-src\` | FetchContent kaynakları, LICENSE/COPYING |
| `C:\Qt\6.8.3\msvc2022_64\sbom\*.spdx.json`, `Qt6Core.dll` sürüm bilgisi | Qt sürümü, Qt'nin dahili üçüncü taraf listesi |
| `C:\sona-it19-test\Sona\` (1366 dosya, ~129 MB) | **Gerçek Windows dağıtım ikilileri** |
| `avcodec-63.dll` gömülü yapılandırma dizgisi | FFmpeg gerçek derleme seçenekleri |
| WSL `dpkg -l`, `/usr/share/doc/*/copyright` | Sunucu sistem paketleri (geliştirme ortamı) |

Makine-okur karşılığı: `docs/sbom/sona-source.spdx.json` (kaynak bağımlılıkları) ve `docs/sbom/sona-windows-x64.spdx.json` (paketteki 100 ikilinin SHA-256'sı). SBOM araç çıktısı değil, **elle derlenmiştir**; doğrulanamayan alanlar `NOASSERTION`'dır.

## 2. Windows istemci — dağıtım paketine giren bileşenler

| Bileşen | Sürüm (doğrulama) | Tür | Lisans (kaynak) | Bağlantı | Doğrudan/transitif |
|---|---|---|---|---|---|
| Qt Core/Gui/Widgets/Svg/Quick/QuickControls2/Multimedia/Network/Qml (+QuickDialogs2, Layouts, Shapes, Particles, Effects, Templates2, LabsFolderListModel, MultimediaQuick, OpenGL) | 6.8.3 (`Qt6Core.dll` ProductVersion 6.8.3.0; Qt SBOM) | sistem/SDK, paketli | LGPL-3.0-only **veya** GPL-2.0/3.0 **veya** ticari (Qt SBOM `licenseDeclared`) | **Dinamik** (paylaşımlı, Qt 6.8.3 "shared (dynamic)") | doğrudan |
| Qt dahili üçüncü taraf: pcre2 10.45, zlib 1.3.1, libpng 1.6.47, libjpeg-turbo 3.1.0, freetype 2.13.3, harfbuzz 10.4.0, double-conversion 3.3.0, md4c 0.5.2, tinycbor 0.6.1 vb. | Qt SBOM `BundledXxx` kayıtları | Qt DLL'leri içine gömülü | Her birinin lisansı Qt'nin kendi `LICENSES/` dizininde; **bu repoda/pakette kopyası yok** | Qt içinde | transitif |
| FFmpeg avcodec/avutil/swscale | **9.1** (vcpkg `status`: `ffmpeg 9.1`, Port-Version 2; DLL: avcodec-63, avutil-61, swscale-10) | vcpkg | **GPL-2.0-or-later** (`--enable-gpl`; DLL içinde "libavcodec license: GPL version 2 or later") | **Dinamik** | doğrudan |
| x264 | 0.165.3222 (vcpkg) → `libx264-165.dll` | vcpkg | **GPL-2.0-or-later** (kaynak başlıkları okundu; vcpkg port bildirimi aynı; `docs/LICENSE_OBLIGATIONS.md` §1) | Dinamik (FFmpeg `libx264` aracılığıyla) | transitif |
| oneVPL / libvpl | 2.17.0 Port-Version 1 → `libvpl.dll` | vcpkg | MIT (copyright: Intel 2020) | Dinamik | transitif (FFmpeg `--enable-libvpl`) |
| AMD AMF başlıkları | 1.5.3 Port-Version 1 | vcpkg | MIT (+ AMD standartlar bildirimi) | Yalnız başlık → FFmpeg'e derlenir | transitif |
| nv-codec-headers (ffnvcodec) | 13.1.15.0 | vcpkg | MIT (NVIDIA başlık notu) | Yalnız başlık → FFmpeg'e derlenir | transitif |
| Opus | 1.6.1 → `opus.dll` | vcpkg | BSD-3-Clause (Xiph.Org vb.) | Dinamik | doğrudan |
| SpeexDSP | 1.2.1 Port-Version 1 → `libspeexdsp.dll` | vcpkg | BSD-3-Clause (Xiph.org ve diğer hak sahipleri) | Dinamik | doğrudan |
| RNNoise (kod) | 0.2 (`rnnoise-0.2.tar.gz`, `URL_HASH SHA256=90fce4b0…` sabit) | FetchContent | BSD-3-Clause (`COPYING`: Valin, Amazon, Mozilla, Xiph.Org, Borgerding) | **Statik** | doğrudan |
| RNNoise model ağırlıkları (`src/rnnoise_data.c`, 4 901 426 bayt, SHA-256 `DECE58EA…DC78`) | 0.2 | tarball içinde | **Belirtilmemiş (NOASSERTION)** — upstream #284/#286 açık | Statik | doğrudan veri |
| miniz (it. 18) | 3.0.2 (sürüm arşivi, `URL_HASH` SHA-256 `ada38db0…`) | FetchContent | MIT | **Statik** (istemci + SonaUpdater) | doğrudan |
| Noto Sans ailesi (it. 21.1), 18 TTF ≈3,52 MiB | commit `fbab6074` (notofonts.github.io), `hinted/ttf`; SHA-256 `docs/FONT_ARCHITECTURE.md` | depoda `client/assets/fonts/` | SIL OFL 1.1 | pakette ayrı dosya | doğrudan |
| miniaudio | 0.11.21 (git tag = commit `4a5b74be…`, configure sırasında denetlenir) | FetchContent | Unlicense **veya** MIT-0 (`LICENSE` iki alternatif) | **Statik** (tek başlık) | doğrudan |
| MSVC çalışma zamanı (`vcruntime140*`, `msvcp140*`, `concrt140`, `vccorlib140`) | VS 2022 (sürüm ikiliden okunmadı) | windeployqt | Microsoft yeniden dağıtım koşulları — DOĞRULANMADI | Dinamik | transitif |
| `d3dcompiler_47.dll`, `dxcompiler.dll` (1.8.2502.11), `dxil.dll` | windeployqt | Microsoft yeniden dağıtılabilir; lisans metni pakette yok — DOĞRULANMADI | Dinamik | transitif (Qt RHI/D3D) |
| QML/JS: 410 `.qml`, 32 `.qmltypes`, 792 `.png` (Qt Quick Controls stil varlıkları) | Qt 6.8.3 | windeployqt `qml/` | Qt ile aynı lisans (Qt modülleri) | Veri | transitif |
| Qt eklentileri: `qwindows`, `qmodernwindowsstyle`, `qgif/qico/qjpeg/qsvg`, `qsvgicon`, `qschannelbackend`, `qcertonlybackend`, `qnetworklistmanager`, `windowsmediaplugin`, `qtuiotouchplugin` | 6.8.3 | Qt | Qt modül lisansı | Dinamik | transitif |
| Bildirim sesleri `sounds/` (42 dosya, `qrc` ile `Sona.exe` içine gömülü) | — | repo | **KAYNAK/LİSANS DOĞRULANMADI** (bkz. §5) | Gömülü | doğrudan varlık |
| İkonlar `client/assets/{sona,telsiz}.{ico,png}` | — | repo | Sona'nın kendisi mi, üçüncü taraf mı **DOĞRULANMADI** | Gömülü | doğrudan varlık |

Pakette **OpenSSL, SQLite, Asio, Poppler, LibreOffice, yazı tipi dosyası (.ttf/.otf) yoktur** (DLL listesi ve `qml/` taraması). İstemci Windows'ta şifreleme için `bcrypt` kullanır (`tests/CMakeLists.txt`: `bcrypt` / Linux `OpenSSL::Crypto`).

Windows istemci için ek ikililer: `Sona.exe` (SHA-256 `ef649f73…`, `SHA256SUMS.txt` ile eşleşir), `Sona-Windows-x64.zip` (SHA-256 `027511f4…`).

**It. 22 güncellemesi:** yukarıdaki özetler ve §1'deki dosya sayıları **it. 19 paketine** aittir. Güncel Windows SBOM'u it. 18
test paketinden (güncelleme kapalı, `NOT-FOR-PUBLIC-DISTRIBUTION.txt` içerir; yayın paketi değil) yeniden üretildi:
101 `.exe/.dll` (yeni: `SonaUpdater.exe`). `Sona.exe` SHA-256 `27182406…`, `SonaUpdater.exe` `56eb6fa4…`,
`Sona-Windows-x64.zip` `42dbfa3a…`. `tools/check_sbom.py` (resmi doğrulayıcı değil) iki SBOM'u geçti, ikili özetleri paketle eşleşti.

## 3. Linux istemci (kaynaktan derleme; paket üretilmiyor)

Sistem paketleri: Qt 6.7+ (`find_package(Qt6 6.7 …)`), FFmpeg (`pkg-config libavcodec libavutil libswscale`), Opus, SpeexDSP (opsiyonel), X11/Xext/Xfixes/Xrandr, OpenSSL ≥3.0 (yalnız `Crypto`). Sürümleri dağıtıma bağlıdır; **bu iterasyonda Linux istemci sürümleri doğrulanmadı**. Linux'ta FFmpeg'in `--enable-gpl`/x264 seçimi dağıtımın paketine bağlıdır ve Sona kaynağı tarafından dayatılmaz.

## 4. Sunucu (Linux, `server/`)

| Bileşen | Sürüm | Tür | Lisans | Bağlantı |
|---|---|---|---|---|
| Asio (standalone, `libasio-dev`) | 1:1.30.2-1build1 (WSL geliştirme ortamı; Ubuntu 22.04'te 1.18 beklenir — **doğrulanmadı**) | sistem, yalnız başlık | Boost Software License 1.0 (Debian `copyright`: "License: Boost"; bazı dosyalar "GPL" işaretli — derleme betikleri olduğu varsayılıyor, **doğrulanmadı**) | Derlemeye gömülür |
| OpenSSL (`libssl-dev`) | 3.5.5-1ubuntu3.8 (WSL); **hedef 22.04 = 3.0.x, doğrulanmadı** | sistem | Apache-2.0 (Debian copyright) | Dinamik |
| SQLite amalgamation | **3.54.1** (`third_party/sqlite/SQLITE_VERSION.txt`, kaynak kimliği 555e07ef…) | **vendored** | Public domain (dosya beyanı) | Statik |
| Pthreads / libc | sistem | — | LGPL-2.1+ (glibc) | Dinamik |

Sunucu paketi (`C:\sona-it19-test\server\`) yalnız **kaynak arşivi** (`sona-server-src-it19.tar.gz`) + `SHA256SUMS.txt` içerir; ikili dağıtılmaz (KNOWN_ISSUES: WSL ikilisi 22.04'te çalışmaz).

### Sunucuda haricen kurulan araçlar (Sona paketinin parçası DEĞİL)

| Araç | Sürüm (WSL dev) | Kullanım | Lisans | Not |
|---|---|---|---|---|
| LibreOffice (`soffice`) | 26.2.7.3 | Sunum dönüştürme (`server/src/convert/`), ayrı süreç | MPL-2.0 (genel bilgi; yerel metin okunmadı) | Operatör kurar; Sona dağıtmaz |
| Poppler (`pdftoppm`) | 26.01.0 | PDF→görüntü | GPL-2.0/3.0 (genel bilgi; yerel metin okunmadı) | Ayrı süreç; operatör kurar |

İt. 24.6: ikisi de yalnız isteğe bağlı sunum kurulumunda (`SONA_ENABLE_PRESENTATION`) gerekir; varsayılan sunucuda yoktur.

Bu iki araç Sona ile **bağlanmaz**, alt süreç olarak çalıştırılır; yine de `README`/`KURULUM.md` bunların kendi lisanslarına tabi olduğunu belirtmelidir.

## 5. Varlıklar ve kodla birlikte gelen kaynaklar

- **Sesler (`sounds/`, 42 `.wav/.mp3`)**: `client/CMakeLists.txt:286-290` bu dosyaları `qrc` ile uygulamaya gömer; `AppController.cpp:1455-1458` varsayılan olarak kullanır. Repoda köken/lisans kaydı yok; dosya adları ("Bell Notification", "Sci Fi Click" …) üçüncü taraf ses kütüphanesi kalıbındadır. **Hak durumu DOĞRULANMADI → yayın engeli adayı** (`docs/OPEN_SOURCE_READINESS.md`). (`SoundSynth.h` başlığı "tümü sentezlenir, ses dosyası yok" der; `AppController.cpp:1455` ise sentezi yalnız gömülü dosya yoksa yedek olarak kullanır — başlık yorumu eskimiş görünüyor.)
- **İkonlar/PNG**: `client/assets/*` ve `docs/*.png`, `docs/img/perf-panel.png` — kaynak kaydı yok; Sona'ya ait olduğu **doğrulanmadı**.
- **Yazı tipleri**: repoda/pakette yazı tipi dosyası yok (`FontLoader`/`.ttf`/`.otf` bulunamadı); sistem yazı tipleri kullanılır.
- **Plugin SDK** (`sdk/`): yalnız QML/JS örnekleri ve belge; harici bağımlılık yok (dosya listesi: `API.md`, `README.md`, `examples/*`).
- **Test/araç betikleri** (`tools/`, `scripts/`, `tests/`): Python standart kütüphanesi ve sistem araçları; `requirements*.txt` yok.

## 6. vcpkg sürüm sabitleme durumu

`vcpkg.json` artık `builtin-baseline` = `99541cc939bf01ae3c42f928266d648f5acb88fd` içerir (it. 20.1; yerel `C:\vcpkg` HEAD'i). `vcpkg install --dry-run` ile çözülen sürümler kurulu olanlarla aynıdır (ffmpeg 9.1#2, x264 0.165.3222, opus 1.6.1, speexdsp 1.2.1#1, libvpl 2.17.0#1, amd-amf 1.5.3#1, ffnvcodec 13.1.15.0), yani sürüm kayması yok. FetchContent: rnnoise `URL_HASH` ile, miniaudio commit denetimiyle sabit.
