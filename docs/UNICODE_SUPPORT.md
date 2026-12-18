# Unicode, RTL ve IME (it. 21.1)

Protokol değişmedi (v5): metin tel üzerinde UTF-8, sınırlar **bayt**; arayüzde QString (UTF-16).
Görünen karakter sayısı bunların ikisi de değildir: kesme işlemleri grapheme cluster sınırında yapılır
(`client/src/app/TextUtil.h`).

## Yapılanlar

| Konu | Davranış |
|---|---|
| Uzun sohbet metni | 2.14.1'den beri bölünmez: tek mesaj, ≤ 262 144 UTF-8 bayt; bayt sınırı kod noktasında kesilmez (sunucu yalnız eski istemciler için kısaltır) |
| Bildirim/DM özeti, arama alıntısı, avatar harfi | grapheme sınırında (emoji dizisi, bayrak, birleşik işaret bölünmez) |
| Arama (sohbet, hızlı geçiş, bahsetme, ayarlar, dil seçici) | NFD + casefold + İ/ı→i + ß→ss. Yalnız arama; adlar ve anahtarlar değiştirilmez |
| Kaydedilen dosya adı | yön denetim karakterleri (U+202E vb.) temizlenir; ZWJ korunur |
| IME | birleştirme (`inputMethodComposing`) sürerken Enter/Tab mesaj göndermez, öneri seçmez |
| RTL (ar, fa, ur, he) | `LayoutMirroring` + uygulama yerleşim yönü. Video, görseller, Canvas grafikleri aynalanmaz; adres/parola alanları soldan sağa. Metin ters çevrilmez, bidi Qt'nindir |

## Kimlik politikası (it. 21.2)

`server/src/IdentityPolicy.h`. Yalnız **yeni** hesap, yeni/değişen oda adı ve değişen sunucu adı denetlenir; kayıtlı
hesaplar, anahtarları (ASCII küçük harf), cihaz bağı ve girişleri değişmez; hiçbir ad normalize edilip saklanmaz.
Sohbet ve DM metnine uygulanmaz. Protokol ve sürüm değişmedi (ret, mevcut `AuthResult`/`Error` metniyle).

- Reddedilen: yön denetimleri (U+061C, U+200E/F, U+202A–E, U+2066–9), sıfır genişlikli ve görünmez karakterler,
  ASCII dışı boşluklar (CJK adları arasındaki U+3000 hariç), özel kullanım alanı, bozuk UTF-8.
- Bağlama göre kabul: ZWNJ/ZWJ (Arap/Hint yazıları, emoji dizileri; Latin/Kiril/Yunan komşuluğunda ret),
  varyasyon seçicileri, 🏴 etiket dizisi.
- Benzerlik: yeni ad, kayıtlı adlarla NFD + Unicode küçük harf + sınırlı Kiril/Yunan/tam genişlik eşlemesi
  üzerinden karşılaştırılır (`UnicodeTables.h`, `tools/gen_unicode_fold.py`, Unicode 15.0). Yazı sistemi yasaklanmaz.
- Yönetici adları zaten yalnız ASCII `[A-Za-z0-9._-]`.

**Açık:** eski (kayıtlı) sorunlu adlar olduğu gibi gösterilir; benzerlik eşlemesi tam UTS #39 değildir (ör. `l`/`I`,
`0`/`O` ayrılmaz); karışık yazı sistemli adlar kayıtlı bir ada benzemiyorsa kabul edilir; yeni kural sunucu
güncellenene kadar etkin değildir.

## Dosya adı ve teknik tanımlayıcı görüntüsü (it. 21.2)

Gerçek ad ve dosya yolu değişmez. `textutil::displayFileName`: yön denetimi/görünmez karakter `⟨U+202E⟩` olarak
görünür, boşluk dizisi teke iner, ad LTR yalıtımlanır (uzantı RTL arayüzde de sonda). Dosya kartı, görsel
görüntüleyici, silme onayı, DM bildirimi ve güvenlik uyarısında kullanılır. Kaydetme adı `safeLocalFileName` (it. 19)
ile temizlenmeye devam eder. Bağlantı ipucu URL'si, sunucu adresi ve kayıtlı sunucu `host:port` LTR yalıtımlıdır.

## Doğrulama sınırı

`test_i18n_unicode`: 30 dil + Ermeni, Gürcü, Tamil, Telugu, Guceratça, Amhar, Khmer, Lao, Myanmar, Seylan, Gurmukhi,
Kannada, Malayalam, ek düzlem ve emoji örnekleri için eksik glif yok; Arapça bağlamsal biçim, Devanagari ve Bengal bitişmeleri
biçimleniyor. Bu, görsel doğruluğun ana dili okuyan biri tarafından onaylandığı anlamına **gelmez**. Gerçek Japonca,
Çince, Korece, Hintçe IME ve dead-key girişi **fiziksel olarak denenmedi** (yalnız sentetik `QInputMethodEvent`).
Renkli emoji çizimi ekran üzerinde doğrulanmadı.
