# Otomatik güncelleme tasarımı (İterasyon 18)

Kalıcı güncelleme sunucusu yok: istemci, derlemede tanımlı GitHub deposunun **Releases** asset'lerini okur.
Sona iletişim sunucusu ve wire protokolü (v5) bu işe karışmaz. Sunucu otomatik güncellenmez.

**Durum: yalnız yerel GitHub taklidi ve test anahtarlarıyla doğrulandı.** Gerçek GitHub yayını, gerçek yönlendirme
adresleri ve gerçek üretim anahtarı **doğrulanmadı**.

## Bileşenler

| Bileşen | Yer |
|---|---|
| SemVer, katı JSON, manifest, politika, paket/arşiv (Qt'siz, ortak) | `common/update/` |
| ECDSA P-256 doğrulama | `common/update/SigCng.cpp` (Windows), `SigOpenSsl.cpp` |
| Güven kökü ve kaynak (derleme zamanı) | `cmake/SonaUpdate.cmake` → `TrustKeys.h` |
| Durum sahibi (QML: `updates`) | `client/src/update/UpdateManager.*` |
| GitHub sağlayıcısı (`ReleaseProvider` arayüzü) | `client/src/update/GitHubReleaseProvider.*` |
| Açılış artıkları, sağlık onayı | `client/src/update/UpdateStartup.*` |
| Bağımsız güncelleyici (Qt'siz, statik CRT) | `updater/` |
| Arayüz | `client/qml/UpdatePanel.qml`, `UpdateDialog.qml`, Ayarlar → Güncellemeler |
| Yayın araçları | `tools/update_release.py`, `scripts/prepare-release.ps1` |

Hazır çözümler (WinSparkle, Velopack/Squirrel, Qt IFW) yükleyici ya da kendi kurulum düzenini gerektirdiği için
taşınabilir klasörde yerinde güncellemeye uymadı. Tek yeni bağımlılık: miniz 3.0.2 (MIT, sabit SHA-256, statik).

## Güven modeli

Güven kökü istemciye ve güncelleyiciye gömülü açık anahtar(lar)dır; HTTPS ya da GitHub hesabı tek başına yetmez.
Depo ya da anahtar tanımsız derlemede **hiçbir ağ isteği yapılmaz** (fail-closed). `QSettings` güven kökünü,
depoyu ya da API adresini değiştiremez. TUF ilkelerinden (imzalı metadata, süre sonu, monotonluk) yararlanır;
**TUF uyumlu değildir** (ayrı rol anahtarları, eşik imzası, bağımsız iptal yoktur).

## Manifest

Asset adları: `sona-update-<windows|linux>-x64.json`, aynı ad + `.sig`, `Sona-<sürüm>-Windows-x64.zip`.

İmza: `ECDSA-P256-SHA256( "SONA-UPDATE-MANIFEST-V1\0" || manifestin HAM baytları )`, 64 bayt r‖s, base64.
İmza ayrıştırmadan **önce** doğrulanır; yeniden serileştirme yoktur. Ayrıştırıcı UTF-8 ister; yinelenen anahtar,
kesirli/negatif sayı, aşırı derinlik, 64 KiB üstü ve dolu `critical` dizisi reddedilir; bilinmeyen alan yok sayılır.

Alanlar: `schema` (1), `product` (`sona-desktop`), `version`, `sequence`, `channel`, `platform`, `arch`,
`min_updater`, `protocol` (bilgi), `released`, `expires`, `package{name,size,sha256,root,installed_size,file_count}`,
`notes{tr,en}`, `key_id`, `critical`. Dosya bazlı güncelleme için alan eklenebilir (bilinmeyen alan yok sayılır).

Paket içindeki `sona-files.json` her dosyanın yolu, boyutu ve SHA-256'sıdır (paket özeti imzalı olduğundan dolaylı
imzalı). Kurulu kopyadaki aynı dosya "Sona'ya ait dosyalar" listesidir ve kurulu sürüm/sırayı taşır.

## Sürüm, downgrade, replay, freeze

Sürümün tek kaynağı kök `CMakeLists.txt` (`SONA_VERSION`, `SONA_RELEASE_SEQUENCE`); `vcpkg.json` elle eşit tutulur.
Güncelleme ancak: imza geçerli, ürün/platform/mimari eşleşiyor, kanal izinli, süresi dolmamış, `sequence` hem
kurulu sıradan hem de şimdiye dek görülen en yüksek imzalı sıradan geri değil, `sequence` ve SemVer sürümü
kurulu olandan **yüksek** ise sunulur.

- Görülen en yüksek sıra `update/state/highestSeen`'de kalıcıdır. Daha eskisi "replayed".
- Süre sonu (varsayılan 180 gün) sistem saatine güvenir. Yayın 180 günden eskiyse istemci "süresi dolmuş" der.
- Geri alınan sürüm (`update/state/failedSequence`) otomatik önerilmez; elle denetimle yeniden denenebilir.
- Yerel geri alma ağ kurallarından ayrıdır: eski dosyalar geri konur, görülen en yüksek sıra düşmez.

## Ağ

HTTPS; izinli ana makineler `api.github.com`, `github.com`, `objects.githubusercontent.com`,
`release-assets.githubusercontent.com` (yönlendirmeler tek tek denetlenir, en çok 5). `User-Agent: Sona-Updater/<v>`,
`Accept-Language: en`, kimlik bilgisi/çerez/telemetri yok. 30 sn boşta zaman aşımı. ETag (bellekte), `Retry-After`
ve `x-ratelimit-reset`, hata sonrası 1→24 saat geri çekilme. Sınırlar: API 1 MiB, manifest 64 KiB, imza 1 KiB,
paket = manifestteki boyut (≤512 MiB). İlk denetim açılıştan 2–5 dk sonra, sonra 6 sa ± 30 dk; son bir saatte
denetlendiyse açılışta yinelenmez. Kararlı kanal `/releases/latest`, beta `/releases?per_page=10` (en çok 5 aday).

## İndirme ve staging

Staging `<kurulum>\.sona-update\` (aynı birim). Disk alanı `paket + açılmış + 64 MiB`. `.part` dosyasına indirilir;
hata/iptal/boyut aşımında silinir. Havuz iş parçacığında: paket özeti → arşiv denetimi → açma → dosya listesiyle
birebir karşılaştırma. Ancak bundan sonra arayüz "doğrulandı" der. Staging'de paketin hiçbir exe'si çalıştırılmaz.

Arşivde reddedilenler: kök (`Sona/`) dışı ya da mutlak yol, `..`, `:` (sürücü/ADS), `~`, denetim karakteri, sonda
nokta/boşluk, ayrılmış aygıt adları, symlink/özel dosya, yinelenen ve büyük/küçük harf çakışan yol, dosya/klasör
çakışması, bildirilen boyut/sayı aşımı, 200:1 üstü sıkıştırma. Dosyalar `CREATE_NEW` ile açılır. Junction/symlink
içeren staging ya da hedef reddedilir (OneDrive bulut yer tutucuları yönlendirme yapmadığından sayılmaz).

## Güncelleyici

İstemci `SonaUpdater.exe`'yi boşaltılmış `.sona-update\run\` klasörüne kopyalayıp oradan başlatır. Yalnız şunları
yapar: `--install`, `--recover`, `--verify`. Hedef klasör staging'in üst klasörüdür; yalnız `<kurulum>\Sona.exe`'yi
sabit bağımsız değişkenle başlatır. İmzayı, sırayı, paket özetini ve dosyaları **kendisi yeniden doğrular**; kuruluma
başlamadan staging bir kez daha denetlenir. `/DEPENDENTLOADFLAG:0x800` ve `SetDefaultDllDirectories` ile DLL'ler
yalnız System32'den yüklenir. Yükseltme (UAC) istemez, izin değiştirmez.

İşlem modeli ve kurtarma: `docs/UPDATE_RECOVERY.md`.

## Kesinti davranışı

Güncelleme yalnız kullanıcı "Güncelle ve yeniden başlat" deyince uygulanır. Sesli görüşme, ekran paylaşımı, yayın
izleme, dosya aktarımı, etkinlik ya da yönetim oturumu varsa liste gösterilir ve Enter onaylamaz. Sona normal yoldan
(`requestQuit`) kapanır; güncelleyici en çok 120 sn bekler, kapanmazsa **kurmadan** çıkar. Tek kopya davranışı
(normal çift tıklama = pencereyi öne getir) değişmedi.

## Linux

Ortak doğrulama kodu OpenSSL ile derlenir ve `test_update_core` geçer (WSL). Linux istemcisinde güncelleyici ve
kurulum yoktur: yalnız bildirim ve sürüm sayfası bağlantısı. Qt'li Linux istemci derlemesi bu iterasyonda
**doğrulanmadı**. Kendi barındırılan sunucu için öneri: yayınlanan kaynak paketini elle indirip özetini denetleyip
`sudo bash server/install.sh` ile güncellemek; root yetkili otomatik güncelleyici yazılmadı.
