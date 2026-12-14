# Üçüncü Taraf Bildirimleri

Sona aşağıdaki üçüncü taraf yazılım ve varlıkları kullanır. Sona'nın kendi lisans haritası: `LICENSE`
(istemci GPL-3.0-or-later, sunucu AGPL-3.0-or-later, ortak kod/SDK MIT). Lisans metinleri `licenses/`
klasöründedir. Bu bir hukuki görüş değildir. Bu dosya **Windows istemci paketi** içindir; sunucu için
`server/THIRD_PARTY_NOTICES.md`.

## Windows istemci paketinde bulunanlar

| Bileşen | Sürüm | Lisans | Kaynak |
|---|---|---|---|
| Qt (Core, Gui, Widgets, Svg, Quick, Quick Controls 2, Multimedia, Network, Qml ve ilgili eklentiler) | 6.8.3 | LGPL-3.0-only (GPL-2.0/3.0 ve ticari seçenekleriyle birlikte sunulur; Sona LGPL-3.0 seçeneğini kullanır) | https://download.qt.io/official_releases/qt/6.8/6.8.3/ — Qt dinamik (paylaşımlı kütüphane) olarak bağlıdır; kullanıcı aynı sürümün uyumlu DLL'leriyle değiştirebilir |
| Qt'nin içine gömülü: pcre2 10.45, zlib 1.3.1, libpng 1.6.47, libjpeg-turbo 3.1.0, FreeType 2.13.3, HarfBuzz 10.4.0, double-conversion 3.3.0, md4c 0.5.2, tinycbor 0.6.1 ve Qt kaynak ağacındaki diğer atıflar | Qt SBOM'una göre | Her birinin kendi lisansı (Qt dağıtımındaki `LICENSES/` ve `*.qdoc` atıflarına bakın) | Qt kaynağı |
| FFmpeg (libavcodec, libavutil, libswscale) | 9.1 | **GPL-2.0-or-later** (`--enable-gpl` ile derlenmiş; nonfree/version3 yok) | https://github.com/ffmpeg/ffmpeg (etiket n9.1); vcpkg port `ffmpeg` 9.1#2, yapılandırma: yalnız H.264 (`cmake/vcpkg-ports/ffmpeg`), bkz. `SOURCE_CODE.md` |
| x264 | 0.165.3222 (commit b35605ace3dd…) | **GPL-2.0-or-later** (kaynak başlıklarında "version 2 … or (at your option) any later version"; kanıt: `docs/LICENSE_OBLIGATIONS.md` §1) | https://code.videolan.org/videolan/x264 ; vcpkg port `x264` |
| Intel oneVPL / libvpl | 2.17.0 | MIT — Copyright (c) 2020 Intel Corporation | https://github.com/intel/libvpl |
| AMD AMF başlıkları | 1.5.3 | MIT — Copyright (c) 2016 Advanced Micro Devices, Inc. (AMD, kodek/standartlar için patent lisansı vermediğini belirtir) | https://github.com/GPUOpen-LibrariesAndSDKs/AMF |
| nv-codec-headers (ffnvcodec) | 13.1.15.0 | MIT — Copyright (c) 2010-2026 NVIDIA Corporation (başlık dosyaları) | https://git.videolan.org/git/ffmpeg/nv-codec-headers.git |
| Opus | 1.6.1 | BSD-3-Clause — Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla, Amazon | https://opus-codec.org/ |
| SpeexDSP | 1.2.1 | BSD-3-Clause — Copyright 2002-2008 Xiph.org Foundation, Jean-Marc Valin, Analog Devices, CSIRO, David Rowe, EpicGames, Jutta Degener, Carsten Bormann | https://github.com/xiph/speexdsp |
| RNNoise (statik) — **kod** | 0.2 | BSD-3-Clause — Copyright (c) 2007-2017, 2024 Jean-Marc Valin; 2023 Amazon; 2017 Mozilla; 2005-2017 Xiph.Org Foundation; 2003-2004 Mark Borgerding |
| RNNoise — **model ağırlıkları** (`rnnoise_data.c`, SHA-256 `DECE58EA…DC78`) | 0.2 | **Lisans upstream tarafından belirtilmemiş** (xiph/rnnoise #284, #286 açık); NOASSERTION, tahmin edilmedi | https://github.com/xiph/rnnoise/releases/tag/v0.2 |
| miniz (statik; yalnız ZIP okuma/açma, güncelleme paketi) | 3.0.2 | MIT — RAD Game Tools, Valve, Rich Geldreich ve Tenacious Software | https://github.com/richgel999/miniz |
| miniaudio (statik, tek başlık) | 0.11.21 | Public Domain (Unlicense) **veya** MIT No Attribution — David Reid | https://github.com/mackron/miniaudio |
| Noto Sans (2.015), Noto Sans Arabic (2.013), Hebrew (3.001), Devanagari (2.007), Bengali (3.011), Thai (2.002), Gujarati (2.106), Tamil (2.004), Telugu (2.005) — `fonts/`, Regular + Bold | notofonts.github.io | **SIL OFL 1.1** — Copyright 2022–2025 The Noto Project Authors | `licenses/Noto-OFL-1.1.txt`; ayrıntı `docs/FONT_ARCHITECTURE.md`. Fontlar değiştirilmeden dağıtılır, tek başına satılmaz |
| Qt çeviri katalogları (`qtbase_*.qm`, exe'ye gömülü) | 6.8.3 | Qt ile aynı (LGPL-3.0) | Yalnız Qt'nin sağladığı diller |
| Microsoft Visual C++ çalışma zamanı | VS 2026 (14.51) | Microsoft Distributable Code (VS 2026 Distributable List, `VC\redist`), GPL'e dahil değil | `licenses/Microsoft-Redist-NOTICE.txt` |
| DirectX Shader Compiler (`dxcompiler.dll`, `dxil.dll` 1.8.2502.11; Windows SDK `Redist\D3D\x64` kopyası) | 1.8.2502.11 | Microsoft Distributable Code (Windows SDK REDIST listesi); kaynak lisansı UIUC/NCSA | `licenses/DirectXShaderCompiler-LICENSE.txt` |
| Bildirim sesleri (`sounds/`, 10 dosya) | — | **CC0-1.0**; `tools/generate_sona_sounds.py` ile sentezlendi, üçüncü taraf örnek yok | `licenses/CC0-1.0.txt` |
| Uygulama logosu (`client/assets/sona.*`, `telsiz.*`) | — | Kaynak lisanslarına dahil değil (marka); hak proje sahibinin beyanına dayanır | `docs/TRADEMARK_POLICY.draft.md` |
| Çizgi ikonlar (101, `ImageProviders.cpp`) | lucide-static 1.91.0 | ISC; Feather kökenli olanlar MIT | `licenses/Lucide-ISC-and-Feather-MIT.txt`, `docs/ICON_SOURCES.md` |

Qt'nin içindeki üçüncü taraf atıfları: `licenses/qt/ATTRIBUTIONS.md` (resmî modül kaynak arşivlerinden).
`d3dcompiler_47.dll` pakete konmaz; Windows 10/11 sistem kopyası kullanılır.

## Kaynak kodu (GPL/LGPL)

FFmpeg ve x264 GPL, Qt LGPL altında dağıtılır. Karşılık gelen kaynak, sürümler, yamalar ve yapılandırma:
`SOURCE_CODE.md`.
