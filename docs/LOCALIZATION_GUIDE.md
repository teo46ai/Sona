# Yerelleştirme rehberi / Localization guide

## Mimari

- Kaynak dil **Türkçe**: dizeler QML'de `qsTr()`, C++'ta `tr()` / `QCoreApplication::translate()` içindedir.
- Kataloglar: `client/i18n/sona_<kod>.ts` (30 dil; `sona_tr.ts` yalnız Türkçe çoğul biçimleri).
  `qt_add_translations` bunları `.qm` yapıp uygulamaya gömer (`:/i18n/`); pakette ayrı dosya yoktur.
  Dil listesi ve kalite durumu: `docs/GLOBAL_LANGUAGE_SUPPORT.md`.
- `client/src/app/LanguageManager.{h,cpp}`: `QTranslator` kurar, `QLocale` varsayılanını ayarlar ve
  `engine.retranslate()` çağırır. Hiçbir pencere ya da model yeniden kurulmaz; bağlantı, ses, yayın, aktarım,
  yönetici oturumu ve cihaz seçimi etkilenmez. ComboBox seçimleri saklanıp geri yazılır.
- Ayar `ui/language`: `system` ya da katalog kodu. Daha önce kullanılmış profile bir kez `tr` yazılır.

## Toplu çeviri

```powershell
python tools\i18n_bulk.py status                        # docs/i18n_progress.json
python tools\i18n_bulk.py export <dil> <klasör>         # yalnız eksikler
python tools\i18n_bulk.py import <dil> <dosya.tsv>      # doğrula ve kataloğa işle
```

Yeni metin eklenince: `scripts\i18n-update.ps1`, İngilizceyi `sona_en.ts`'te tamamla, sonra diğer diller için
export/import. Yeni dil: `LanguageManager.cpp`, `TELSIZ_LANGUAGES`, `LanguagePicker.qml`,
`tools/check_translations.py` (`CATALOGS`); denetim listelerin aynı olduğunu sınar.

## Envanter ve sınıflar

| Sınıf | Örnek | İşlem |
|---|---|---|
| Arayüz metni | düğme, menü, ipucu, hata, bildirim, tepsi | çevrilir |
| Protokol / makine sabiti | ayar anahtarları, `user.kick`, tema ve ses kimlikleri, etkinlik kimlikleri | çevrilmez |
| Teknik günlük | `qWarning`, bağlantı önizleme ret nedenleri, SingleInstance günlükleri, sunucu günlüğü | çevrilmez |
| Kullanıcı içeriği | kullanıcı adı, oda adı, mesaj, dosya adı | **asla** çevrilmez |
| Ürün / marka adı | Sona, Sona Project | çevrilmez |

`python tools/check_translations.py --inventory` `tr()` dışında kalan Türkçe dizeleri listeler; liste elle
sınıflandırılır.

## Komutlar

```powershell
.\scripts\i18n-update.ps1 -BuildDir <derleme>   # lupdate + denetim
cmake --build <derleme>                         # .qm üretimi uygulama derlemesinin parçasıdır
python tools\check_translations.py              # CTest adı: i18n_catalog_check
```

Denetim: eksik/bitmemiş/boş çeviri, yer tutucu sayısı, çoğul biçim sayısı, etiket ve baş/son boşluk farkı,
İngilizcede Türkçe harf, koddaki dizenin katalogda olmaması. Dinamik kurulan metinleri doğrulamaz.

## Sözlük (TR → EN)

| Türkçe | English | Not |
|---|---|---|
| Oda | Room | her oda hem yazılı hem sesli; ayrı "voice/text channel" kavramı yoktur |
| Ses odası | Voice room | |
| Özel mesaj | Direct message | |
| Mikrofonu kapat | Mute microphone | |
| Sağırlaştır | Deafen | |
| Ekran paylaşımı / Ekran paylaş | Screen sharing / Share screen | |
| Yayın / Yayını durdur | Stream / Stop streaming | |
| Yayını izle | Watch stream | |
| Yeniden bağlanıyor | Reconnecting | |
| Yönetici paneli | Admin panel | |
| Eklenti | Plugin | etkinlik paketi |
| Etkinlik | Activity | |
| Sunum İnceleme | Presentation review | |
| Rahatsız etme | Do not disturb | |
| Bas-konuş | Push-to-talk | |
| Ses etkinliği | Voice activity | |
| Sunucudan çıkar | Kick from server | |

## Kurallar

- Yer tutucuları (`%1`, `%n`) ve biçim etiketlerini koruyun; baş/son boşluk kaynakla aynı olmalı.
- Sayıya bağlı metinlerde `qsTr("%n kişi", "", n)`.
- Ekrana gösterilen tarih/sayı/boyut `QLocale()` / `Qt.locale()` ile; protokol, günlük ve dosya adı tarihleri
  yerele bağlanmaz.
- Sunucudan gelen değerleri serbest metin eşleştirerek çevirmeyin. Sabit kimlik varsa kimlikten çevirin
  (örnek: `AdminSettingsPage.qml` ayar anahtarları).

## Sınırlar (çalışırken dil değişimi)

- Önceden üretilmiş metinler (görünen bildirim balonu, durum/hata satırı, sistem mesajı) bir sonraki olaya kadar
  eski dilde kalır.
- Sunucunun gönderdiği serbest metinler (ret nedenleri, yönetici yanıtları, denetim kaydı, rol adları) Türkçedir.
  Çözüm protokole yapılandırılmış hata kodu eklemeyi gerektirir (bu iterasyonda yapılmadı).
- Yerleşik etkinlikler (`server/activities/cizim`, `sunum`) `qsTr` ile uygulamanın kataloglarından çevrilir.
- Tepsi menüsü offscreen testte oluşmadığından dil değişimi görsel olarak doğrulanmadı.
