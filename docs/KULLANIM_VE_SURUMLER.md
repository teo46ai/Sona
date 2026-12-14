# Sona — Sesli Sohbet ve Ekran Paylaşımı

> Eski kök README: sürüm sürüm kullanım notları (2.0–2.12). Güncel giriş sayfası: [`../README.tr.md`](../README.tr.md). Derleme için [`BUILD_AND_TEST.md`](BUILD_AND_TEST.md) esas alınır.

> **Adım adım kurulum (Windows .exe + Ubuntu sunucu): [KURULUM.md](../KURULUM.md)**

C++20 + Qt 6 Quick ile yazılmış, Discord benzeri yüksek performanslı sesli sohbet ve ekran paylaşımı istemcisi.

- **Bağlantı ekranı:** sunucu IP/alan adı (port sabit 7777; gerekirse `adres:port` yazılabilir), kullanıcı adı, şifre. Sunucular otomatik kaydedilir; şifre isteğe bağlı hatırlanır (Windows'ta **DPAPI** ile şifrelenir), açılışta otomatik bağlanma seçeneği var.
- **Arayüz:** solda odalar + odadaki kişiler + çevrimiçi listesi, sağda sohbet. Yayın izlenirken ortada yayın sahnesi, sağda sohbet paneli (sürüklenerek boyutlandırılır, gizlenebilir).
- **Ses:** 48 kHz Opus (24–128 kbps), Opus FEC, uyarlamalı jitter buffer, **RNNoise** yapay zeka gürültü engelleme (güç ayarlı), ses etkinliği / bas-konuş (Windows'ta global tuş, fare yan tuşları dahil) / sürekli açık modları, kişi başına ses seviyesi (%0–200), mikrofon testi ve sürüklenebilir eşikli seviye göstergesi, bildirim sesleri.
- **Ekran paylaşımı:** 1080p60 hedefli. Windows'ta DXGI Desktop Duplication ile GPU yakalama, renk dönüşümü ve ölçekleme GPU'da yapılır. H.264 kodlayıcı sırası: NVENC → AMF → Quick Sync → Media Foundation → x264. Pencere paylaşımı, imleç çizimi ve sistem sesi paylaşımı desteklenir (Sona'nın kendi sesi hariç tutulur, yankı olmaz).
- **İzleme:** birden fazla yayın aynı anda. **Ekran bölme** (otomatik ızgara) veya **odak** düzeni, tam ekran, yayın başına ses seviyesi, canlı istatistikler (çözünürlük, fps, bit hızı, çözücü, kayıp). Çözme D3D11VA/VAAPI ile donanımda yapılır, render GPU'da.
- **Kararlılık:** otomatik yeniden bağlanma (üstel bekleme; ses odasına ve izlenen yayınlara geri dönüş), paket kaybında anahtar kare isteğiyle hızlı toparlanma, kodlayıcı geride kalırsa eski kareyi atma (gecikme birikmez).

## 2.0'daki yenilikler

- **Sistem tepsisi:** pencere kapatılınca tepside çalışır; sağ tık menüsünden susturma, sağırlaştırma, sesten ayrılma, çıkış.
- **Özel çerçevesiz pencere** (kendi başlık çubuğu, yerel sürükleme/yeniden boyutlandırma, Windows 11 yuvarlak köşeler) — sürüklemede takılma giderildi.
- **Düşük gecikme modu** (10 ms Opus), daha küçük uyarlamalı jitter buffer.
- **Yankı engelleme** (SpeexDSP AEC + artık yankı bastırma).
- **Dosya paylaşımı:** 1 GB'a kadar, duraklat / devam ettir (uygulama kapanınca bile), resim önizleme, sürükle-bırak. Sunucu kotası aşılınca en eski dosyalar silinir.
- **Profil:** emoji avatar veya resim, renk geçişi veya resim arka plan; listelerde daha büyük isimler.
- **Özel mesajlar:** kullanıcıya çift tıkla ya da kartına tıkla.
- **Yeni oda düzeni:** %30 kişi kartları (arka plan + büyük avatar) · %70 sohbet. Emoji seçici.
- **Kalıcı geçmiş:** tüm oda ve özel mesajlar, dosya kayıtları sunucuda süresiz; yukarı kaydırınca eski mesajlar yüklenir.
- **Uyarlamalı yayın:** izleyicilerin paket kaybına göre bit hızı ve kare hızı otomatik düşer/yükselir; izleyicide sarı
  "kalite düşürüldü", kendi bağlantısı kötüyse kırmızı uyarı.

## 2.12'deki yenilikler (istemci + sunucu) — performans ve kararlılık

Yeni özellik yok; protokol v4 ve veri biçimi aynı (önceki v4 istemci ve sunucularla bağlanır). Ayrıntı ve ölçümler: `RELEASE_GUIDE.md`.

- **Arayüz:** daha hızlı açılış, bağlı boşta ~%30 daha az bellek; oda geçişi ve yoğun sohbet akıcı; çok kullanıcılı
  ve çok resimli sunucularda arayüz donması (profil resmi önbelleği döngüsü) giderildi; gizli pencerede animasyon durur.
- **Ses motoru:** gerçek zamanlı yolda bellek ayırma yok, jitter tamponu fazla gecikme boşaltma, cihaz kaybında kurtarma
  ve seçili cihaza dönüş; seçili mikrofon takılı değilse başka mikrofondan ses gönderilmez.
- **Görüntü:** paket kaybında kurtarma (çözücü kuyruğu + RTT'ye göre yeniden istek), kopyasız yakalama/sunum
  (4K60 CPU düşük), Windows 11 güç kısmasında yayının yavaşlaması giderildi.
- **Sunucu:** yayın/yükleme/etkinlik kaynak sınırları, UDP ve kontrol hız sınırları (ses ayrı kovada), disk dolu
  durumunda veri bütünlüğü, güvenli rastgele oturum anahtarları.

## İterasyon 24.6 (sürüm numarası değişmedi, henüz yayınlanmadı)

- Sunucu kurulumu sorarak ilerler, ilk yöneticiyi oluşturur ve `.sona` bağlantı dosyası yazar; Sona bu dosyayı açar.
- Ekran ya da pencere paylaşımı başlarken paylaşılan alanın çevresinde kısa süre kırmızı çerçeve görünür (Windows).
- Yerleşik etkinlik ortak beyaz tahtadır. Sunum İnceleme artık isteğe bağlı kurulur; aşağıdaki 2.11 anlatımı o kurulum içindir.

## 2.11'deki yenilikler (istemci + sunucu) — Sunum İnceleme ve etkinlik dosyaları

- **Sunum İnceleme etkinliği:** başlatan bir PowerPoint (.pptx/.ppt), OpenDocument (.odp) ya da PDF seçer; sunucu
  slaytlara dönüştürür (LibreOffice + poppler). Katılanlara "indirilsin mi?" sorulur; indirince herkes aynı sunumu görür.
  - Solda yukarıdan aşağı slayt listesi; her slaytın yanında o an o slaytta olan kişilerin avatarları.
  - Üstte araçlar: seç/taşı, kalem, fosforlu kalem, çizgi, ok, dikdörtgen, elips, yazı, silgi, lazer işaretçi;
    10 renk (sağ tık: "kendi rengim"), 3 kalınlık, geri al/yinele (Ctrl+Z / Ctrl+Y), temizleme menüsü.
  - Çizimler herkeste çizilirken canlı görünür; herkes yalnızca kendi çizimlerini taşıyıp silebilir.
    Sunan, bir slaytı ya da bütün slaytları herkes için temizleyebilir.
  - "Sunanı izle" (sunanın slaytını takip et) / "Sunana dön".
  - Sunan "Yeni sunum" açınca eski sunum ve çizimleri sunucudan silinir, herkese yeni sunumu indirmesi sorulur.
  - Herkes ayrılınca sunum dosyası sunucudan silinir; uygulamalar da indirdikleri sayfaları siler.
- **Etkinlik API 3 — dosyalar:** `pickAndUpload`, `downloadFile`, `localFileUrl`, `deleteFile`, `removePrefix` ve
  sunucunun yazdığı `_dosya/<id>` anahtarları (bkz. ETKINLIK-KILAVUZU.md 5.4). Yeni çizim simgeleri.
- **Önbellek:** indirilen etkinlik paketleri sunucuya göre ayrı tutulur; değişmedikçe ya da sunucudan silinmedikçe
  bilgisayarda kalır (yeniden indirilmez), sunucudan kaldırılanlar listede görünmeyince silinir.

## 2.10'daki yenilikler (istemci + sunucu) — etkinlik platformu tamamlandı

Bu sürümden sonra **yeni etkinlik eklemek için uygulamayı derlemek ya da güncellemek gerekmez**: etkinlikler sunucuya
yüklenir, katılan herkesin uygulaması gerekli dosyaları kendiliğinden indirir.

- **Etkinlik geliştirme kılavuzu:** `ETKINLIK-KILAVUZU.md` — bir yapay zekâya etkinlik açıklamasıyla birlikte
  verildiğinde etkinliği yazabileceği kadar ayrıntılı (API, kurallar, kalıplar, tam örnek, test, yükleme, sunucu bilgileri).
- **Tek komutla yükleme:** `.\scripts\etkinlik-yukle.ps1 <klasör>` — denetler, paketler, ssh ile sunucuya kurar.
  Sunucuda: `sona-admin etkinlik-kur | etkinlik-sil | etkinlik-veri-sil`.
- **Klasörden test kipi:** oyun kolu → *Klasör seç*. Sunucusuz tek kişilik oturum; dosya kaydedilince kendiliğinden
  yeniden yüklenir.
- **Etkinlik konsolu:** QML/JS hataları, `console.log`, `activity.log`; tek tıkla kopyalanır (yapay zekâya geri vermek için).
- **API 2:** `activity.now()` (sunucuyla eşitlenmiş saat), `readJson`/`readText` (paket dosyaları), `saveLocal`/`loadLocal`,
  `visible`, `testMode`, `log`, `apiVersion`; `kalici/` önekli anahtarlar etkinlik bitse de sunucuda saklanır.
  Paket `activity.conf`'ta `api = N` ile gereken sürümü bildirir; eski uygulama anlaşılır bir uyarı verir.
- Ek QML modülleri pakete girdi: `QtQuick.Shapes`, `QtQuick.Particles`, `QtQuick.Effects`, `QtMultimedia`.
- Yeni örnek: **Hızlı Anket**. Kutucukta ⟳: sunucudaki güncel sürümü yeniden yükle.

## 2.9'daki yenilikler (istemci + sunucu)

- **Okundu bilgisi:** mesajların altında, okuma konumu o mesajda olan kişilerin küçük avatarları ve ✓✓ işareti.
  Bir mesaj ancak pencere açık/etkinken ve mesaj ekranda görünürken okunmuş sayılır. Üzerine gelince mesajı görenlerin
  adları ve avatarları küçük bir pencerede listelenir. Odalarda ve özel mesajlarda çalışır; sunucu konumları kalıcı saklar.
- **Etkinlikler:** başlıktaki oyun kolu düğmesi → sunucudaki etkinlik listesi. Biri bir etkinliği başlatınca herkes
  "Aktif etkinlik var" rozetini ve bildirimi görür, tek tıkla katılır. Sunucuda aynı anda tek etkinlik çalışır.
  - Etkinlik dosyaları (QML/JS, resim, ses) sunucuda barındırılır; katılınca önbelleğe indirilir (SHA-256 doğrulamalı,
    sürüm değişmedikçe yeniden indirilmez).
  - Etkinlik sahnede ekran paylaşımı gibi bir kutucuk olarak açılır (ızgara/odak/tam ekran); "Ayrıl" denmedikçe arka
    planda çalışmaya devam eder.
  - Paylaşılan durum (sunucuda, sonradan katılana da gider) + anlık olaylar; ev sahibi ayrılırsa ev sahipliği sıradakine
    geçer, bağlantı kopup geri gelince etkinliğe otomatik dönülür.
  - Örnekler: **Bilgi Yarışması**, **XOX**, **Ortak Çizim Tahtası**. Yeni etkinlik yazmak: `server/activities/README.md`.

## 2.8'deki yenilikler (yalnızca uygulama)

- **Bildirim sesi kitaplığı:** mesaj, ekran paylaşımı ve odaya katılma için ayrı ayrı ses (Ayarlar → Bildirimler →
  Bildirim sesleri). Kitaplıkta: proje kökündeki `sounds/` klasöründeki tüm WAV/MP3/FLAC dosyaları (derlemede uygulamaya
  gömülür), 18 yumuşak sentez sesi, 5 ses temasının olay sesleri ve kullanıcının eklediği sesler ("Kendi sesini ekle").
- **Seçici:** arama, grup süzgeci, ↑↓ ile gezerken her ses otomatik çalar (yeni ses öncekini keser, birikmez),
  Enter seçer, Boşluk yeniden çalar, çift tık uygular.
- **Varsayılanlar:** `sounds/Message.wav`, `sounds/Stream.wav`, `sounds/User joined.wav` ("Varsayılana dön" bunlara
  döner; derlemede yoksa yumuşak sentez seslerine düşer). Sesler ilk kullanımda çözülüp önbelleğe alınır, en fazla 6 sn,
  baştaki sessizlik kırpılır ve seviyeleri eşitlenir.

## 2.7'deki yenilikler (yalnızca uygulama — sunucu 2.6 ile aynı)

- **İndirilen dosyalar:** "Aç" düğmesi kaldırıldı; dosya adına tıklayınca açılır. Dosya bilgisayardan silinmişse kart
  bunu gösterir ve ada tıklayınca aynı yere yeniden indirilip açılır. İndirilmiş dosyada "Klasörde göster" ve
  "Yeniden indir" (döngü oku) düğmeleri var; yeniden indirme aynı yere, üzerine yazarak iner. Disk denetimi kart başına
  en fazla 2 saniyede bir yapılır; kullanıcının düzenlediği (boyutu değişen) dosya "silinmiş" sayılmaz.
- **Rahatsız etme:** masaüstü bildirimleri ve mesaj/bahsedilme sesleri susar (Ayarlar → Bildirimler ya da tepsi menüsü).
- **Windows açılınca başlat** ve isteğe bağlı **sistem tepsisinde başlat** (Ayarlar → Genel → Pencere).
- **Resim önbelleği:** boyutu görme ve temizleme, indirme klasörünü açma (Ayarlar → Genel → Dosyalar).
- **Klavye kısayolları** listesi (Ayarlar → Genel).

## 2.6'daki yenilikler (istemci + sunucu)

- **Pencere durumu monitör bazında hatırlanır:** tepsiden geri açınca ve uygulamayı kapatıp açınca pencere son kaldığı
  monitörde, aynı durumda (normal / büyütülmüş / tam ekran) açılır. Windows'ta yerel pencere yerleşimi API'si
  (GetWindowPlacement/SetWindowPlacement) kullanılır: farklı DPI'lı monitörler arasında da boyut doğru kalır; monitör
  çıkarılmışsa pencere birincil monitörde açılır. Tam ekrandan çıkınca önceki büyütülmüş hal korunur.
- **Oda düzenleme (sağ tık → Odayı düzenle):** yeniden adlandırma (ada emoji eklenebilir), ad rengi (12 hazır renk + özel
  renk), oda simgesi (32 hazır çizgi simge ya da emoji). Değişiklik herkeste anında görünür ve sunucuda kalıcıdır.
  Renkler her temada okunur kalacak şekilde otomatik koyulaştırılır/açılır.
- **Dosya paylaşımı düzeltmesi:** sunucu sıfırlanınca ya da en yeni dosyanın mesajı silinince dosya numaraları yeniden
  kullanılıyordu; istemci "bu numaralı dosyayı indirdim" kaydını yalnızca numaraya göre tuttuğu için yeni bir dosyaya
  (ör. zip) tıklayınca eski bir resim açılıyor, İndir de yeni dosyayı indirmek yerine eski dosyanın klasörünü
  gösteriyordu. Artık (1) sunucu numaraları asla tekrar kullanmaz (zaman tabanlı başlangıç), (2) istemci her yerel
  kopyayı dosya adı + boyutla doğrular ve tutmayan eski kayıtları siler, (3) önizleme önbelleği sunucu + numara +
  boyutla adlandırılır, (4) aynı dosyanın önizlemesi inerken ikinci bir indirme başlatılmaz (eskiden iki akış karışıp
  indirme takılabiliyordu), (5) indirme bitince boyut doğrulanır, sıra dışı parça gelirse devam noktası yeniden eşitlenir.
- **Kaydederken konum sorulur:** İndir/Kaydet → Windows'un kaydetme penceresi (son klasör hatırlanır). Önbellekte ya da
  diskte zaten varsa sunucuya gitmeden kopyalanır. Ayarlar → Genel → Dosyalar'dan kapatılabilir.
- **Resimler önbellekten açılır:** küçük resim önbellekten gösterilir; tıklayınca önbellekten açılır, önbellekte yoksa
  (ör. 30 MB üstü) önce önbelleğe iner ve kendiliğinden açılır. Önizleme önbelleği 768 MB'ı aşınca en eskiler silinir.
- **Temalar:** Gece (varsayılan), Lacivert, Siyah (OLED), Grafit, Açık + 7 vurgu rengi (Ayarlar → Genel → Görünüm).
  Tüm metin/simge renkleri tema belirteçlerinden gelir; açık temada beyaz-üstü-beyaz kalan yüzeyler (kaydırma çubuğu,
  ipuçları, kart kenarları, anahtarlar, kaydırıcı tutamakları, kullanıcı adı renkleri) ayrıca düzeltildi.
- **Performans / sağlamlık:** sunucu çerçeveleri tek sistem çağrısında toplu gönderir (dağınık yazma), dosya
  yükleme/indirmede dosyayı her 256 KB'ta yeniden açmaz, disk doluysa yüklemeyi düzgün reddeder; istemcide iç kayıtların
  (aktarım kuyruğu, dosya eşlemeleri) her yazımında tüm ayar bağlamalarının yeniden hesaplanması kaldırıldı, dosya
  eşleme kaydı bellekte tutulup gecikmeli yazılıyor, oda üye listesi sıralaması hızlandırıldı.

## 2.5'teki yenilikler (yalnızca istemci — sunucu değişmedi)

- **Windows'ta gerçek uygulama:** ilk açılışta Başlat menüsüne kısayol (uygulama kimliği `Sona.Desktop`) eklenir;
  Sona Tüm uygulamalar listesinde ve aramada çıkar, "Başlangıç'a sabitle" / görev çubuğuna sabitleme çalışır, bildirimler
  "Sona" adıyla görünür. Exe taşınırsa kısayol kendini günceller. Ayarlar → Genel: Başlat menüsü aç/kapat, masaüstü kısayolu.
- **Gelişmiş ses filtreleri** (Ayarlar → Ses → Gelişmiş filtreler):
  - *Masa titreşimi ve uğultu filtresi:* 4. derece Butterworth yüksek geçiren, 80 Hz (25 Hz'de −40 dB).
  - *Klavye ve tık sesi bastırma* (Kapalı / Orta / Güçlü): 5 ms pencereli STFT ile ani, geniş bantlı darbeleri algılar ve
    yalnızca konuşmanın üst zarfını aşan frekansları kısar — konuşma sürerken de çalışır. Sessizlikten başlayan sert
    konuşma başlangıçları perde (periyodiklik) kontrolüyle korunur. Testte konuşma üstüne tık: −13 / −18 dB, sessizlikte
    −14 / −24 dB; tıklar dışında konuşma SNR'ı > 27 dB. Ek gecikme 5.3 ms, işlemci yükü ≈ %0.3.
  - *Uzak ses filtresi:* ayarlanabilir eşikli 1:4 aşağı yönlü genişletici (150 ms bekleme, kelime sonları kesilmez);
    eşik canlı seviye çubuğunda sürüklenerek ayarlanır.
- **Son kullanılan 5 avatar ve 5 arka plan** varsayılanların solunda görünür; tıklayınca yeniden kullanılır, × ile geçmişten
  çıkarılır (bu bilgisayarda saklanır).
- **Tek kopya:** Sona ikinci kez açılırsa çalışan kopya düzgünce kapanır (sunucudan çıkış dahil) ve yenisi açılır.
- Ayar dosyasından okunan sayı/evet-hayır değerlerinin yeniden açılışta bazı seçicilerde seçili görünmemesi düzeltildi.

## 2.4'teki yenilikler — uygulamanın yeni adı: **Sona**

Protokol v4 aynı kaldı (2.3 istemcileri bağlanabilir). Sunucu adı/simgesi düzenleme için sunucunun da güncellenmesi gerekir.

- **Yeni ad ve simge:** uygulama artık **Sona** (`Sona.exe`). Ayarlar, kayıtlı sunucular ve kayıtlı şifreler korunur.
- **Yayın yakınlaştırma:** izlerken **Ctrl + fare tekerleği** ile imlecin olduğu noktaya yakınlaştırma (%100–%800),
  yakınken sürükleyerek kaydırma; **Esc** temel görünüme döner (tam ekrandaysa ikinci Esc tam ekrandan çıkar).
- **Kişi kartında İZLE:** yayın yapan kişinin kartında avatarın üstünde yarı saydam İZLE düğmesi; karta tıklamak yayını açar.
- **Sunucu adı ve simgesi:** Ayarlar → Sunucular → "Bağlı sunucu" — ad, emoji simge veya resim (herkeste anında değişir).
  Sol üstte yalnızca sunucu simgesi ve adı görünür; adres yalnızca Ayarlar → Sunucular'da.
- **Port seçimi kaldırıldı:** her zaman 7777.
- **"En yeni mesajlara git"** artık en alta kadar iner ve kaybolur (geç yüklenen resim/önizlemeler hesaba katılır).
- **Varsayılan ses seviyeleri** %40 yüksek (giriş ve çıkış %140).
- **Yayın bit hızı 40 Mbps'e kadar** seçilebilir.
- **Bağlantı kalitesi uyarısı** artık yayının sağ altında, istatistik düğmesinin hemen üstünde küçük bir etiket;
  uyarı sürerken istatistik düğmesi uyarı renginde (sarı/kırmızı) görünür, düzelince normale döner.

## 2.3'teki yenilikler (protokol v4 — sunucu ve tüm istemciler birlikte güncellenmeli)

- **Kalıcı hesaplar ve cihaz kimliği:** ad ilk bağlanan bilgisayara bağlanır (QSysInfo::machineUniqueId'den ad başına
  türetilen 32 baytlık kimlik; sunucu yalnızca SHA-256 özetini saklar). Kullanıcı kimliği kalıcıdır; eski mesajlar da
  addan hesaba eşlenir. Silme yalnızca hesap sahibine açık. Aynı bilgisayardan yeniden bağlanınca asılı kalan eski oturum düşürülür.
- **4K / çoklu monitör:** Windows'ta varsayılan klasik (bitblt) sunum — FLIP modelinin MPO yükseltmesi devre dışı — ve
  pencerenin açılacağı monitörü süren GPU seçilir (GPU'lar arası kopya yok).
- **Mesajlar:** metnin üzerinde de sağ tık menüsü (kopyala, bahset, özel mesaj, sil); Shift+tık onaysız siler; dosya/resim
  menülerinde de "Mesajı sil"; zaman damgasında tam tarih ipucu; "... yazıyor" göstergesi.
- **Bildirim sesleri:** 5 sentezlenmiş tema (Yumuşak, Modern, Kristal, Damla, Klasik), ses seviyesi, olay bazında açma/kapama.
- **Ctrl+K hızlı geçiş:** odalar ve kişiler arasında klavyeyle arama.
- **Sunucu yönetimi:** `sudo telsiz-admin` — durum, kullanicilar, serbest, hesap-sil, sifre, **sifirla** (tüm veri).
- Kapanışta oluşabilen çökme giderildi.

## 2.2'deki yenilikler (protokol v3 — sunucu ve tüm istemciler birlikte güncellenmeli)

**Pencere akıcılığı**
- Gizliyken arka planda dönen bağlantı ekranı animasyonu kaldırıldı: uygulama bağlıyken saniyede 60 kez boşuna
  yeniden çiziyordu (asıl takılma kaynağı). Artık boştayken hiç kare çizilmiyor.
- Pencere taşınırken/boyutlanırken sahne tamamen dondurulur (seviye göstergesi, konuşma halkaları, yayın kareleri, GIF'ler);
  taşıma sırasında gelen WM_PAINT'ler eşzamanlı yeniden çizime yol açmaz. DWM son kareyi taşır (Dosya Gezgini ile aynı).
- Ayarlar → Genel → Performans: grafik arabirimi seçimi (D3D11 / D3D11 uyumlu sunum / D3D12 / OpenGL / Yazılım).

**Görüntü aktarımı**
- **FEC:** gönderici K veri paketine 1 XOR eşlik paketi ekler (K izleyicilerin ham kaybına göre 10/6/4; anahtar kareler
  her zaman korunur). Gruptaki tek kayıp RTT beklemeden onarılır.
- **NACK + sunucu önbelleği:** sunucu her yayıncının son ~2 sn'lik paketlerini tutar; izleyici eksik parçaları ister,
  sunucu doğrudan yeniden gönderir (yayıncıya gidip gelmez). Bütün kare kaybolsa da istenebilir.
- **Sıralı teslim + kısa bekleme:** eksik kare için ≈3 RTT beklenir; kayıp nadiren anahtar kare isteğine dönüşür.
  Test: %10 paket kaybı + 30 ms gecikmede 300 karede **0 kare kaybı, 0 anahtar kare isteği** (önceden her kayıp anahtar kare isterdi).
- **Pacing iş parçacığı:** token bucket (≈2.5× hedef bit hızı); anahtar kare patlamaları yayılır, kodlayıcı hiç beklemez.
- **Gecikme tabanlı tıkanıklık denetimi:** izleyici tek yönlü gecikmenin taban değerine göre artışını (kuyruk gecikmesi)
  bildirir; bit hızı kayıp başlamadan düşürülür, temizken yavaşça artırılır.

**Ses aktarımı**
- UDP ping'i 500 ms'ye indi; yumuşatılmış RTT + son 15 sn kayıp oranı ölçülür. Opus FEC kayıp tahmini buna göre
  otomatik ayarlanır (FEC verimi doğrudan bu değere bağlıdır).
- Windows: qWAVE QoS (ses/görüntü trafik sınıfı → Wi-Fi'de WMM önceliği), engelleyici olmayan soket ile paket başına
  sistem çağrısı azaldı. Linux: DSCP işaretleme.

**Sunucu**
- recvmmsg/sendmmsg ile toplu UDP (tek sistem çağrısında 64 paket), DSCP AF41, yeniden gönderim önbelleği ve hız sınırı,
  istatistiklerde yeniden gönderim / atılan paket sayısı.

**Arayüz**
- Mesaj silme (kendi mesajın: üzerine gel → çöp kutusu, ya da sağ tık; Shift+tık onaysız). Yerinde ince, küçük, italik
  "X mesajını sildi" satırı kalır; ekli dosya sunucudan da silinir. Kayıt sunucuda mezar taşı satırıyla tutulur.
- Uzun mesajlar ≈9 satırda kısaltılır, "Devamını göster / Daha az göster".
- Ekran paylaşımı seçiminde ekran ve pencerelerin canlı önizlemeleri (2 sn'de bir yenilenir; küçültülmüş pencerede simgesi).
- Tarayıcıdan sürüklenen resim/GIF (http/https veya data: bağlantısı) indirilip ek olarak eklenir; bağlantıya sarılı
  resimlerde `<img src>` tercih edilir.
- Konuşma çerçevesi kartın içine çizilir: kenarlar artık kesilmiyor.

## 2.1'deki yenilikler

- **Yerel pencere çerçevesi (Windows):** başlık çubuğu ve kenarlar işletim sistemine bildirilir; sürükleme, boyutlandırma,
  Aero Snap ve büyütme tamamen Windows tarafından yapılır (Dosya Gezgini akıcılığı). Sürükleme sırasında arayüz işi azaltılır, GIF'ler duraklar.
- **Dosya gönderme düzeltildi:** dosya seçici / sürükle-bırak yolları her biçimde doğru çözülüyor.
- **Ekran görüntüsü yapıştırma:** Ctrl+V ile panodaki görüntü (veya kopyalanan dosyalar) gönderilmeden önce ek olarak eklenir.
- **Görüntü önizleme:** resim ve GIF'ler sohbette sınırlı boyutta görünür (GIF oynar), köşede İncele / İndir; tıklayınca
  yakınlaştırılabilir tam ekran görüntüleyici, sağ tık menüsü (indir, panoya kopyala, aç).
- **Dosya türü ikonları:** zip/rar/7z arşiv, pdf, Word, Excel, PowerPoint, ses, video, kod, uygulama...
- **Kişi kartları:** sabit yükseklik, kalabalıkta iki sütunlu kare kartlar; kart paneli ile sohbet arası sürüklenerek ayarlanır (çift tık: sıfırla).
- Ayarlar ve listelerde sabit başlık + kenar solması, ince kaydırma çubukları, ortak sağ tık menüsü, Esc ile tüm menüler kapanır.
- Gecikme rengi: 150 ms'ye kadar yeşil, 300 ms'ye kadar sarı.

## Proje yapısı

```
telsiz/
├── CMakeLists.txt          kök (client/ + Linux'ta server/)
├── KURULUM.md              adım adım kurulum rehberi
├── ETKINLIK-KILAVUZU.md    etkinlik geliştirme + yükleme kılavuzu (yapay zekâya verilebilir)
├── vcpkg.json              FFmpeg + Opus bağımlılıkları
├── common/                 istemci + sunucu ORTAK (Qt'siz)
│   ├── Protocol.h          TCP/UDP mesaj tanımları, serileştirme
│   └── Sha256.h            kimlik doğrulama kanıtı
├── client/
│   ├── src/
│   │   ├── main.cpp
│   │   ├── platform/       iş parçacığı öncelikleri, koyu başlık, global tuş
│   │   ├── net/            ControlClient (TCP), MediaTransport (UDP)
│   │   ├── audio/          AudioEngine, JitterBuffer, NoiseSuppressor, halka tampon
│   │   ├── video/          CaptureWin (DXGI/GDI), CaptureX11, StreamSender, StreamReceiver
│   │   └── app/            AppController, ActivityManager (etkinlikler), modeller, ayarlar, şifre saklama
│   ├── qml/                arayüz
│   └── assets/             ikon
├── server/                 Linux sunucusu (C++20 + Asio, tek iş parçacığı, SFU)
│   ├── src/                Server, Config, Storage, Activities, main
│   ├── activities/         örnek etkinlikler + etkinlik yazma rehberi (README.md)
│   ├── install.sh          Ubuntu kurulum/güncelleme (systemd + ufw)
│   └── server.conf.example
├── scripts/build-windows.ps1   Windows derleme + taşınabilir paket (zip)
├── scripts/etkinlik-yukle.ps1  etkinlik klasörünü denetle + sunucuya kur
├── tools/mock_server.py    Python protokol test sunucusu
└── tests/                  ses hattı testi, sunucu duman testi
```

## Derleme — Windows (önerilen)

Kısa yol: **Developer PowerShell for VS 2022** içinde `.\scripts\build-windows.ps1` komutu derler ve taşınabilir zip üretir (ayrıntılar KURULUM.md'de). Elle derlemek istersen:

Gerekenler: **Visual Studio 2022** (C++ masaüstü), **CMake 3.21+**, **Qt 6.7+** (Qt Online Installer → *MSVC 2022 64-bit* + **Qt Multimedia** bileşeni), **vcpkg**.

```bat
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat

cd telsiz
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DCMAKE_PREFIX_PATH=C:/Qt/6.8.0/msvc2022_64
cmake --build build --config Release

C:\Qt\6.8.0\msvc2022_64\bin\windeployqt.exe --release --qmldir client\qml build\client\Release\Sona.exe
```

vcpkg, `vcpkg.json` içinden FFmpeg'i (NVENC, AMF, QSV, x264) ve Opus'u kendisi derler. İlk derleme 10–20 dakika sürebilir. FFmpeg DLL'leri .exe'nin yanına otomatik kopyalanır. miniaudio ve RNNoise ilk `cmake` çalıştırmasında GitHub'dan indirilir.

> RNNoise MSVC'de sorun çıkarırsa `-DTELSIZ_RNNOISE=OFF` ile kapatılabilir; gürültü engelleme anahtarı o zaman devre dışı görünür.

## Derleme — Linux (Ubuntu 24.04)

```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-declarative-dev qt6-multimedia-dev \
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-shapes \
  qml6-module-qtmultimedia qml6-module-qtquick-window qml6-module-qtqml-workerscript \
  qml6-module-qtquick-templates libavcodec-dev libavutil-dev libswscale-dev libopus-dev \
  libx11-dev libxext-dev libxfixes-dev libxrandr-dev

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/client/sona-desktop
```

Linux'ta ekran yakalama X11 (MIT-SHM) ile yapılır. Wayland oturumunda yalnızca XWayland pencereleri görünür. Sistem sesi paylaşımı yalnızca Windows'ta var.

## Sunucu (Ubuntu 22.04+)

```bash
sudo bash server/install.sh            # derler, kurar, systemd servisi + ufw
sudo journalctl -u telsiz -f           # canlı log
```

Tek iş parçacıklı Asio olay döngüsü kullanır. Ses ve görüntüyü çözmeden, olduğu gibi iletir (SFU), bu yüzden CPU kullanımı çok düşüktür; pratikte bant genişliği sınırlayıcıdır (1080p60 yayın ≈ 8 Mbps × izleyici sayısı). Odalar ve sohbet geçmişi `/var/lib/telsiz` içinde kalıcıdır. Hatalı şifrede IP engelleme, sohbet hız sınırı, yavaş istemci koruması, UDP kimlik sahteciliği koruması içerir.

## Sunucu olmadan deneme

```bash
python3 tools/mock_server.py --video        # şifre: test, port 7777
```

Test sunucusu 3 oda ve sahte kullanıcılar sunar, `--video` ile ffmpeg'den gerçek bir H.264 test yayını gönderir. Birden fazla istemci bağlanırsa aralarında ses, sohbet ve yayın gerçekten aktarılır.

## Mimari

```
                ┌──────────── AppController (QML köprüsü) ────────────┐
                │                                                      │
 ControlClient (TCP, ana iş p.)        MediaTransport (UDP, kendi alım iş p.)
  oturum, sohbet, durum                 │ Voice ─────► AudioEngine.onVoicePacket
                                        │ StreamAudio► AudioEngine.onStreamAudioPacket
                                        │ Video ─────► StreamReceiver.onPacket
 Mikrofon (miniaudio, 10 ms) ─► SPSC halka ─► DSP iş p.: AEC (hoparlör referansı) → kazanç → RNNoise → VAD → Opus 10/20 ms → UDP
 Hoparlör geri çağrısı ◄─ miks ◄─ Opus çöz (FEC/PLC) ◄─ kullanıcı başına jitter buffer
 Yakalama iş p.: DXGI → (GPU) BGRA→NV12+ölçek → kare havuzu ─► "en son kare" posta kutusu
 Kodlayıcı iş p.: H.264 (donanım) → ≤1200 B parçalar + XOR FEC ─► pacer iş p. (token bucket) → UDP
 Sunucu: yayıncı başına RTX önbelleği (2048 paket) ◄─ izleyici NACK
 Çözücü iş p. (yayın başına): birleştir → FEC onar → NACK → sıralı teslim → D3D11VA/VAAPI → NV12 → QVideoFrame
```

## Protokol özeti

Tüm tanımlar `common/Protocol.h` içinde; istemci ve sunucu aynı başlığı kullanır (Qt bağımlılığı yok).

**TCP** (varsayılan 7777): `[u32 uzunluk][u16 tür][yük]`, little-endian.

1. İstemci → `Hello(protoVersion, clientName)`
2. Sunucu → `Challenge(nonce[32], serverName)`
3. İstemci → `Auth(username, proof[32])`, burada `proof = SHA256(nonce ‖ SHA256(şifre))`. Sunucu `computeAuthProof` + `constantTimeEqual` ile doğrular.
4. Sunucu → `AuthResult(ok, reason, userId, udpToken, udpPort)`, ardından `ServerState(odalar, kullanıcılar)`.

Sunucunun sorumlulukları:

| İstemci mesajı | Sunucunun yapması gereken |
|---|---|
| `JoinChannel` / `LeaveChannel` | kullanıcının `channelId`'sini güncelle → herkese `UserUpdate` |
| `ChatSend` | `messageId` + zaman damgası ata, geçmişe ekle → herkese `ChatMessage` |
| `RequestHistory(ch, beforeId)` | `beforeId` öncesindeki 100 mesaj (0 = en yeni) → `ChatHistory(hasMore)` |
| `DmSend` / `RequestDmHistory` / `RequestDmList` | özel mesajı iki tarafa ilet, `dm/` altında sakla → `DmHistory` / `DmList` |
| `SetProfile` / `SetProfileImage` / `RequestProfileImage` | avatar/arka plan (ön ayar veya ≤1.5 MB JPEG/PNG) → herkese `UserUpdate`, `ProfileImage` |
| `StreamFeedback` | izleyicinin kayıp/bit hızı ölçümü → yalnızca yayıncıya `StreamFeedbackFwd` |
| `StreamQuality` | yayıncının yeni hedef bit hızı → herkese `StreamQualityInfo` |
| Dosya bağlantısı (ayrı TCP, `FileHello(udpToken)`) | `UploadBegin`/`UploadChunk` (kaldığı yerden devam), `DownloadBegin(offset)`; kota aşılınca en eski dosyayı sil → `FileRemoved` |
| `SetState` | Muted/Deafened bayrakları → herkese `UserUpdate` |
| `StreamStart` / `StreamStop` | Streaming bayrağı + boyut → herkese `StreamStarted`/`StreamStopped` + `UserUpdate` |
| `StreamSubscribe` / `Unsubscribe` | yayıncının abone listesini güncelle; abone olunca yayıncıya `KeyframeNeeded` |
| `KeyframeRequest(streamerId)` | yayıncıya `KeyframeNeeded` ilet |
| `Ping(t)` | `Pong(t)` |
| `CreateChannel` / `DeleteChannel` | → herkese `ChannelAdded` / `ChannelRemoved` |
| `MarkRead(ch, dmPeer, id)` | konuşmadaki okuma konumunu ileri al (geri gitmez) → konuşmadakilere `ReadUpdate`; geçmişle birlikte `ReadState` |
| `ActivityList` | `<veri>/activities` paketlerini tara → `ActivityCatalog` |
| `ActivityStart` / `Join` / `Leave` / `Stop` | tek oturum: katılımcılar, ev sahibi devri → herkese `ActivityStatus`; katılana `ActivitySnapshot` |
| `ActivityManifestReq` / `ActivityFileReq(id, yol, ofset)` | dosya listesi + SHA-256 → `ActivityManifest`; 128 KB parçalar → `ActivityFileChunk` |
| `ActivityDeleteFile(id)` / `ActivityClearPrefix(önek)` | etkinlik dosyasını sil (yükleyen/başlatan/ev sahibi) / öneki tutan anahtarları tek seferde sil |
| `UploadBegin(dmTo = "#etkinlik", caption = "slides")` (dosya bağlantısı) | etkinliğe dosya; sunucu dönüştürür, `_dosya/<id>` anahtarıyla duyurur, oturum bitince siler |
| `ActivitySet(anahtar, değer)` / `ActivitySend(tür, alıcı, veri)` | paylaşılan durum → katılımcılara `ActivityStateKey`; anlık olay → `ActivityEvent` (kişi başı 60/sn) |

**UDP** (aynı port): `[0xA7][tür][2 B ayrılmış][u32 userId][gövde]`

- `Hello(udpToken)`: token doğruysa uç noktayı kullanıcıya bağla, `HelloAck` gönder (istemci 2 sn'de bir tekrarlar, NAT eşlemesi canlı kalır).
- `Voice`: aynı ses odasındaki diğer kullanıcılara olduğu gibi ilet (sağırlaştırılmışlar hariç).
- `Video` / `StreamAudio`: yalnızca o yayıncının abonelerine ilet.
- `Ping(t)`: `Pong(t)` olarak geri yansıt.
- Sunucu paketin `userId` alanına güvenmemeli, gönderen uç noktadan doğrulamalıdır.

## Testler

```bash
g++ -std=c++20 -O2 -Icommon -Iclient/src tests/test_audio_pipeline.cpp client/src/audio/JitterBuffer.cpp -lopus -o test_audio
./test_audio   # %8 kayıp + jitter altında Opus/FEC/jitter buffer sürekliliği

python3 tests/server_smoke.py 127.0.0.1 7777 <şifre>   # çalışan sunucuya 25 adımlı protokol testi (silme, NACK dahil)

# görüntü kayıp kurtarma: gerçek H.264 + kayıplı ağ simülasyonu (kayıp %, FEC K, tek yön ms)
moc client/src/video/StreamReceiver.h -o moc_sr.cpp
g++ -std=c++20 -O2 -fPIC tests/test_video_recovery.cpp client/src/video/StreamReceiver.cpp moc_sr.cpp \
    client/src/platform/Platform.cpp -Icommon -Iclient/src -Iclient/src/video \
    $(pkg-config --cflags --libs Qt6Gui Qt6Multimedia libavcodec libavutil) -lX11 -o test_video
./test_video 10 6 30
```

Geliştirme ortam değişkenleri: `TELSIZ_AUTOCONNECT="host:port|kullanıcı|şifre"`, `TELSIZ_AUTOWATCH=<userId>`, `TELSIZ_AUTOSTREAM=1` (1080p60 yayın + saniyelik istatistik), `TELSIZ_UI=settings:0|stream`, `TELSIZ_SCREENSHOT=dosya.png`, `TELSIZ_MULTI=1` (tek kopya kontrolünü atla — aynı anda birden fazla test istemcisi).
Ses filtresi testi: `g++ -O2 -std=c++20 -I client/src tests/test_voice_filters.cpp client/src/audio/VoiceFilters.cpp && ./a.out`.

## Bilinen sınırlamalar

- Bağlantı TLS 1.3 ve AES-256-GCM ile korunur (protokol v5), ama **uçtan uca değildir**: sunucu içeriği görür. Ayrıntı: `docs/SECURITY.md`.
- Windows paketi x264 içerdiği için GPL lisanslıdır; uygulamayı herkese açık dağıtacaksan kaynak kodunu da paylaşman gerekir.
- Yankı engelleme (AEC) yok: kulaklık önerilir.
- Pencere paylaşımı Windows'ta `PrintWindow` kullanır (DXGI kadar hızlı değildir). Windows.Graphics.Capture ileride eklenebilir.
- Linux'ta Wayland/PipeWire yakalama yok, sistem sesi paylaşımı yok.
