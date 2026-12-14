# Uluslararası dil desteği (it. 21.1)

## Diller

30 arayüz dili + "Sistem dili": tr, en, de, fr, es, it, pt_BR, pt_PT, nl, ru, uk, pl, cs, ro, sv, el, zh_CN, zh_TW,
ja, ko, hi, bn, ur, ar, fa, he, id, vi, th, az. Güncel dil başına sayılar: `docs/i18n_progress.json`
(`python tools/i18n_bulk.py status`).

**Kalite durumu:** tr kaynak dildir. en iterasyon 21'den gelir (yeni girdiler eklendi). Diğer 28 katalog yapay zekâ
ile üretildi; **hiçbiri ana dili okuyan biri ya da profesyonel çevirmen tarafından incelenmedi**. Otomatik denetim
yalnız yapıyı doğrular (yer tutucu, çoğul biçim sayısı, etiket, boşluk, eksik girdi), anlamı doğrulamaz.
it, pt_BR ve nl daha küçük bir modelle üretildi; inceleme önceliği bu dillerdedir.

## Seçim

- `ui/language`: `system` ya da katalog kodu. Kayıtlı tr/en tercihi korunur.
- Sistem yereli eşleştirme (`LanguageManager::match`): yazı sistemi bölgeden önce (zh-Hant → zh_TW), pt-BR/pt →
  pt_BR, diğer pt → pt_PT, az-Cyrl → eşleşmez, hiçbiri → en.
- Seçici (`LanguagePicker.qml`): tek veri modeli, dilin kendi adı + arayüz dilindeki adı, ad/kod araması, klavye.
  Bayrak yok.
- Dil çalışırken değişir; yalnız etkin dilin `.qm` dosyası (ve varsa Qt `qtbase`) yüklüdür.

## Qt kendi metinleri

`qtbase_*.qm` yalnız Qt 6.8.3'ün sağladığı diller için gömülüdür; sv, el, ro, hi, bn, ur, id, vi, th, az, pt_PT için
Qt kataloğu yoktur. Dosya seçiciler işletim sisteminin dilindedir.

## Sınırlar

- Sunucunun gönderdiği serbest metinler (ret nedenleri, yönetici yanıtları, rol adları, denetim kaydı) Türkçedir;
  yapılandırılmış kod protokol değişikliği ister.
- Yerleşik etkinlik QML'i çevrilir; güncel `server/activities` dosyaları sunucuya kurulmadıkça ad/açıklama dışında
  davranış sunucudaki sürüme bağlıdır. Üçüncü taraf eklentiler çevrilmez.
- Çalışırken dil değişiminde önceden üretilmiş bildirim/durum satırları bir sonraki olaya kadar eski dilde kalır.
- RTL'de yönlü simgeler (ok, gönder) aynalanmaz.
- Yerleşim yalnız temsilî dillerde denetlendi; uzun metinler dar alanlarda kırpılabilir.
