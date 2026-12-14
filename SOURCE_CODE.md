# Karşılık Gelen Kaynak Kodu (SOURCE_CODE)

Bu belge Windows dağıtım paketindeki (`Sona-Windows-x64.zip`) ikililerin hangi kaynak sürümlerden, hangi yama ve yapılandırmayla üretildiğini ve bunlara nasıl erişileceğini tanımlar. GPL/LGPL bileşenlerin yükümlülüğü yalnızca bir "upstream bağlantısı" vermekle karşılanmaz; aşağıdaki **tam sürüm, doğrulama özeti ve yama/yapılandırma** bilgisi paketle birlikte sunulmalıdır. **"[DOLDURULACAK]" alanları ilk yayında doldurulmalıdır; yayın kapısı (`tools/release_gate.py`) bunlar dururken ikili yayını durdurur.**

## 1. Sona kaynağı

- Depo: <https://github.com/teo46ai/Sona> (şu an private; kaynak henüz yayımlanmadı).
- Bu paketin kaynağı: depodaki sürüm etiketi `[DOLDURULACAK: örn. v2.13.0]` ve o etiketin gösterdiği commit.
- Derleme: `scripts/build-windows.ps1` (Qt `-QtDir`, vcpkg `-VcpkgRoot`, derleme `-BuildDir`), `docs/BUILD_AND_TEST.md`.

## 2. vcpkg ile gelen bileşenler (ikililer: `avcodec-63.dll`, `avutil-61.dll`, `swscale-10.dll`, `libx264-165.dll`, `libvpl.dll`, `opus.dll`, `libspeexdsp.dll`)

