# Ses Varlıkları (İterasyon 24.1)

`sounds/` yalnız Sona'ya özgü 10 sentez sesini içerir (**CC0-1.0**). Lisansı doğrulanamayan 42 eski dosya kaldırıldı
(yalnız özel Git geçmişinde durur; temiz depoya aktarılmaz).

- Üretim: `python tools/generate_sona_sounds.py --out sounds` (yalnız Python standart kütüphanesi; üçüncü taraf örnek
  yok, rastgelelik yok; betik MIT). Özet ve ölçümler: `sounds/MANIFEST.json`.
- Dosyalar: `Message`, `Stream`, `User joined` (üç varsayılan yuva; `wav:` kimlikleri değişmedi), `User left`, `Mute`,
  `Unmute`, `Direct Message`, `Stream Ended`, `Reconnected`, `Error` (seçicide görünür; ayrı olay yuvaları yok).
- Kaldırılmış bir sesi seçmiş kullanıcı: `AppController::soundForSlot` yuvanın varsayılanına düşer; ayar silinmez,
  diğer tercihler değişmez. Denetim: `test_sound_assets` (ses aygıtı açılmaz).
- Gerçek hoparlörde dinleme yapılmadı; sahip adayları onayladı.
