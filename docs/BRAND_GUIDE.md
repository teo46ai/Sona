# Sona marka rehberi

## Adlar

| Ad | Kullanım |
|---|---|
| **Sona** | ürün adı; her dilde aynı, çevrilmez |
| **Sona Project** | proje adı / Windows yayıncı alanı; şirket ya da tescilli marka değildir |
| **Sona Server**, **Sona Updater**, **Sona Admin**, **Sona Activity SDK** | bileşen adları |
| `Sona.Desktop` | Windows uygulama kimliği (24.5); onaysız değiştirilmez |
| Telsiz | eski kod adı; yalnız aşağıdaki teknik kimliklerde kalır |

İletişim: sona.opensource@gmail.com

Değiştirilmeyecek teknik adlar (değişmeleri güncellemeyi ve kullanıcı verisini bozar): `telsiz-server`,
`telsiz.service`, `/etc/telsiz`, `/var/lib/telsiz`, QSettings `Telsiz/Telsiz.ini`, QML modülü `Telsiz`, CMake
hedefi `telsiz`, `TELSIZ_*` ortam değişkenleri, SecureStore
entropi dizesi `Telsiz/v1/server-password`, cihaz kimliği öneki `telsiz-device-v1`, iş parçacığı adları.

Geçiş notu: eski kimlikle görev çubuğuna sabitlenmiş kısayol ayrı simge gösterebilir; bir kez yeniden
sabitleyin.

## Renk

Kaynak: `client/qml/Theme.qml` (sabit renk yazılmaz).

- Vurgu (varsayılan, mor): `#7c5cff` (üzerine gelme `#9178ff`, basılı `#6a4af0`).
- Koyu tema (varsayılan) yüzeyleri: `#0b0d12`, `#11141b`, `#161921`, `#1d212b`, `#262b37`; metin `#e9ebf1`.
- Açık tema yüzeyleri: `#e3e5ea`, `#eef0f3`, `#ffffff`; metin `#15171c`.
- Diğer temalar: Lacivert, Siyah (OLED), Grafit. Vurgu seçenekleri: mor, mavi, turkuaz, yeşil, turuncu, pembe, kırmızı.
- Durum: başarı `#2fd27a`, tehlike `#ff4d5e`, uyarı `#ffb020`, canlı `#ff3b4f` (koyu tema değerleri).

## Tipografi

Windows'ta arayüz yazı tipi Segoe UI; emoji Segoe UI Emoji. Ölçek (px): 9, 10, 11, 12, 13, 14, 15, 18, 26
(`Theme.font*`). Köşe yarıçapı: 4, 6, 8, 12.

## Logo ve simgeler

- Uygulama simgesi `client/assets/sona.png` / `sona.ico`: başlık çubuğu, giriş ekranı, pencere ve tepsi.
  Tepside durum noktası eklenir (yeşil: seste, kırmızı: susturulmuş).
- Kurallar: oranı bozma, yeniden renklendirme, gölge/efekt ekleme yok; çevresinde simge genişliğinin en az 1/8'i
  boşluk; 16 px altında kullanma.
- **Kaynak kaydı yok:** mevcut PNG/ICO dosyalarının üreticisi ve lisansı kayıtlı değildir. Sahipliği doğrulanana
  kadar dağıtıma uygun sayılmaz (yayın engeli).
- Arayüz çizgi simgeleri `client/src/app/ImageProviders.cpp` içindedir: 24×24 ızgara, çizgi, yuvarlak uç. Kökeni
  doğrulanmadı; bkz. `ICON_SET_PROPOSAL.md`.

## Terminoloji

`LOCALIZATION_GUIDE.md` sözlüğü geçerlidir. Cümle düzeni: İngilizcede yalnız ilk harf büyük ("Admin panel").

## Sesler

Mevcut `sounds/` dosyaları ve `sounds-candidates/` adayları için `SOUND_ASSETS.md`. Aday sesler onaylanmadı;
dosya adları ve ayar kimlikleri dil değişse de aynı kalır.
