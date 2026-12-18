# Sona 2.14.1 — release notes / sürüm notları

## English

**Long messages and code sharing**
- A message is now one message: up to 256 KiB (262144 bytes) of UTF-8 text, any number of lines (a 1000-line script is fine).
  Nothing is split automatically, trimmed or silently cut. Indentation, tabs, blank lines, trailing spaces and Unicode are kept exactly.
  Only CRLF/CR line breaks become LF.
- Fenced code blocks (``` and an optional language): monospace, line count, "Copy code" (the exact code, without the fences),
  collapse/expand (20-line preview), horizontal scroll or wrapping, light syntax colors (Python, C/C++, Rust, JavaScript/TypeScript,
  PowerShell, Bash, JSON, YAML). "Copy message" copies the original text. Code is only text: it is never run or interpreted.
- Composer: shows the size near the limit, keeps your draft if sending fails, and has a "format as code block" button.
- A message over the limit is refused before sending (no partial message) with a hint to send a file instead.
- Server protection: per-session and server-wide byte budgets, byte-budgeted history replies, shared buffers for broadcasts.
- Fix: a direct-message peer who is offline no longer shows a green dot until you click the conversation.

**Compatibility** (protocol v5 is unchanged)
- New client + new server: long messages. New client + old server: the 4000-byte limit stays and the app says the server does not support
  longer messages (it never splits). Old client + new server: a long message appears as one shortened entry with a notice.
- The desktop updater updates the Windows app only. **A self-hosted server must be updated by hand** (see `KURULUM.md`,
  "Sunucu 2.14.1'e elle güncelleme"): your configuration, TLS certificates, server password, admin accounts, SQLite/file storage, history
  and service settings are kept.

## Türkçe

**Uzun mesajlar ve kod paylaşımı**
- Bir mesaj artık tek mesajdır: en fazla 256 KiB (262144 bayt) UTF-8 metin, satır sayısı sınırsız (1000 satırlık bir betik sorunsuz).
  Hiçbir şey otomatik bölünmez, kırpılmaz veya sessizce kesilmez. Girinti, sekme, boş satır, satır sonu boşlukları ve Unicode birebir korunur;
  yalnız CRLF/CR satır sonları LF olur.
- ``` ile kod blokları (isteğe bağlı dil): tek aralıklı yazı tipi, satır sayısı, "Kodu kopyala" (çitsiz, birebir kod), daralt/genişlet
  (20 satır önizleme), yatay kaydırma veya satır kaydırma, hafif sözdizimi renkleri (Python, C/C++, Rust, JavaScript/TypeScript,
  PowerShell, Bash, JSON, YAML). "Metni kopyala" özgün metni kopyalar. Kod yalnızca metindir; asla çalıştırılmaz veya yorumlanmaz.
- Yazma alanı: sınıra yaklaşınca boyut gösterilir, gönderim başarısız olursa taslak korunur, "kod bloğu olarak biçimlendir" düğmesi vardır.
- Sınırı aşan mesaj gönderilmeden reddedilir (kısmi mesaj yok), dosya olarak göndermen önerilir.
- Sunucu koruması: oturum ve sunucu geneli bayt bütçeleri, bayt bütçeli geçmiş yanıtları, yayında paylaşılan arabellekler.
- Düzeltme: çevrimdışı özel mesaj kişisi, konuşmaya tıklayana kadar yeşil görünmüyor artık.

**Uyumluluk** (protokol v5 değişmedi)
- Yeni istemci + yeni sunucu: uzun mesaj. Yeni istemci + eski sunucu: 4000 bayt sınırı kalır, uygulama sunucunun desteklemediğini söyler (bölmez).
  Eski istemci + yeni sunucu: uzun mesaj bir uyarıyla tek, kısaltılmış giriş olarak görünür.
- Masaüstü güncelleyicisi yalnız Windows uygulamasını günceller. **Kendi sunucunu elle güncellemelisin** (`KURULUM.md`,
  "Sunucu 2.14.1'e elle güncelleme"): yapılandırma, TLS sertifikaları, sunucu şifresi, yönetici hesapları, SQLite/dosya depolama, geçmiş
  ve hizmet ayarları korunur.
