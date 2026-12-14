# Lisans Uyumluluğu ve Sona Lisans Seçenekleri (İterasyon 20)

> **İterasyon 24.1 güncellemesi (2026-12-13):** bu belgedeki lisans durumu eskidir. Güncel durum: `FINAL_LICENSE_COMPLIANCE.md`, `RELEASE_BLOCKERS.md`.

> **Bu belge teknik bir incelemedir, hukuki görüş değildir.** Yayımlamadan önce bir avukata/OSS lisans uzmanına danışılması önerilir. **Sona için nihai lisans seçilmemiştir; repoda `LICENSE` dosyası yoktur ve bu iterasyonda eklenmedi.** Karar proje sahibinindir.
> Bağımlılık gerçekleri: `docs/DEPENDENCY_INVENTORY.md`.

## 1. Belirleyici bulgular

1. **Windows paketindeki FFmpeg GPL ile derlenmiş.** `avcodec-63.dll` gömülü yapılandırması: `--enable-gpl --enable-libx264 --enable-libvpl --enable-amf --enable-ffnvcodec`; `--enable-nonfree` **yok**, `--enable-version3` **yok**; DLL içinde "libavcodec license: GPL version 2 or later". `vcpkg.json` bunu bilerek ister (`gpl`, `x264` özellikleri). Sonuç: FFmpeg DLL'i GPL-2.0-or-later, `libx264-165.dll` GPL'dir.
2. **Dağıtılan istemci paketi bu yüzden GPL yükümlülüğü taşır.** `Sona.exe` bu DLL'lere dinamik bağlanır (`telsiz_ffmpeg`). Yaygın (FSF) yorum: dinamik bağlama da "birleşik eser" doğurur; paket bir bütün olarak GPL koşullarıyla dağıtılmalı ve karşılık gelen **tam kaynak** sunulmalıdır. `README.md:415` zaten "x264 içerdiği için GPL" der.
3. **x264 "or later" durumu it. 20.1'de doğrulandı.** vcpkg `copyright` yalnız GPLv2 metni taşır, ama kaynak başlıklarında "version 2 … or (at your option) any later version" yazar (kanıt: `docs/LICENSE_OBLIGATIONS.md` §1; yalnız `extras/getopt.c` istisnası). GPLv3 birleşimi bu kanıta dayanır.
4. **Qt LGPL-3.0 seçeneğiyle kullanılıyor** (Qt SBOM: `LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only OR ticari`). Kullanılan modüllerin hepsi bu üçlü lisanslıdır; yalnız-GPL olanlar (`QuickTestUtilsPrivate`, `MultimediaTestLibPrivate`, `moc/rcc` araçları — araç çıktısı lisans taşımaz, Qt-GPL-exception) dağıtılan uygulamaya girmez.
5. **LGPL-3.0 (Qt) ile GPL-2.0-only birleşimi uyumsuzdur; GPL-2.0-or-later veya GPL-3.0 ile uyumludur.** FFmpeg `--enable-version3` olmadan GPL-2.0-or-later olduğundan, tüm GPL bileşenleri "or later" ise bütün paket **GPL-3.0-or-later** altında tutarlı biçimde dağıtılabilir. x264'ün "or later" durumu (madde 3) bu zincirin zayıf halkasıdır.
6. **Sunucu FFmpeg/x264/Qt bağlamaz** (`server/CMakeLists.txt:33,66`: yalnız Threads, OpenSSL, Asio başlıkları, vendored SQLite). Sunucunun lisansı istemciden bağımsız seçilebilir; OpenSSL 3 Apache-2.0'dır (GPL-2.0-only ile uyumsuz, GPL-3.0/AGPL-3.0/MIT/Apache ile uyumlu).
7. **Kaynak/lisans kaydı olmayan varlıklar:** `sounds/` (42 dosya, exe'ye gömülü), ikonlar. Bu, seçilecek lisanstan bağımsız bir engeldir (bkz. OPEN_SOURCE_READINESS).

## 2. Bağımlılık lisansı ↔ yükümlülük özeti

| Bileşen | Lisans | Dağıtımda yükümlülük | Pakette şu an |
|---|---|---|---|
| FFmpeg 9.1 (GPL yapılandırma) | GPL-2.0+ | Lisans metni, telif bildirimi, **tam karşılık gelen kaynak** (vcpkg port + yama + yapılandırma dahil) veya yazılı teklif; GPL altında lisansla | **Yok** |
| x264 0.165.3222 | GPL-2.0(+) | Aynı | **Yok** |
| Qt 6.8.3 (LGPL-3.0 seçeneği) | LGPL-3.0 | LGPL-3.0 ve GPL-3.0 metinleri, Qt kullanımı bildirimi, Qt kaynağına erişim (qt.io/yazılı teklif), kullanıcının Qt DLL'ini değiştirebilmesi (dinamik bağlama sağlar), tersine mühendisliğe izin | **Yok** |
| Qt dahili üçüncü taraf (zlib, libpng, libjpeg-turbo, freetype [FTL/GPLv2 seçeneği], harfbuzz, pcre2, double-conversion, md4c, tinycbor…) | Çoğu izin verici; freetype FTL veya GPLv2 | Telif/atıf metinleri (Qt kaynak ağacındaki `LICENSES/` ve `*.qdoc` atıfları) | **Yok** |
| libvpl, AMF, nv-codec-headers | MIT | Telif + izin metni | **Yok** |
| Opus, SpeexDSP, RNNoise | BSD-3-Clause | İkili dağıtımda telif + koşullar + sorumluluk reddi belgelerde yer almalı | **Yok** |
| miniaudio | Unlicense veya MIT-0 | Yükümlülük yok (atıf önerilir) | — |
| Asio | BSL-1.0 | İkili dağıtımda atıf gerekmez; kaynakta bildirim kalır | — |
| OpenSSL 3.x | Apache-2.0 | Lisans + NOTICE; sistem paketiyse sistem sağlar | — |
| SQLite | Public domain | Yok | — |
| MSVC çalışma zamanı, d3dcompiler/dxcompiler/dxil | Microsoft yeniden dağıtım koşulları | Koşulları doğrula — **DOĞRULANMADI** | **Yok** |
| AMD AMF notu | MIT + "AMD standartlar için lisans vermez" | Kodek/standart patent lisansı ayrı konudur | — |

Not (kodek patenti): H.264 vb. için telif lisansı patent lisansı değildir. GPL/MIT metinleri patent havuzu ücretlerini kapsamaz; bu konu **bu belgede değerlendirilmedi** — hukuki danışmanlık gerekir.

## 3. Pakette bugün eksik olan yükümlülük kalemleri

`C:\sona-it19-test\Sona\` içinde **hiçbir LICENSE/COPYING/NOTICE dosyası yoktur** (taranan 1366 dosya). Qt/FFmpeg/x264/Opus/Speex/RNNoise/libvpl/AMF metinleri pakete girmiyor; kaynak teklifi de yok. Önerilen düzen (bu iterasyonda paket üretilmedi):

```
Sona\LICENSE                        (proje lisansı — karar sonrası)
Sona\THIRD_PARTY_NOTICES.md         (bu repoda hazırlandı)
Sona\licenses\<bileşen>\...         (vcpkg share\<port>\copyright + Qt LICENSES\ + miniaudio/rnnoise LICENSE)
Sona\SOURCE.txt                     (kaynak deposu + etiket + vcpkg port sürümleri + Qt kaynak bağlantısı + GPL yazılı teklifi)
```
`scripts/build-windows.ps1` bu dosyaları kopyalayabilir (öneri; değiştirilmedi). `C:\telsiz-build\vcpkg_installed\x64-windows\share\<port>\copyright` dosyaları vcpkg'den hazır gelir.

## 4. Sona için lisans seçenekleri

Sona'nın kendi kodu (istemci + sunucu + `common` + SDK örnekleri) için. Tümü "teknik uyumluluk" bakışıdır.

| Ölçüt | MIT | Apache-2.0 | GPL-3.0-or-later | AGPL-3.0-or-later |
|---|---|---|---|---|
| GPL FFmpeg/x264'lü **Windows paketiyle** uyum | Kaynak dosyalar MIT kalabilir ama **dağıtılan ikili/paket GPL koşullarına tabidir**; lisans etiketi tek başına paketin durumunu değiştirmez | Aynı; Apache-2.0 yalnız GPL-3 ile uyumlu (GPL-2.0-only ile değil) → paket GPL-3 olmalı | **Doğal uyum** (FFmpeg/x264 "or later" ise; madde 1.3) | GPL-3 bileşenlerle birleştirilebilir (GPLv3 §13); AGPL ağ-kullanım şartı eklenir |
| Qt LGPL-3.0 ile uyum | Uyumlu | Uyumlu | Uyumlu | Uyumlu |
| Ticari kullanım | Serbest | Serbest | Serbest (kaynak paylaşımı şartıyla) | Serbest (kaynak + ağ kullanımı şartıyla) |
| Fork | Serbest | Serbest | Serbest, türevler GPL | Serbest, türevler AGPL |
| Kapalı kaynak türev | Kaynak dosyalar açısından mümkün; **ancak GPL FFmpeg/x264'le gelen ikili kapatılamaz.** FFmpeg'i LGPL yapılandırmayla (x264 olmadan) yapan fork kapatabilir | Aynı | **Engellenir** | **Engellenir** |
| Değişikliklerin paylaşımı | Zorunlu değil | Zorunlu değil (değişiklik notu gerekir) | Dağıtılırsa zorunlu | Dağıtılırsa **veya ağ üzerinden sunulursa** zorunlu |
| Self-hosted sunucu | Serbest | Serbest | Serbest | Serbest; **değiştirilmiş** sunucuyu kullanıcılara ağdan sunan kaynak açmak zorunda |
| Hosted service (SaaS) | Kaynağı açmadan sunulabilir | Aynı | **GPL "SaaS boşluğu"**: sunucu dağıtılmadıkça kaynak şartı yok | **Boşluğu kapatır**: hosted türev kaynak açmalı |
| Plugin SDK ekosistemi | En az sürtünme | Patent hibesiyle rahat | Eklentiler uygulama sürecinde yüklendiğinden "türev eser" tartışması doğar → istisna/ayrı SDK lisansı gerekebilir | Aynı + ağ şartı |
| Katkı kabulü | DCO yeterli olabilir | DCO veya CLA; patent hibesi içerir | DCO/CLA; ileride yeniden lisanslama zorlaşır | Aynı |
| Patent hükümleri | Yok | **Açık hibe + misilleme** | GPLv3 örtük/açık patent hükümleri | GPLv3 ile aynı |
| Dağıtım yükümlülüğü | Telif notunu koru | Telif + NOTICE + değişiklik notu | Kaynak + lisans + kurulum bilgisi | Aynı + ağ erişimi |

### Mimariye göre değerlendirme

- **GPL-3.0-or-later (tüm repo)** — En az sürtünme: Windows paketi zaten GPL (FFmpeg/x264); tek lisansla tüm paket tutarlı olur. Fork'lar da açık kalır. Dezavantaj: kurumsal/kapalı entegrasyon ve plugin yazarları için caydırıcı olabilir; SaaS boşluğu açık.
- **Bölünmüş model** — İstemci GPL-3.0-or-later (paket GPL olduğu için), **sunucu AGPL-3.0** (FFmpeg bağlamadığı için bağımsız; hosted türevleri kaynağa zorlar), **SDK/örnekler MIT veya Apache-2.0** (eklenti ekosistemi için serbest). Mimariye en uygun görünen yapı; bakım ve katkı karmaşıklığı artar (`common/Protocol.h` iki tarafta paylaşıldığından lisansı en kısıtlayıcıyla uyumlu olmalı — AGPL ve GPL-3 birbirine bağlanabilir).
- **MIT veya Apache-2.0 (tüm repo)** — Kaynak dosyalar serbest; fakat dağıtılan GPL'li ikili ve kapalı fork beklentisi arasında **yanlış beklenti** riski var (kapalı fork ancak LGPL FFmpeg ile). Apache-2.0 patent hibesi nedeniyle MIT'ye tercih edilir. FFmpeg/x264 yine ayrı GPL bileşenler olarak belgelenmeli.
- **LGPL-3.0** (diğer uyumlu seçenek) — Sona kütüphane olarak kullanılacaksa; bu mimaride gerek yok.
- Bu iterasyonda önerilmeyen: GPL-2.0-only (Qt LGPL-3 / OpenSSL Apache-2.0 ile uyumsuzluk), özel/ticari-kaynak-açık lisanslar (OSI değil).

**Karar gerekir:** (a) istemci için GPL-3.0-or-later mi, izin verici lisans mı; (b) sunucu için AGPL-3.0 mü; (c) SDK lisansı; (d) katkı politikası (DCO/CLA); (e) FFmpeg'i LGPL yapılandırmaya taşıma hedefi var mı (yalnız donanım kodlayıcılar; x264 yazılım yedeği kaybolur — performans/kalite etkisi **ölçülmedi**).
