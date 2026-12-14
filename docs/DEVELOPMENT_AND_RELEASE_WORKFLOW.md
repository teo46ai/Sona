# Günlük geliştirme ve yayın rehberi

İki klasör vardır:

| Klasör | Görev |
|---|---|
| Özel depo (mevcut geliştirme deposu) | Bütün geliştirme. Geçmişi **hiçbir yere gönderilmez**. |
| `C:\Sona-Public` | Temiz yayın deposu; `origin` = <https://github.com/teo46ai/Sona.git>. Kod burada elle değiştirilmez. |

Depo adresinin tek yapılandırma kaynağı `cmake/repository.json`. Belgelerdeki bağlantılar düz metindir; depo
taşınırsa onları da değiştirin. Fork: bu dosyayı değiştirin (ya da `-UpdateRepo`) ve kendi anahtarınızı kullanın.

## Her değişiklikte

Özel depoda:

```powershell
git add <dosyalar>; git commit -m "<mesaj>"
.\scripts\sync-public.ps1              # önizleme; -Diff farkları gösterir
.\scripts\sync-public.ps1 -Apply
```

Sonra public depoda:

```powershell
cd C:\Sona-Public
git status; git diff --stat; git diff
git add -A
git commit -s -m "<mesaj>"
git push
```

Eşitleme yalnız HEAD'deki onaylı dosyaları taşır. Commit edilmemiş değişiklik aktarılmaz. Public depoda elle
yapılmış bir değişiklikle (ör. GitHub'da birleştirilen bir PR) çakışırsa hiçbir şey yazmadan durur: değişikliği
önce özel depoya alın, commit edin, yeniden çalıştırın. Önceki eşitlemede olmayan dosyalar silinmez.

## İlk commit ve push (bir kez)

Ön koşul: GitHub → Settings → Emails → "Keep my email addresses private" açık; aynı sayfadaki
`...@users.noreply.github.com` adresini kopyalayın. Genel (`--global`) Git ayarı değişmez.

```powershell
cd C:\Sona-Public
git config user.name "<GitHub'da görünecek ad>"
git config user.email "<GitHub noreply adresi>"
git ls-remote origin          # çıktı boş olmalı (GitHub deposu README/lisans olmadan açılmış olmalı)
git add -A
git commit -s -m "Sona 2.13.0: ilk kaynak yayını"
git log --format="%an <%ae> | %cn <%ce>"   # yalnız noreply adresi görünmeli
git push -u origin main
```

`git ls-remote` boş değilse **durun**; `--force` kullanmayın.

## Kaynak yayını ile ikili yayın

Kaynak yayını = `main`'e push (gerekirse yalnız etiket: `git tag v<V>; git push origin v<V>`; GitHub kaynak
arşivini kendisi sunar). Kaynak için **GitHub Release açmayın**: manifestsiz bir release "latest" olursa Windows
güncelleyicisinin kararlı kanalı sessizce güncelleme görmez. Zorunluysa `gh release create ... --latest=false`.

## İkili ve güncelleme yayını

**Şu an engelli** (RB-05, RB-08, RB-09, RB-10; [`RELEASE_BLOCKERS.md`](RELEASE_BLOCKERS.md)); betik derlemeden önce durur.
Engeller kapandıktan sonra:

1. Özel depoda `SONA_VERSION`, `SONA_RELEASE_SEQUENCE` (`CMakeLists.txt`), `version-string` (`vcpkg.json`) ve
   `SOURCE_CODE.md` sürüm etiketini güncelleyin; commit, eşitle, public commit, push.
2. Public depoda çalışma ağacı temizken: `git tag v<V>; git push origin v<V>`.
3. Yine public depoda paketleyin ve imzalayın (depo adresi kendiliğinden gelir):

   ```powershell
   .\scripts\prepare-release.ps1 -Version <V> -Sequence <S> -PubKeys C:\Sona-Signing\sona.pub `
     -KeyFile C:\Sona-Signing\sona-2026.sonakey -KeyId sona-2026 `
     -NotesTr <notlar.tr.txt> -NotesEn <notlar.en.txt> -BuildDir C:\sona-release-<V> -OutDir C:\sona-yayin\<V>
   ```

4. Kaynak arşivlerini **aynı public commit'ten ve aynı paketten** üretin (vcpkg HEAD baseline'da olmalı):

   ```powershell
   python tools\make_source_bundle.py --package C:\sona-release-<V>\dist\Sona --qt-src <Qt arşivleri> `
     --extra <rnnoise ve miniz arşivleri> --miniaudio C:\sona-release-<V>\_deps\miniaudio-src `
     --write --out C:\sona-yayin\<V>-kaynak
   ```

   Çıktı düz yapıdadır (yaklaşık 140 MB; dosya başına 2 GiB sınırının çok altında).
5. Betiğin yazdırdığı `gh release create ... --draft --verify-tag` komutunu çalıştırın; kaynak arşivlerini
   `gh release upload v<V> <dosyalar> --repo teo46ai/Sona` ile **taslağa** ekleyin.
6. Taslaktaki her dosyayı indirip özetini doğrulayın; kaynak arşivleri eksiksiz olmalı.
7. `gh release edit v<V> --repo teo46ai/Sona --draft=false`.

**Release değişmezliği açık:** yayımlanan asset değiştirilemez (`--clobber` yok), etiket yeniden kullanılmaz.
Hatalı yayın = yeni sürüm ve daha yüksek sıra. Aynı sürüm numarasıyla farklı ikili yayımlanmaz.

Depo **private** olduğu sürece istemcinin anonim istekleri başarısız olur (404); güncelleme ancak depo public
olduktan sonra çalışır. İstemciye token gömülmez.

## İmzalama anahtarları (bir kez, siz çalıştırın)

```powershell
cd C:\Sona-Public
pip install cryptography
New-Item -ItemType Directory C:\Sona-Signing
python tools\update_release.py keygen --out C:\Sona-Signing\sona-2026.sonakey --id sona-2026 | Add-Content C:\Sona-Signing\sona.pub -Encoding ascii
python tools\update_release.py keygen --out C:\Sona-Signing\sona-yedek.sonakey --id sona-yedek | Add-Content C:\Sona-Signing\sona.pub -Encoding ascii
Get-Content C:\Sona-Signing\sona.pub     # tam iki satır: <kimlik> <128 onaltılık>
```

Sonra `sona-yedek.sonakey` dosyasını **ayrı bir çevrimdışı ortama taşıyın** (bu klasörde bırakmayın). İki özel
anahtarı birlikte saklamayın; OneDrive, herhangi bir depo, GitHub Secrets ve dağıtım klasörlerine koymayın.
`sona.pub` gizli değildir; `-PubKeys` ile derlemeye gömülür. Rotasyon ve ele geçirilme sınırları:
[`RELEASE_SIGNING_GUIDE.md`](RELEASE_SIGNING_GUIDE.md).
