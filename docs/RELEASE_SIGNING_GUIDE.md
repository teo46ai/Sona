# Güncelleme imzalama anahtarı kılavuzu

**Üretim anahtarı henüz üretilmedi.** Aşağıdaki adımları yalnız sen, kendi bilgisayarında yap.
Gereksinim: Python ve `pip install cryptography`.

## İlk kurulum (bir kez)

İki anahtar üret: birincil ve yedek. Depoların, OneDrive'ın ve dağıtım klasörlerinin **dışında**
(öneri `C:\Sona-Signing`); yedek anahtarı sonra ayrı bir çevrimdışı ortama taşı. Kopyala-çalıştır komutları:
`DEVELOPMENT_AND_RELEASE_WORKFLOW.md`.

```powershell
python tools\update_release.py keygen --out C:\Sona-Signing\sona-2026.sonakey --id sona-2026
python tools\update_release.py keygen --out C:\Sona-Signing\sona-yedek.sonakey --id sona-yedek
```

Her komut parola ister (en az 12 karakter) ve tek satır **açık** anahtar yazar. İki satırı `sona.pub` dosyasına koy:

```
sona-2026 <128 onaltılık>
sona-yedek <128 onaltılık>
```

`sona.pub` gizli değildir. `*.sonakey` ve parolası gizlidir: depoya, bulut klasörüne, sohbete koyma. Depoda
`.gitignore` `*.sonakey` ve `*.pem` içerir; `keygen` depo içine yazmayı reddeder.

## Derlemeye gömme

```powershell
.\scripts\build-windows.ps1 -UpdatePubKeys C:\Sona-Signing\sona.pub -BuildDir C:\sona-release-build
```

Depo `cmake/repository.json`'dan gelir (`-UpdateRepo` ile değiştirilir). Depo ya da anahtar boşsa o derlemede internet güncellemesi kapalıdır. `test-` önekli anahtar üretim derlemesine
alınmaz (CMake hata verir, çalışma zamanı da yok sayar).

## Rotasyon, iptal, kayıp

- **Rotasyon:** yeni açık anahtarı `sona.pub`'a ekle, sürümü **eski** anahtarla imzala. Kullanıcıların çoğu geçince
  sonraki sürümleri yeni anahtarla imzala. En çok 4 anahtar.
- **İptal:** anahtarı `sona.pub`'dan çıkaran bir sürüm yayımla (hâlâ güvenilen bir anahtarla imzalı). Güncellememiş
  istemciler eski anahtara güvenmeye devam eder; uzaktan iptal yoktur.
- **Birincil anahtar kayboldu:** yedekle imzala, yeni birincil ekle.
- **İki anahtar da kayboldu:** otomatik güncelleme zinciri biter. Yeni anahtarlı sürümü kullanıcılar elle indirir.
- **Anahtar ele geçirildi:** saldırgan ayrıca yayın asset'i sunabilmeli (GitHub hesabı ya da ağ). Önce hesabı güvene
  al (parola, 2FA, token'ları iptal), sonra anahtarı çıkaran sürümü yedekle imzala ve kullanıcıları elle güncellemeye
  çağır. Saldırganın yüksek `sequence` verdiği istemciler senin daha düşük sıralı sürümünü "replayed" sayar: düzeltme
  sürümünün sırasını yeterince yüksek seç.
