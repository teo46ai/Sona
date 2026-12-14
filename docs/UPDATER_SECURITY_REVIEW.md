# Güncelleme bileşenleri güvenlik incelemesi (İterasyon 22)

Kapsam: yalnız iterasyon 18 güncelleme kodu, **kaynak okuması**. Test, derleme, fuzz ya da gerçek GitHub denemesi
yapılmadı. Bağımsız denetim değildir; eski güvenlik denetimi tekrarlanmadı.

Okunan: `common/update/{Manifest,Package}.cpp`, `{TrustRoot,UpdatePolicy,Json,SemVer}.h`, `SigCng.cpp`,
`updater/{SonaUpdater,Install}.cpp`, `cmake/SonaUpdate.cmake`, `client/src/update/{UpdateManager,
GitHubReleaseProvider,UpdateStartup}.cpp`, `client/src/main.cpp` (açılış sırası), `tools/update_release.py`,
`scripts/prepare-release.ps1`. Okunmayan: `SigOpenSsl.cpp`, testler, güncelleme QML'i (yalnız bağlantı açma satırı),
miniz kaynağı.

## Sonuç
**Kritik ya da yüksek önemde güvenlik açığı bulunmadı.** Bu, açık olmadığını kanıtlamaz.

## İncelenen alanlar

| Alan | Gözlem |
|---|---|
| Manifest imzası | Ayrıştırmadan önce, ham baytlar + bağlam öneki üzerinde P-256; boyut sınırlı; `key_id` imzalayanla eşleşmeli |
| Güven kökü | Derleme zamanı; ayar/ortam değiştiremez; anahtar ya da depo yoksa ağ isteği yok |
| Test anahtarı | CMake `test-` kimliğini reddeder, çalışma zamanı da atlar; yayın betiği test seçeneğinin kapalı olduğunu denetler. Koruma **kimlik önekine** dayanır |
| Sıra, downgrade, replay, süre | İstemci `highestSeen` + kurulu sıra + SemVer; güncelleyici kurulu sıraya karşı yeniden denetler (`highestSeen` yalnız istemcide) |
| ZIP, yol geçişi, ADS | İki geçiş; `..`, `:`, `~`, mutlak yol, aygıt adı, symlink, boyut/oran sınırları; `CREATE_NEW` |
| Harf çakışması | `pathKey` yalnız ASCII küçültür; ASCII dışı çakışmada `CREATE_NEW` başarısız olur (kapalı tarafa düşer) |
| Reparse point | Staging ve hedef bileşenleri denetleniyor |
| Staging | Özet → açma → dosya listesi; güncelleyici imza ve özeti yeniden doğrular, kurulumdan önce ağacı bir kez daha |
| Journal, geri alma | Atomik yazım, yollar yeniden doğrulanır, yinelenebilir, 3 deneme sınırı |
| Sağlık onayı | 128 bit jeton dosyası; "olay döngüsü 5 sn çalıştı" demektir, işlev doğruluğu değil |
| Güncelleyici başlatma, DLL | Boşaltılmış `run\`, tam yol, statik CRT, `/DEPENDENTLOADFLAG:0x800` + System32; yükseltme istemez |
| Tek kopya | Kurtarma tek kopya kilidinden sonra; güncelleyici kurulum başına mutex tutar |
| Kullanıcı dosyaları | Yalnız `sona-files.json` listesi; listede olmayan dosyayla çakışmada hiç taşıma yapılmaz; `%APPDATA%` açılmaz |

## Güven sınırı
Kurulum klasörüne **aynı kullanıcı olarak yazabilen** biri zaten `Sona.exe`'yi değiştirebilir. Bu yüzden imzasız
`sona-files.json`, journal, sağlık jetonu ve kurulumdaki `SonaUpdater.exe` üzerindeki yerel kurcalama tehdit modeli
dışındadır (ör. güncelleyicide özet denetimi ile açma arasında ZIP değiştirme).

## Bulgular

| ID | Önem | Bulgu | Kanıt | Öneri |
|---|---|---|---|---|
| UPD-01 | Orta (yayın hattı) | Yeniden kullanılan derleme klasörü eski sürüm/sırayı gömer; betik yalnız `CMakeLists.txt` metnine bakıyordu → yeni adla eski sıralı yayın, istemciler güncelleme görmez | `CMakeLists.txt:6-7` `CACHE`; aynı davranış küçük bir CMake projesiyle yeniden üretildi | **Bu iterasyonda düzeltildi** (`prepare-release.ps1` önbellek değerlerini denetler; uçtan uca çalıştırılmadı) |
| UPD-02 | Düşük | İndirme/doğrulama sürerken zamanlayıcı dolarsa `check()` erken döner ve yeniden planlamaz; o oturumda otomatik denetim durabilir | `UpdateManager.cpp` `check()`, `handle()` | Erken dönüşte yeniden planla |
| UPD-03 | Düşük | "Sürüm sayfası" adresi GitHub API yanıtından süzülmeden `Qt.openUrlExternally`'ye gider (imza kapsamı dışında; TLS'e güvenir) | `GitHubReleaseProvider.cpp` `rel.page`, `UpdatePanel.qml:126` | `allowed()` süzgecinden geçir |
| UPD-04 | Düşük, doğrulanmadı | `RunOnce` komut satırı için Windows 260 karakter sınırı belgeler; uzun kurulum yolunda elektrik kesintisi kurtarması çalışmayabilir | `SonaUpdater.cpp` `runOnce()` | Uzun yolla dene; gerekirse kayıt yöntemini değiştir |
| UPD-05 | Düşük | Geri alınan ya da ön denetimde reddedilen sürüm otomatik önerilmez; geçici nedenlerde de (ör. kilitli dosya) elle denetim gerekir | `SonaUpdater.cpp` `install()` | Belge; istenirse ayrı durum kodu |
| UPD-06 | Bilgi | Kaynak yorumu istemcinin güncelleyici mutex'ini yokladığını söylüyor; istemcide böyle bir yoklama bulunamadı | `SonaUpdater.cpp:116` | Yorumu düzelt |

## Anahtar kaybı ya da ele geçirilmesi
- Yedek anahtar **eşit yetkilidir**: eşik imzası ya da rol ayrımı yoktur. Yalnız birincilin **kaybına** karşı işe yarar;
  herhangi bir anahtarın ele geçirilmesi tam güven kaybıdır.
- Ele geçiren kişi (yayın da sunabiliyorsa) kendi güven listesini taşıyan bir sürüm kurdurabilir; o istemciler kalıcı
  olarak onun olur. Çok yüksek `sequence` ile sonraki düzeltmeleri de engelleyebilir.
- Uzaktan iptal yoktur. Çare: hesabı güvene almak, anahtarı çıkaran sürüm, kullanıcıya elle güncelleme çağrısı.
- İstemci ve güncelleyici Authenticode imzalı değildir.

Üretim anahtarı tanımlanmadı, güncelleme etkinleştirilmedi.
