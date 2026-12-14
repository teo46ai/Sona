# Güncelleme işlemi, geri alma ve elle kurtarma

## İşlem modeli

Çok dosyalı kurulum Windows'ta atomik değildir; bu yüzden journal'lı ve geri alınabilirdir.
`<kurulum>\.sona-update\journal.json` her geçişte atomik yazılır:

`PREPARED → BACKUP → INSTALL → AWAIT_HEALTH → COMMITTED` ya da `→ ROLLING_BACK → ROLLED_BACK` (3 denemede
olmazsa `FAILED`).

1. Ön denetim: kullanıcıya ait dosyayla çakışma, junction, kilitli/salt okunur dosya → hiç taşıma yapılmadan vazgeç.
2. Eski listedeki dosyalar `backup\`'a taşınır (`Sona.exe` en son).
3. Yeni dosyalar `new\`'den yerine taşınır (`Sona.exe` en son).
4. Yeni Sona `--update-health=<jeton>` ile başlatılır. Olay döngüsü 5 sn çalışınca (ya da kullanıcı normal yoldan
   kapatınca) `health-<jeton>.ok` yazar.
5. 90 sn'de onay yoksa ya da süreç erken çıkarsa: **yalnız güncelleyicinin kendi başlattığı** süreç sonlandırılır,
   eski dosyalar geri konur, eski Sona `--update-rolledback=<sıra>` ile açılır.

Yalnız `sona-files.json`'da adı geçen dosyalar değiştirilir; kullanıcının kurulum klasörüne koyduğu dosyalar ve
`%APPDATA%\Telsiz` (ayarlar) hiç açılmaz/silinmez.

## Kendiliğinden kurtarma

- Kurulum sürerken `HKCU\…\RunOnce\SonaUpdateRecover` kayıtlıdır: elektrik kesilirse sonraki oturum açılışında
  `run\SonaUpdater.exe --recover` çalışır. Sonunda kayıt silinir.
- Sona elle açılır ve journal yarım ise güncelleyiciyi `--recover --relaunch` ile başlatıp çıkar.
- Geri alma yinelenebilir (yarıda kesilirse tekrar çalıştırılır).

## Elle kurtarma

`Sona.exe` açılmıyorsa (kurulum klasöründe):

```powershell
.\.sona-update\run\SonaUpdater.exe --recover --staging "$PWD\.sona-update"
```

Bu da olmazsa: `.sona-update\backup\` içindeki dosyaları aynı göreli yollarıyla kurulum klasörüne geri kopyala, ya da
paketi yeniden indirip klasöre aç (ayarlar `%APPDATA%\Telsiz`'de olduğundan korunur). Ayrıntı:
`.sona-update\updater.log`.

## Doğrulanan / doğrulanmayan

`update_updater` testi: kurulum, çökme ve sağlık zaman aşımında geri alma, farklı taşıma adımlarında süreç
öldürme + `--recover`, geri alma sırasında kesinti. **Gerçek elektrik kesintisi, RunOnce girdisi, virüs tarayıcı
kilitleri ve hata ileti kutularının görünümü doğrulanmadı.**
