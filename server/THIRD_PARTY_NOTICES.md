# Sunucu üçüncü taraf bildirimleri

Sona sunucusu **AGPL-3.0-or-later** (`server/`), ortak protokol kodu **MIT** (`common/`) lisanslıdır ve yalnız
kaynak olarak dağıtılır. Aşağıdakiler sunucu derlemesine katılır:

| Bileşen | Sürüm | Lisans | Nereden |
|---|---|---|---|
| SQLite amalgamation | 3.54.1 | Public domain | arşivde: `third_party/sqlite/` |
| Asio (standalone, başlık) | sistem paketi `libasio-dev` (geliştirmede 1.30.2) | BSL-1.0 | dağıtım paket yöneticisi |
| OpenSSL | sistem paketi `libssl-dev` (geliştirmede 3.5.5) | Apache-2.0 | dağıtım paket yöneticisi |

Asio ve OpenSSL arşive **konmaz**. LibreOffice ve Poppler `pdftoppm` ayrı süreç olarak çalıştırılır; operatör kurar,
Sona ile dağıtılmaz. Ubuntu 22.04'teki sistem sürümleri doğrulanmadı.

LibreOffice ve Poppler yalnız isteğe bağlı sunum özelliğiyle (`SONA_ENABLE_PRESENTATION`) kullanılır; varsayılan kurulumda yoktur.

AGPL §13: sunucuyu değiştirip ağ üzerinden başkalarına kullandırıyorsanız, değiştirilmiş kaynağı o kullanıcılara sunmalısınız.
