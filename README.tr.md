<p align="center">
  <img src="client/assets/sona.png" alt="Sona logosu" width="96">
</p>

<p align="center">
  <img src="docs/assets/hero.tr.svg" alt="Sona: kendi sunucunuzda çalışan yerel sesli sohbet, mesajlaşma ve gerçek zamanlı ekran paylaşımı" width="960">
</p>

<p align="center">
  <b>Ses, mesajlaşma ve gerçek zamanlı ekran paylaşımı için hafif, yerel, kendi sunucunuzda çalışan iletişim platformu.</b>
</p>

<p align="center">
  <a href="README.md">English</a> · <b>Türkçe</b>
</p>

<p align="center">
  <img src="docs/assets/badge-cpp.svg" alt="C++20">
  <img src="docs/assets/badge-qt.svg" alt="Qt 6 Quick">
  <img src="docs/assets/badge-client.svg" alt="İstemci lisansı: GPL-3.0-or-later">
  <img src="docs/assets/badge-server.svg" alt="Sunucu lisansı: AGPL-3.0-or-later">
  <img src="docs/assets/badge-status.svg" alt="Durum: yalnız kaynak, ön sürüm">
</p>

<p align="center">
  <a href="#neden-sona">Neden Sona</a> ·
  <a href="#özellikler">Özellikler</a> ·
  <a href="#başlarken">Başlarken</a> ·
  <a href="#belgeler">Belgeler</a> ·
  <a href="#katkı">Katkı</a>
</p>

> **Proje durumu: geliştirme aşamasında.** Kaynak kodu açıktır. Henüz **yayımlanmış ikili paket yoktur**;
> Sona'yı kendiniz derlersiniz. İkili dağıtım açık lisans maddeleri yüzünden engellidir
> ([yayın engelleri](docs/RELEASE_BLOCKERS.md)).

![Örnek verilerle Sona sohbet görünümü](docs/assets/screenshot-chat.png)

<sub>Gerçek uygulama penceresi; içindeki veriler sentetik test verisidir.</sub>

## Neden Sona

- **Tarayıcı değil, yerel uygulama.** C++20 ve Qt Quick. Electron ya da Chromium kabuğu yoktur.
- **Sunucu sizin, veri sizin.** Kendiniz işlettiğiniz küçük bir Linux sunucusu. Üçüncü tarafta hesap yok.
- **Ekran paylaşımına göre tasarlandı.** Donanım kodlayıcılı H.264 ve yazılım yedeği.
- **Küçük medya yığını.** FFmpeg yalnız Sona'nın kullandığı H.264 yollarıyla derlenir.
- **Genişletilebilir.** Küçük ortak etkinlikler Activity SDK üzerinde çalışır.

## Özellikler

