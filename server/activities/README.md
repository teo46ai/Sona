# Sona etkinlikleri

Buradaki her alt klasör bir etkinlik paketidir (`activity.conf` + `main.qml` + diğer dosyalar).
`server/install.sh` bunları sunucudaki `/var/lib/telsiz/activities/` klasörüne kopyalar; yalnız bu paketleri
günceller, senin yüklediklerine dokunmaz (değiştireceksen kendi adınla yükle).

| Klasör | Gösterdiği |
|---|---|
| `cizim` | Ortak beyaz tahta: Canvas, yüksek frekanslı olay akışı, sonradan katılana geçmiş gönderme |

Varsayılan olarak yalnız `cizim` sunulur (`server.conf` → `activities_allow = cizim`). Geliştirme için
`activities_allow = *`. Sunum inceleme artık isteğe bağlıdır: `server/optional/presentation/`,
`sudo SONA_ENABLE_PRESENTATION=1 bash server/install.sh`. Eski kurulumdaki etkinlik klasörleri ve verileri
silinmez.

**Yeni etkinlik yazmak, test etmek ve sunucuya yüklemek için:** proje kökündeki
[`ETKINLIK-KILAVUZU.md`](../../ETKINLIK-KILAVUZU.md).