Hepsi `vcpkg.json` içindeki `builtin-baseline` = **`99541cc939bf01ae3c42f928266d648f5acb88fd`** ([microsoft/vcpkg](https://github.com/microsoft/vcpkg)) ile çözülür. Bu depodaki `ports/<ad>/` dizinleri (portfile, yamalar, `vcpkg.json`) o commit'te bulunur; **yamalar ve yapılandırma betikleri o commit'in `ports/` klasöründedir**.

| Port | Sürüm | Kaynak arşivi | SHA-512 (vcpkg portfile ile doğrulanır) | Yamalar (`ports/<ad>/`) |
|---|---|---|---|---|
| ffmpeg (özellikler: avcodec, swscale, gpl, x264, nvcodec, amf, qsv) | 9.1#2 | github.com/ffmpeg/ffmpeg, etiket `n9.1` | `07f011a15b40b362…0fe822` (tam: aşağıda) | 0003, 0004, 0005, 0007, 0013, 0024, 0040, 0045, 0046, 0049, 0050, 0051 (`*.patch`) |
| x264 (özellikler: asm, gpl) | 0.165.3222 | code.videolan.org/videolan/x264, commit `b35605ace3ddf7c1a5d67a2eb553f034aef41d55` | `bfac118da55da2fc…2816eebe` | `version.diff.in`, `uwp-cflags.patch`, `parallel-install.patch`, `allow-clang-cl.patch`, `configure.patch` |
| libvpl | 2.17.0#1 | github.com/intel/libvpl, `v2.17.0` | `4bf891a575541412…56fa` | portfile |
| nv-codec-headers (ffnvcodec) | 13.1.15.0 | FFmpeg/nv-codec-headers `n13.1.15.0` | `9ef86af73e39bffe…1111` | — |
| AMD AMF başlıkları | 1.5.3#1 | GPUOpen-LibrariesAndSDKs/AMF `v1.5.3` | portfile'daki SHA-512 | — |
| Opus | 1.6.1 | xiph/opus `v1.6.1` | `b9a504f8576c977d…412c` | — |
| SpeexDSP | 1.2.1#1 | xiph/speexdsp `1.2.1` | `41b5f37b48db5cb8…bad3` | — |

Tam SHA-512 değerleri (makinedeki `C:\vcpkg\downloads\` dosyalarından hesaplandı):

```
ffmpeg-ffmpeg-n9.1.tar.gz   07f011a15b40b3620dddd438be595952858c10868c799a50fda2adc14dbf605a47fe2819db387d9bf6fbf960b7182b6f1648bd933b5bf62f6f6db7153a0fe822
x264 (b35605ace…).tar.gz    bfac118da55da2fcc4587b17a3184d9ed70d6e03188bc0497f5922df22b5685fa49fa4325f9c5196c76d03e6e3f56d5906475c540d0df7e1739dc4182816eebe
intel-libvpl-v2.17.0.tar.gz 4bf891a575541412b1f07d3ac85550e66026bc513996ad76685cb222eb312c496de8bd2a4715739f377dcd2650e91a998b66ef0383f74741a7d7422ffd7b56fa
nv-codec-headers n13.1.15.0 9ef86af73e39bffee3ca5df8954c03a793120fafa1742ff07a763ce4247c579e4eb4b5c53356faa436a3caa6d8317402e22651a5e89766256c74e8030d0f1111
xiph-opus-v1.6.1.tar.gz     b9a504f8576c977df57caee808412ab95e7424e9a64e3dd4045f05616c3ed58706bc3549195b61e25721e299547509d15206d246d96f1a307b82562b703b412c
speexdsp-1.2.1.tar.gz       41b5f37b48db5cb8c5a0f6437a4a8266d2627a5b7c1088de8549fe0bf0bb3105b7df8024fe207eef194096e0726ea73e2b53e0a4293d8db8e133baa0f8a3bad3
```

**FFmpeg yapılandırması.** Windows paketi FFmpeg'i Sona'nın overlay portuyla (`cmake/vcpkg-ports/ffmpeg`; vcpkg `ffmpeg` 9.1#2 kopyası, yamalar aynı) derler. Porttan tek fark: `--disable-everything --enable-decoder=h264 --enable-encoder=libx264,h264_nvenc,h264_amf,h264_qsv,h264_mf --enable-hwaccel=h264_d3d11va,h264_d3d11va2,h264_dxva2`. Ortak seçenekler arasında `--enable-gpl --enable-libx264 --enable-libvpl --enable-amf --enable-ffnvcodec --disable-network` vardır; `--enable-nonfree` ve `--enable-version3` **yoktur**. Tam dizgi `avcodec-63.dll` içine gömülüdür. Derleyici: MSVC (`cl.exe`), derleme aracı vcpkg-make/msys.

**Yeniden üretme (tek komut):** vcpkg'yi `99541cc9…` commit'ine alın ve `vcpkg install` ile (Sona kökünde `vcpkg.json`) aynı port sürümlerini kurun; sürümler `docs/DEPENDENCY_INVENTORY.md` ve `vcpkg install --dry-run` çıktısıyla karşılaştırılır.

**Kaynak arşivleri:** `tools/make_source_bundle.py` şunları üretir: `Sona-Corresponding-Source.tar.gz` (Sona kaynağı +
`SOURCE_MANIFEST.json`), 7 vcpkg upstream arşivi, rnnoise, miniz, miniaudio, `vcpkg-ports.tar.gz` (kurulan 15 portun
portfile ve yamaları, triplet ve betikler), 5 Qt modül kaynak arşivi ve `SHA256SUMS-sources.txt`. Dosyaların hepsi
düz yapıdadır ve sürüm sayfasına ayrı ayrı yüklenir. Girdiler SHA-256/512 ile doğrulanır.

## 3. Qt 6.8.3 (LGPL-3.0; dinamik bağlı)

Kaynak: <https://download.qt.io/archive/qt/6.8/6.8.3/submodules/> (`<modül>-everywhere-src-6.8.3.tar.xz`). Qt'de
değişiklik yapılmadı; resmî ikili dağıtım kullanılır. Derleme yapılandırması Qt SBOM'undadır.

| Modül | SHA-256 (sunucudaki `.sha256` ile eşleşti, 2026-12-13) |
|---|---|
| qtbase | `56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80` |
| qtdeclarative | `1f03a2b8f5588b4face7da87926e9b2c1372b3a32157c52df07a75067a9db1af` |
| qtsvg | `35eb516460f00f264eb504baa253432384351cf23fb9980a5857190e8deef438` |
| qtmultimedia | `32e82307d783172a3b984cc3c47c5e4e8b819cee3cbfc702c7012c47f15f6b01` |
| qttranslations | `c3c61d79c3d8fe316a20b3617c64673ce5b5519b2e45535f49bee313152fa531` |

**Değiştirilmiş Qt kullanmak:** aynı sürümden (6.8.x, MSVC x64) kendi derlediğiniz `Qt6*.dll` ve eklentileri
paket klasöründekilerin üzerine yazın; uygulamayı yeniden derlemeniz gerekmez. Güncelleyici yalnız resmî güncelleme
paketlerinin imzasını doğrular, uygulamanın çalışmasını engellemez; güncelleme uygulanırsa Qt DLL'leriniz paketteki
sürümle değiştirilir. Değiştirilmiş DLL ile çalışma ayrıca test edilmedi.

## 4. Pakette statik gömülü bileşenler (Sona kaynak ağacından türeyen)

- **RNNoise 0.2**: `rnnoise-0.2.tar.gz` (SHA-256 `90fce4b0…0d37`, `client/CMakeLists.txt`); Sona onu kendi derlemesine statik katar.
- **miniaudio 0.11.21**: commit `4a5b74bef029b3592c54b6048650ee5f972c1a48`, tek başlık, statik.
- **miniz 3.0.2** (MIT): sürüm arşivi (SHA-256 `ada38db0…32c5`, `cmake/SonaUpdate.cmake`), `Sona.exe` ve `SonaUpdater.exe` içine statik.
- RNNoise arşivi depoda değildir; istemci yapılandırması onu (model ağırlıkları `rnnoise_data.c` dahil) kendiliğinden
  indirir. Ağırlıkların lisansı upstream'de belirtilmemiştir (RB-05); depoda bulunmamaları kullanım ve yeniden
  dağıtım haklarını çözmez. `-DTELSIZ_RNNOISE=OFF` indirmeyi kapatır
  (gürültü engelleme olmaz; bu derleme bu iterasyonda doğrulanmadı).
- Hepsi Sona derlemesinin parçasıdır; `CMakeLists` aynı sürümleri indirir.

## 5. Sunum yöntemi

Kaynak arşivleri ikiliyle **aynı indirme yerinde** (aynı GitHub sürümünün varlıkları) sunulur (GPLv3 §6(d)); ayrı bir
yazılı teklif kullanılmaz. Adres: <https://github.com/teo46ai/Sona/releases> (**henüz release yok; arşivler henüz barındırılmıyor**). İletişim: <sona.opensource@gmail.com>.

## 6. Sunucu kaynak arşivi

`git archive --format=tar.gz --prefix=sona-src/ -o sona-server-src.tar.gz HEAD CMakeLists.txt LICENSE common server third_party licenses/AGPL-3.0-or-later.txt licenses/MIT.txt licenses/DCO-1.1.txt`

## 7. Açık maddeler

`licenses/blockers.json`, `docs/RELEASE_BLOCKERS.md`.