| | |
|---|---|
| **Ses** | 48 kHz Opus, paket kaybı gizlemeli jitter buffer, yankı engelleme (SpeexDSP), gürültü engelleme (RNNoise, derlemede isteğe bağlı), ses algılama ya da bas-konuş, kişi bazlı ses düzeyi, cihaz seçimi ve kurtarma |
| **Ekran paylaşımı** | Ekran ya da pencere; 720p, 1080p, 1440p veya kaynak çözünürlüğü (4K'ya kadar), 30 ya da 60 FPS; sistem sesi, paylaşılan alanı kısa süre gösteren çerçeve (Windows), birden çok izleyici ve yayın, uyarlamalı bit hızı ve kare hızı, NACK ile yeniden iletim ve çözücü kurtarma |
| **Mesajlaşma** | Oda sohbeti, özel mesaj, geçmiş, duraklatılabilir dosya aktarımı, bağlantı önizlemesi, bildirimler; uzun mesaj (256 KiB'a kadar UTF-8 metin) ve kaynak kodu tek mesaj olarak paylaşma: ``` kod blokları, kopyalama, daraltma ve hafif sözdizimi renkleri (sunucu ve istemci 2.14.1 veya üzeri gerekir) |
| **Kendi sunucunuz** | Linux sunucu, yönetim paneli, kullanıcı, oda, rol ve yetki yönetimi, düz dosya depolama (SQLite deneysel) |
| **Etkinlikler** | Yerleşik ortak beyaz tahta, deneysel Activity SDK |
| **Diller** | 30 arayüz dili, sağdan sola yerleşim, Unicode ve IME girişi, temalar |
| **Dayanıklılık** | Yeniden bağlanma, kaynak sınırları, performans paneli, geri almalı imzalı güncelleme doğrulaması (yazıldı, **etkin değil**) |

### Video kodlayıcı ve çözücüler

| Yol | Durum |
|---|---|
| NVIDIA NVENC | Sentetik karelerle denendi |
| AMD AMF | Sentetik karelerle denendi |
| x264 (yazılım) | Sentetik kareler ve paket kaybı testleriyle denendi |
| D3D11VA / DXVA2 çözme | Sentetik akışlarla denendi |
| Intel Quick Sync, Media Foundation | **Derleniyor, donanımda doğrulanmadı** |

| Bağlantı ekranı | Ayarlar |
|---|---|
| ![Bağlantı ekranı](docs/assets/screenshot-connect.png) | ![Ayarlar](docs/assets/screenshot-settings.png) |

## Performans odaklı tasarım

- Ses, yakalama, kodlama, hız ayarlama ve ağ alımı ayrı iş parçacıklarındadır.
- İsteğe bağlı GPU'dan kodlayıcıya doğrudan yol (deneysel, NVENC).
- Minimal FFmpeg yapısı Windows paketini küçük tutar. Yöntem, donanım ve sınırlar (İngilizce):
  [performans notları](docs/en/performance-notes.md).

Başka ürünlerle ölçülmüş bir karşılaştırma yoktur ve böyle bir iddia da yoktur.

## Kendi sunucunuz ve veri sahipliği

<p align="center">
  <img src="docs/assets/architecture.tr.svg" alt="Sona istemcileri tek bir Sona Server'a TLS 1.3 ve şifreli UDP ile bağlanır" width="960">
</p>

Sunucu, ses ve görüntüyü katılımcılar arasında iletir; mesaj ve dosyaları sizin makinenizde saklar. Bazı
teknik adlar (hizmet, klasörler, ayarlar) mevcut kurulumlar bozulmasın diye eski `telsiz` kimliğini taşır.

## Güvenlik modeli

- Kontrol ve dosya trafiği için TLS 1.3.
- Ses ve görüntü paketleri için yineleme korumalı AES-256-GCM.
- Geri almalı imzalı güncelleme manifesti (ECDSA P-256). Üretim anahtarı oluşana dek kapalı.

Kurmadan önce sınırları bilin:

- **Uçtan uca şifreleme yoktur.** Sunucuyu işleten mesajları, dosyaları, sesi ve görüntüyü görebilir.
  Diskteki veri şifresizdir.
- Özel medya şifreleme tasarımı dahil **bağımsız güvenlik denetimi yapılmadı**.
- **Etkinlikler sandbox içinde değildir.** Güvenilmeyen etkinlik, güvenilmeyen koddur.
- Linux'ta kayıtlı parola yalnız gizlenir.

## Desteklenen platformlar

| Bileşen | Platform | Durum |
|---|---|---|
| İstemci | Windows 10/11 x64 | Ana hedef |
| İstemci | Linux (X11) | Kod var; **güncel sürüm derlenip doğrulanmadı** |
| Sunucu | Ubuntu Linux | Ağırlıkla WSL'de denendi; **güncel sürüm Ubuntu 22.04'te doğrulanmadı** |

## Başlarken

| Amacınız | Buradan başlayın |
|---|---|
| Uygulamayı kullanmak | İstemciyi derleyin (henüz indirme yok), sonra bağlanın ([`KURULUM.md`](KURULUM.md)) |
| Sunucu kurmak | [Sunucu kurulumu](#sunucu-kurulumu) |
| Kaynaktan derlemek | [`docs/BUILD_AND_TEST.md`](docs/BUILD_AND_TEST.md) |
| Katkı vermek | [`CONTRIBUTING.md`](CONTRIBUTING.md) |
| Etkinlik yazmak | [`ETKINLIK-KILAVUZU.md`](ETKINLIK-KILAVUZU.md) |

### Kaynaktan derleme

Windows için Visual Studio 2022 ya da üstü, Qt 6.8.3 (MSVC) ve vcpkg gerekir:

```powershell
.\scripts\build-windows.ps1 -QtDir <Qt>\6.8.3\msvc2022_64 -VcpkgRoot <vcpkg> -BuildDir <derleme>
```

> **RNNoise model lisansı.** İstemci derlemesi varsayılan olarak RNNoise 0.2'yi model ağırlıklarıyla
> indirir. Upstream ağırlıklar için lisans belirtmiyor. RNNoise'u dışarıda bırakmak için
> `-DTELSIZ_RNNOISE=OFF` ile yapılandırın. Ayrıntı: [`SOURCE_CODE.md`](SOURCE_CODE.md).

### Sunucu kurulumu

Ubuntu çalıştıran bir makinede:

1. Bu deponun kaynağını sunucuya alın.
2. `sudo bash server/install.sh` çalıştırın.
3. Soruları yanıtlayın (İngilizce): sunucu adı ve adresi, port, sunucu erişim şifresi, ilk yöneticinin adı ve parolası.
4. Kurulumun yazdığı `.sona` [bağlantı dosyasını](docs/en/connection-files.md) bilgisayarınıza alın.
5. Sona ile açın, sunucu erişim şifresini girip bağlanın. Yönetim paneli uygulamanın içindedir.

Sunucu erişim şifresi bağlanmayı sağlar; yönetici parolası sunucuyu yönetir. Bağlantı dosyasında ikisi de
yoktur. Varsayılan kendinden imzalı sertifikada dosya sertifikanın parmak izini taşır; güvendiğiniz bir
kanaldan gönderin. Varsayılan port 7777 (TCP ve UDP). Komutlar: `sudo sona-admin help`.

## Belgeler

| Konu | Bağlantı |
|---|---|
| Mimari | [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) |
| Kurulum, yapılandırma, yönetim | [`KURULUM.md`](KURULUM.md) |
| Ses ve ekran paylaşımı, sürüm notları | [`docs/KULLANIM_VE_SURUMLER.md`](docs/KULLANIM_VE_SURUMLER.md) |
| Derleme ve test | [`docs/BUILD_AND_TEST.md`](docs/BUILD_AND_TEST.md) |
| Etkinlik geliştirme | [`ETKINLIK-KILAVUZU.md`](ETKINLIK-KILAVUZU.md), [`sdk/README.md`](sdk/README.md) |
| Güvenlik | [`SECURITY.md`](SECURITY.md), [`docs/SECURITY.md`](docs/SECURITY.md) |
| Bilinen sorunlar | [`docs/KNOWN_ISSUES.md`](docs/KNOWN_ISSUES.md) |
| Çeviri | [`docs/LOCALIZATION_GUIDE.md`](docs/LOCALIZATION_GUIDE.md) |
| İngilizce belgeler | [`docs/en/`](docs/en/README.md) |

## Yol haritası ve proje durumu

İlk ikili sürümden önce: [yayın engellerini](docs/RELEASE_BLOCKERS.md) çözmek, Linux istemciyi ve
Ubuntu 22.04'ü doğrulamak, daha çok donanımda denemek ve uzun süreli testler koşmak gerekiyor. Tarih yok.

## Katkı

Hata bildirimi ve öneriler [Issues](https://github.com/teo46ai/Sona/issues) üzerinden yapılır. Katkılar
[Developer Certificate of Origin](CONTRIBUTING.md) ile kabul edilir. Güvenlik sorunlarını herkese açık
issue olarak yazmayın: [`SECURITY.md`](SECURITY.md).

## Lisans

| Bölüm | Lisans |
|---|---|
| İstemci ve güncelleyici | GPL-3.0-or-later |
| Sunucu | AGPL-3.0-or-later |
| Ortak kod ve SDK | MIT |
| Bildirim sesleri | CC0-1.0 |
| Lucide/Feather ikonları | ISC / MIT |
| Noto fontları | OFL-1.1 |

Tam harita [`LICENSE`](LICENSE) dosyasındadır. Ayrıca [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) ve
[`SOURCE_CODE.md`](SOURCE_CODE.md).

## İletişim

Soru ve destek: [GitHub Issues](https://github.com/teo46ai/Sona/issues). Özel güvenlik ya da davranış
bildirimi: **sona.opensource@gmail.com**. "Sona Project" bu açık kaynak projenin adıdır; bir şirket
değildir.
