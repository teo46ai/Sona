# İlk GitHub yayını (adım adım)

**Durum (it. 24.8):** depo <https://github.com/teo46ai/Sona> public; henüz etiket ve release yok, gerçek GitHub
yayınıyla güncelleme denenmedi. İlk yayın: sürüm `2.14.0`, sıra `2` (önceki yerel derlemeler sıra `1` idi);
sonraki `2.14.1`, sıra `3`. Kısa günlük akış: [`DEVELOPMENT_AND_RELEASE_WORKFLOW.md`](DEVELOPMENT_AND_RELEASE_WORKFLOW.md).
Ayrıntı: [`RELEASE_GUIDE.md`](RELEASE_GUIDE.md), [`RELEASE_SIGNING_GUIDE.md`](RELEASE_SIGNING_GUIDE.md),
[`AUTO_UPDATE_DESIGN.md`](AUTO_UPDATE_DESIGN.md), [`UPDATE_RECOVERY.md`](UPDATE_RECOVERY.md).

**Ön koşul:** [`RELEASE_READINESS_CHECKLIST.md`](RELEASE_READINESS_CHECKLIST.md) "herkese açık yayın" maddeleri.
Lisans maddeleri açıkken 6–12. adımlar yalnız yerelde denenebilir; GitHub'a paket **yüklenmez**.

Gerekenler: derleme araçları ([`BUILD_AND_TEST.md`](BUILD_AND_TEST.md)), Python 3 + `pip install cryptography`,
GitHub CLI (`gh`; yalnız yükleme için).

Aşağıda `<V>` (sürüm, örn. `2.14.0`), `<S>` (sıra), `<anahtar>` (depo **dışında** klasör),
`<yayın>` (depo dışında çıktı klasörü) yer tutucudur.

## 0. Yayın kapısı ve fork'lar

`scripts/prepare-release.ps1` önce `tools/release_gate.py --target update` çalıştırır; `licenses/blockers.json` içinde
açık engel ya da `SOURCE_CODE.md` yer tutucusu varsa derlemeden ve imzadan önce durur (atlatma yok). Kaynak
arşivleri (`tools/make_source_bundle.py`) aynı GitHub sürümüne eklenir.

**Kendi fork'unuz:** derleme ve çalıştırma için anahtar gerekmez (`scripts/build-windows.ps1`; güncelleme kapalı).
Güncelleme yayımlamak için kendi ECDSA anahtarınızı `RELEASE_SIGNING_GUIDE.md` ile üretin, `-UpdateRepo` ve
`-UpdatePubKeys` ile kendi deponuzu ve açık anahtarınızı gömün. Farklı ad/logo: `TRADEMARK_POLICY.draft.md`.

