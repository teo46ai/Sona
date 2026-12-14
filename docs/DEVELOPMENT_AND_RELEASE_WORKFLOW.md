# Günlük geliştirme ve yayın rehberi

İki klasör vardır:

| Klasör | Görev |
|---|---|
| Özel depo (mevcut geliştirme deposu) | Bütün geliştirme. Geçmişi **hiçbir yere gönderilmez**. |
| `C:\Sona-Public-Clean` | Temiz yayın deposu; `origin` = <https://github.com/teo46ai/Sona.git>. Kod burada elle değiştirilmez. |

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
cd C:\Sona-Public-Clean
git status; git diff --stat; git diff
git add -A
git commit -s -m "<mesaj>"
git push
```

Eşitleme yalnız HEAD'deki onaylı dosyaları taşır. Commit edilmemiş değişiklik aktarılmaz. Public depoda elle
yapılmış bir değişiklikle (ör. GitHub'da birleştirilen bir PR) çakışırsa hiçbir şey yazmadan durur: değişikliği
önce özel depoya alın, commit edin, yeniden çalıştırın. Önceki eşitlemede olmayan dosyalar silinmez.

## Resmî depo ve emekli edilen klasör

Resmî kaynak deposu 2026-12-14'ten beri `C:\Sona-Public-Clean`'dir (`origin` aynı: `teo46ai/Sona`); ilk commit `b61c1da`
push edildi. Eski `C:\Sona-Public` klasörü **kullanılmaz**: önceki public geçmişi taşır, oradan push etmek onu geri
getirir. Koruma: `tools/public_sync.py` o geçmişi taşıyan hedefi reddeder; eski klonda push adresi kapalıdır ve
`pre-push` kancası push'u durdurur (`--no-verify` kancayı atlar, kullanmayın). Başka bir bilgisayarda yayın klasörü
gerekiyorsa `git clone https://github.com/teo46ai/Sona.git C:\Sona-Public-Clean` ile alın, yerel `user.name` ve
GitHub noreply `user.email` ayarlayın.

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
3. Yine public depoda paketleyin ve imzalayın (depo adresi kendiliğinden gelir). Betik, çalışma ağacı temiz ve
   `HEAD` `v<V>` etiketli değilse durur; parolayı kendisi sorar:

   ```powershell
   .\scripts\prepare-release.ps1 -Version <V> -Sequence <S> -PubKeys C:\Sona-Signing\sona.pub `
     -KeyFile C:\Sona-Signing\sona-2026.sonakey -KeyId sona-2026 `
     -NotesTr <notlar.tr.txt> -NotesEn <notlar.en.txt> -BuildDir C:\sona-release-<V> -OutDir C:\sona-yayin\<V> `
     -QtSources <Qt kaynak arşivleri> -ExtraSources <rnnoise ve miniz arşivleri>
   ```

   Çıktı: imzalı ZIP, manifest ve imza, sunucu kaynak arşivi, karşılık gelen kaynaklar, SBOM, `SHA256SUMS.txt`,
   `RELEASE-READINESS.txt` (yerel rapor, yüklenmez), `symbols\` (yüklenmez).
4. Betiğin yazdırdığı `gh release create ... --draft --verify-tag` komutunu çalıştırın (tüm dosyaları içerir).
5. Taslaktaki her dosyayı indirip `SHA256SUMS.txt` ile doğrulayın.
6. `gh release edit v<V> --repo teo46ai/Sona --draft=false`.

**Release değişmezliği açık:** yayımlanan asset değiştirilemez (`--clobber` yok), etiket yeniden kullanılmaz.
Hatalı yayın = yeni sürüm ve daha yüksek sıra. Aynı sürüm numarasıyla farklı ikili yayımlanmaz.

Depo public'tir; istemci anonim istek yapar ve ona token gömülmez. Henüz release yok: bu durumda denetim
"güncelleme yok" sonucunu verir.

## İmzalama anahtarları (bir kez, siz çalıştırın)

```powershell
cd C:\Sona-Public-Clean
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
