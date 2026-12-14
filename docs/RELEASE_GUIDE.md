# Güncelleme yayımlama kılavuzu (istemci)

İlk yayın için adım adım rehber, kanal ve sıra kuralları: [`FIRST_GITHUB_RELEASE.md`](FIRST_GITHUB_RELEASE.md).

Sunucu güncelleme/geri dönüş adımları kökteki `RELEASE_GUIDE.md`'dedir.

## Yayın engelleri (şu an geçerli)

Paket `NOT-FOR-PUBLIC-DISTRIBUTION.txt` içerir (lisans maddeleri: `docs/OPEN_SOURCE_READINESS.md` §7). Bunlar
çözülmeden **kamuya açık release yayımlama**. `prepare-release.ps1` bu durumda yayın komutlarını yazdırmaz.

## İlk kurulum

1. Public GitHub deposu aç (anonim indirme için public olmalı; istemciye token gömülmez).
2. Anahtarları üret: `docs/RELEASE_SIGNING_GUIDE.md`.
3. `gh auth login` (yalnız senin makinende).
4. Güncelleme yetenekli ilk paketi kullanıcılara **elle** dağıt: eski 2.13.0 kurulumlarında `sona-files.json` ve
   `SonaUpdater.exe` yoktur, kendilerini güncelleyemezler.

## Her sürümde

1. `CMakeLists.txt`: `SONA_VERSION` artır, `SONA_RELEASE_SEQUENCE` bir artır. `vcpkg.json` `version-string` aynı olsun.
2. Sürüm notlarını iki düz metin dosyasına yaz (her biri ≤8 KiB).
3. Hazırla (her yayında yeni `-BuildDir` ya da `CMakeCache.txt` silinmiş klasör; sürüm/sıra CMake önbelleğinde kalır):

```powershell
.\scripts\prepare-release.ps1 -Version 2.14.0 -Sequence 2 `
  -PubKeys E:\sona-anahtar\sona.pub -KeyFile E:\sona-anahtar\sona-2026.sonakey -KeyId sona-2026 `
  -NotesTr notlar.tr.txt -NotesEn notlar.en.txt -OutDir C:\sona-yayin\2.14.0 `
  -QtSources <Qt kaynak arşivleri> -ExtraSources <rnnoise ve miniz arşivleri>
```

Çalışma ağacı temiz ve `HEAD` `v<V>` etiketli olmalı (etiketi önce yerelde oluştur).

Beta için `-Channel beta` (sürüm `2.14.0-beta.1` gibi). Betik: Release derleme (FI ve test anahtarları kapalı) →
lisans denetimi → `sona-files.json` → ZIP → `symbols\Sona.pdb` → manifest + imza → `SonaUpdater --verify` →
`SHA256SUMS.txt`.

4. Yükle (lisans engelleri çözüldükten sonra):

```powershell
gh release create v2.14.0 --repo teo46ai/Sona --draft --verify-tag --title "Sona 2.14.0" --notes-file notlar.tr.txt `
  C:\sona-yayin\2.14.0\Sona-2.14.0-Windows-x64.zip C:\sona-yayin\2.14.0\sona-update-windows-x64.json `
  C:\sona-yayin\2.14.0\sona-update-windows-x64.json.sig C:\sona-yayin\2.14.0\SHA256SUMS.txt
gh release edit v2.14.0 --repo teo46ai/Sona --draft=false
```

`--verify-tag` için etiketi önce gönder. Beta sürümde `create` komutuna `--prerelease` ekle. Asset adlarını değiştirme. `symbols\` yüklenmez.

## Geri çekme

Kötü yayını silmek, onu kurmuş istemcileri geri döndürmez (downgrade yok). Daha yüksek sürüm ve sırayla düzeltme
yayımla. Release değişmezliği açık olduğundan asset değiştirilemez; manifest `expires` (180 gün) dolmadan yeni sürüm ve
sıra ile yeni release yayımla. Akış: [`DEVELOPMENT_AND_RELEASE_WORKFLOW.md`](DEVELOPMENT_AND_RELEASE_WORKFLOW.md).
