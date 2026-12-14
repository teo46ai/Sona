# Font mimarisi (it. 21.1)

Tek merkez: `client/src/app/Fonts.{h,cpp}`. Font internetten indirilmez; zamanlayıcı/iş parçacığı yoktur.

## Zincir

1. Arayüz yazı tipi: Windows'ta Segoe UI (Sona varsayılanı); Linux'ta sistem varsayılanı.
2. Yazı sistemine göre işletim sistemi fontu (`QFontDatabase::setApplicationFallbackFontFamilies`, Qt ≥ 6.8):
   Nirmala UI (Hint yazıları), Leelawadee UI (Tay, Lao, Khmer), Ebrima (Amhar), Myanmar Text, Malgun Gothic,
   Yu Gothic UI, Microsoft YaHei/JhengHei UI. Linux'ta Noto aile adları.
3. Paketteki Noto (`fonts/`): yalnız yukarıdaki çekirdek Windows ailelerinden biri yoksa (Linux'ta her zaman),
   ya da kullanıcı "Noto Sans" seçince / yazı tipi listesi ilk açıldığında kaydedilir.
4. Qt'nin ve işletim sisteminin kendi yedeklemesi.

Seçim arayüz diline değil metnin yazı sistemine göredir. İstisna **Han** karakterleri: glif biçimi arayüz diline göre
sıralanır (ja, ko, zh_TW; diğerlerinde zh_CN). Sınır: mesaj başına dil bilgisi yoktur; Türkçe arayüzde yalnız
kanjiden oluşan Japonca bir ileti Çince biçimlerle çizilebilir. Kana/hangul içeren metin kendi fontunu kullanır.
Qt < 6.8'de (eski Linux dağıtımı) betik bazlı sıralama yapılmaz.

## Paketteki dosyalar

Kaynak: <https://github.com/notofonts/notofonts.github.io> commit `fbab6074e9180e36793d923a51d5adcb3549af77`,
yol `fonts/<aile>/hinted/ttf/`. Lisans SIL OFL 1.1 (`licenses/Noto-OFL-1.1.txt`), telif: The Noto Project Authors.

| Dosya | Sürüm | Bayt | SHA-256 | Yazı sistemi |
|---|---|---|---|---|
| NotoSans-Bold.ttf | 2.015 | 631484 | `1df075a380fc7cb898acf64c1f7b3b4dd780de3caa860178bf929de35817a913` | Latin, Kiril, Yunan |
| NotoSans-Regular.ttf | 2.015 | 621572 | `478c558ea716033cd60c03438f628dfa75694dcf6b5f6d505a2f05fd2b4f3823` | Latin, Kiril, Yunan |
| NotoSansArabic-Bold.ttf | 2.013 | 261460 | `4e5462d2e8be880317b9f49b5b2da109ddb6a3563d91cc604b67f3535832a555` | Arap |
| NotoSansArabic-Regular.ttf | 2.013 | 234892 | `bdff3e5659d67e67def05b33f749683b9376ae819d65d3dd62ac4640b3aaef48` | Arap |
| NotoSansBengali-Bold.ttf | 3.011 | 144828 | `923c6a4c2eb618a57ed83f4bca855b4f5287b87906a4d9df40a2ffa8ebd8c2e8` | Bengal |
| NotoSansBengali-Regular.ttf | 3.011 | 143072 | `b55c62ee531e3214da6c0701daecea89a52ba42db7d8206b92e6b51f397a3193` | Bengal |
| NotoSansDevanagari-Bold.ttf | 2.007 | 250176 | `6a09c8d797cfc803d32cdc731e809424d74cbaff59f503de34ade421a08e5bc2` | Devanagari |
| NotoSansDevanagari-Regular.ttf | 2.007 | 243520 | `4e3c66638958c3e2ab5d37f47a8deb89fffeb7be9985c665a519bbc7ba762313` | Devanagari |
| NotoSansHebrew-Bold.ttf | 3.001 | 26860 | `da9226e886c245a7e11673c24dec82bded64d8574c1e1f03983bf89297d2aaa8` | İbrani |
| NotoSansHebrew-Regular.ttf | 3.001 | 26860 | `cdefaf8efd47045f6820928eba84db5bed7557539328952b5f828315485e02ee` | İbrani |
| NotoSansThai-Bold.ttf | 2.002 | 37824 | `2ac6c6e8a478e23b15f76e4894af1fa2210f8f350e4e6e54aad530bec03efbfb` | Tay |
| NotoSansThai-Regular.ttf | 2.002 | 37780 | `61cf814eec46b294d6ea4401ac295d0cecd5207bd2331dcc5a15e7301d30ee44` | Tay |
| NotoSansGujarati-Bold.ttf | 2.106 | 201032 | `7c1da9cad53f83804a330bad413b015987f4b6520da54263b0e39b7b8736525b` | Guceratça |
| NotoSansGujarati-Regular.ttf | 2.106 | 200704 | `9b5a7aaeeb649a2e75a49d8b006a1f87db1b61c0df3b001609f4e0725d88dbf6` | Guceratça |
| NotoSansTamil-Bold.ttf | 2.004 | 77176 | `683682d585698b8b44da066d4903762d8aaa471bdffb919ac869753689ba3950` | Tamil |
| NotoSansTamil-Regular.ttf | 2.004 | 73992 | `3c0a186feb3c63c7f6d63e1511dcdc144e745ae09b98e217c83f3e317974f6f9` | Tamil |
| NotoSansTelugu-Bold.ttf | 2.005 | 243412 | `ec98c4f82abfe52ebe00be298d39c469deb86cf027929987759ba1eab361fbb4` | Telugu |
| NotoSansTelugu-Regular.ttf | 2.005 | 235176 | `b274780b69d1d23fe84b55e809a152cb2ac5306d33864b1f87622f6971871aae` | Telugu |

Toplam 3691820 bayt (3.52 MiB).

## Değerlendirilip pakete alınmayanlar

| Aile | Gerekçe |
|---|---|
| Noto Sans CJK SC/TC/JP/KR | dil başına on MiB ölçeğinde; Windows'un YaHei/JhengHei/Yu Gothic/Malgun fontları kullanılır |
| Noto Nastaliq Urdu | çok yüksek satır yüksekliği sabit ölçülü arayüzü bozar; Urduca nesih (Segoe UI) ile gösterilir |
| Noto Color Emoji | ≈10 MiB; Qt 6.8.3'te uygulama emoji yedeği API'si yok (6.9'da geldi) ve renkli çizim doğrulanmadı. Windows'ta Segoe UI Emoji |
| Noto Sans Symbols 2, Math | Windows'ta Segoe UI Symbol / Cambria Math aynı kapsamı verir |

Windows fontları (Segoe UI, Segoe UI Emoji, YaHei, Yu Gothic …) **yalnız sistemden kullanılır, pakete kopyalanmaz**.
Genişletilmiş çevrimdışı font paketi yapılmadı; ileride yapılırsa imzalı güncelleme paketinin parçası olmalıdır.

## Yazı sistemi kapsamı (it. 21.2)

| Yazı sistemi | Windows 10/11 sistem fontu | Paketteki yedek |
|---|---|---|
| Tamil, Telugu, Guceratça | Nirmala UI | Noto (21.2) |
| Malayalam, Kannada, Gurmukhi, Seylan | Nirmala UI | yok |
| Khmer, Lao | Leelawadee UI | yok |
| Myanmar | Myanmar Text | yok |
| Amhar (Ethiopic) | Ebrima | yok |
| Gürcü, Ermeni | Segoe UI | yok |

Yerel Windows çizim motorunda (pencere açmadan `QImage`'a çizim, `test_i18n_unicode . örnek.png`) tümü glifli
çizildi; **fiziksel ekranda ve ana dil okuyanla doğrulanmadı**. Offscreen (FreeType) görüntülerindeki Tamil/Telugu/
Guceratça kutuları bu arka uca özgüdür. Linux'ta "paketteki yedek yok" satırları dağıtımın Noto paketine bağlıdır.
Paketteki yedek yalnız Segoe UI/Nirmala UI/Leelawadee UI eksikse (Linux'ta her zaman) kaydedilir.

## Ayarlar

| Anahtar | Değer | Uygulanma |
|---|---|---|
| `ui/fontFamily` | "" Sona varsayılanı, `system`, aile adı; yüklü değilse varsayılana döner | yeniden başlatınca |
| `ui/fontScale` | 90–120 | hemen (Theme boyutları) |
| `ui/chatFont` | "" arayüz ile aynı, `system`, `noto`, `mono` | hemen |
| `ui/chatFontSize` | 12–20 | hemen |

Sınır: QML'de sabit `font.pixelSize` yazılmış az sayıdaki öğe ölçeklenmez. `contextFontMerging` kullanılmadı.

**Han sırası ve çalışırken dil değişimi:** Qt yedek listesini yazı tipi motoruyla önbelleğe alır; açılıştaki dil
doğru sırayı alır, sonradan değiştirilen dilin Han sırası yeniden başlatınca etki eder.