## 1. Temiz herkese açık depo
`scripts/sync-public.ps1 -Apply` (özel depodan `C:\Sona-Public-Clean`'e). İstemci anonim indirdiği için depo güncellemeden
önce **public** yapılmalı. Özel geliştirme deposu ve geçmişi olduğu gibi kalır.

## 2. Depo adresi
`cmake/repository.json` (`teo46ai/Sona`). `-UpdateRepo` / `-Repo` yalnız fork ya da deneme için gerekir. Anahtar
gömülmemiş derlemede internet güncellemesi kapalıdır ve hiçbir istek yapılmaz. Depo sonradan taşınırsa kurulu
istemciler eski adresi bilir.

## 3. Birincil ve yedek anahtar (yalnız kendi makinende)

```powershell
python tools\update_release.py keygen --out <anahtar>\sona-birincil.sonakey --id sona-2026
python tools\update_release.py keygen --out <anahtar>\sona-yedek.sonakey --id sona-yedek
```

Her komut parola sorar (en az 12 karakter) ve **açık** anahtarı tek satır yazar. İki satırı `<anahtar>\sona.pub`
dosyasına koy (en çok 4 satır). `test-` önekli kimlik kullanılamaz; test anahtarları (`update-test-keys/`) hiçbir
zaman yayın derlemesine verilmez.

## 4. Özel anahtarı saklama
- İki `.sonakey` dosyasını **ayrı yerlerde**, çevrimdışı tut (ör. iki ayrı USB bellek). Yedek anahtarı birincilin
  yanında saklarsan yedeğin anlamı kalmaz.
- Parolaları parola yöneticisinde sakla. Depoya, bulut klasörüne, CI'a, sohbete koyma.
- Her anahtar **tek başına** yayın imzalayabilir; yedek de birincil kadar korunmalıdır.

## 5. Açık anahtarı ilk istemciye gömme
`sona.pub` gizli değildir. 6. adımdaki betik `-PubKeys` ile gömer. İlk dağıtılan pakette yedek anahtar da **mutlaka**
bulunsun; sonradan eklenen anahtarı güncellememiş istemciler tanımaz.

## 6–7. İlk güncelleme yetenekli paket ve imzalı manifest
1. `CMakeLists.txt`: `SONA_VERSION`, `SONA_RELEASE_SEQUENCE`; `vcpkg.json` `version-string` aynı olsun.
2. Sürüm notları: `notlar.tr.txt`, `notlar.en.txt` (her biri ≤8 KiB).
3. **Her yayında yeni bir `-BuildDir` kullan** ya da o klasördeki `CMakeCache.txt` dosyasını sil: sürüm ve sıra CMake
   önbelleğinde kalır (betik artık uyuşmazlıkta durur).

```powershell
.\scripts\prepare-release.ps1 -Version <V> -Sequence <S> `
  -PubKeys <anahtar>\sona.pub -KeyFile <anahtar>\sona-birincil.sonakey -KeyId sona-2026 `
  -NotesTr notlar.tr.txt -NotesEn notlar.en.txt -OutDir <yayın> `
  -QtSources <Qt kaynak arşivleri> -ExtraSources <rnnoise ve miniz arşivleri>
```

Betik, depoda çalışma ağacı temiz ve `HEAD` `v<V>` etiketli değilse durur: etiketi 3. adımdan **önce** yerelde oluştur.
Manifest imzası güncellemeyi doğrular; Authenticode kod imzası **değildir**, SmartScreen uyarısını kaldırmaz.

İsteğe bağlı: `-Channel beta`, `-BuildDir`, `-QtDir`, `-VcpkgRoot`. Manifest imzalanırken anahtar parolası sorulur.

Çıktı: `Sona-<V>-Windows-x64.zip`, `sona-update-windows-x64.json`, `…json.sig`, `SHA256SUMS.txt`,
`symbols\Sona.pdb` (yüklenmez).

## 8–9. Taslak release ve dosyalar
Etiketi herkese açık depoda **önce** oluşturup gönder (`git tag v<V>; git push origin v<V>`). `--verify-tag`, etiket yoksa
`gh`'nin varsayılan daldan kendiliğinden etiket açmasını engeller.

```powershell
gh auth login
gh release create v<V> --repo teo46ai/Sona --draft --verify-tag --title "Sona <V>" --notes-file notlar.en.txt `
  <yayın>\Sona-<V>-Windows-x64.zip <yayın>\sona-update-windows-x64.json `
  <yayın>\sona-update-windows-x64.json.sig <yayın>\SHA256SUMS.txt
```

Beta yayında `--prerelease` ekle. Asset adlarını değiştirme. Lisans yükümlülüğü olan kaynak arşivleri de erişilebilir
olmalı (`SOURCE_CODE.md`).

## 10. Doğrulama (yayımlamadan önce)

```powershell
python tools\update_release.py verify --pub <anahtar>\sona.pub <yayın>\sona-update-windows-x64.json `
  <yayın>\sona-update-windows-x64.json.sig <yayın>\Sona-<V>-Windows-x64.zip
```

Ayrıca: manifestte `version`, `sequence`, `channel` beklediğin gibi mi; taslaktaki dosyaları indirip `SHA256SUMS.txt`
ile karşılaştır; ZIP içinde `NOT-FOR-PUBLIC-DISTRIBUTION.txt` yok mu. Sonra:

```powershell
gh release edit v<V> --repo teo46ai/Sona --draft=false
```

## 11. Kullanıcının ilk kurulumu (elle)
Kullanıcı ZIP'i yazma izni olan bir klasöre açar (`Program Files` değil) ve `Sona.exe` çalıştırır. Eski 2.13.0 test
kurulumlarında `SonaUpdater.exe` ve `sona-files.json` yoktur; kendilerini güncelleyemez. Ayarlar `%APPDATA%\Telsiz`
içinde kalır. İstemci ve güncelleyici Authenticode ile imzalı değildir; SmartScreen uyarabilir.

## 12. Sonraki sürümler
6–10. adımları yinele. Kullanıcıya otomatik ulaşır: açılıştan 2–5 dk sonra, sonra yaklaşık 6 saatte bir denetlenir;
kurulum yalnız kullanıcı "Güncelle ve yeniden başlat" deyince yapılır.

**İlk gerçek uçtan uca test** (duyurmadan önce): ikinci sürümü `-Channel beta` ve `--prerelease` ile yayımla, beta
kanalındaki bir test kurulumunda güncelle, geri alma günlüğünü denetle.

## Kanallar (gerçek davranış)

| | Kararlı | Beta |
|---|---|---|
| İstemci sorgusu | `/releases/latest` | `/releases?per_page=10` (manifesti olan en çok 5 aday) |
| Kabul edilen manifest | `channel=stable`, ön sürüm eki yok | `stable` ve `beta` |
| GitHub release | normal | `--prerelease` |

Uyulması gerekenler:
- **Sıra numarası iki kanalda ortaktır** ve hep artar. Beta `<S>=2` ise sonraki kararlı en az `3` olmalı; yoksa beta
  görmüş istemci "eski bilgi" sayar.
- Sürüm de kurulu olandan yüksek olmalı: `2.15.0-beta.1` kuran biri `2.14.1` alamaz.
- `/releases/latest` en yeni (etiket commit tarihine göre) taslak ve ön sürüm olmayan yayını döndürür. Manifestsiz bir
  yayın (ör. yalnız sunucu paketi) "latest" olursa kararlı kanal **sessizce güncelleme görmez**: böyle yayınlarda
  `--latest=false` kullan.
- Beta manifestli yayın `--prerelease` olmadan yayımlanırsa kararlı kullanıcılar onu reddeder ve güncelleme göremez.

## Süre sonu
Manifest 180 gün sonra geçersizdir (`--expires-days`). **Release değişmezliği açık olduğundan yayımlanmış manifest
değiştirilemez:** süre dolmadan yeni sürüm ve daha yüksek sıra ile yeni bir release yayımlayın.

## Anahtar olayları

| Olay | Yapılacak |
|---|---|
| Rotasyon | Yeni açık anahtarı `sona.pub`'a ekle, sürümü **eski** anahtarla imzala; yaygınlaşınca yeniye geç |
| Birincil kayıp | Yedekle imzala (`-KeyFile` yedek, `-KeyId sona-yedek`), yeni birincil ekle |
| İki anahtar kayıp | Otomatik güncelleme biter; kullanıcılar yeni paketi elle indirir |
| Anahtar ele geçti | Önce GitHub hesabını güvene al (parola, 2FA, token iptali), ele geçen anahtarı `sona.pub`'dan çıkaran ve daha yüksek sıralı sürümü diğer anahtarla yayımla, kullanıcıları elle güncellemeye çağır |

Uzaktan anahtar iptali yoktur. İmzalamadan önce, seçtiğin anahtarın **dağıtılmış** istemcilerde de gömülü olduğunu
kontrol et: betik yalnız yeni derlemenin anahtar listesiyle doğrular.
