# Temiz Herkese Açık Depoya Kaynak Aktarım Prosedürü

> **İterasyon 24.2:** yerel `C:\Sona-Public-Clean` deposu (24.7; eski `C:\Sona-Public` emekli) `scripts/sync-public.ps1` (`tools/public_sync.py`) ile hazırlanır;
> güncel prosedür [`DEVELOPMENT_AND_RELEASE_WORKFLOW.md`](DEVELOPMENT_AND_RELEASE_WORKFLOW.md). Kaynak 2026-12-14'te push edildi; ikili yayın yapılmadı.
> Aşağıdaki metin önceki hazırlık notlarıdır.

Bu iterasyonda **repo oluşturulmadı, push yapılmadı, kaynak yayımlanmadı**, Git geçmişi ve author ayarları değiştirilmedi.
Mevcut özel depo (303+ commit) olduğu gibi kalır. Geçmişte gerçek sunucu IP/alan adı ve gerçek yazar kimliği bulunur; bu yüzden
geçmişi taşımak yerine **tek temiz başlangıç commit'iyle yeni depo** önerilir (geçmişi `git filter-repo` ile temizlemek ayrı onay ister ve önerilmez).

## İterasyon 24.1: yerel aktarım aracı

`python tools/public_export.py --write --dest <boş dizin>` HEAD'deki onaylı dosyaları (envanterin "EVET" sınıfı)
geçmişsiz kopyalar, özetleri `PUBLIC_EXPORT_MANIFEST.json`'a, durumu `PUBLIC_EXPORT_STATUS.txt`'ye yazar. Git deposu
ya da uzak adres oluşturmaz. Dışarıda (onayınız olursa eklenir): `CLAUDE.md`, `HANDOFF.md`, plan belgeleri, iç denetim
raporları, `PERFORMANCE_BASELINE.md`, ekran görüntüleri. Aşağıdaki eski adımlar bu araçla birlikte uygulanır.

## Dosya envanteri (it. 22)

`python tools/public_inventory.py` (`--list` ile dosya dosya). **Yalnız dry-run:** dosya, arşiv ya da paket yazmaz; lisans
engeli varken `1` ile çıkar; `0` da "güvenli yayın" demek değildir.

| Sınıf | İçerik | Karar |
|---|---|---|
| `source` | `client/ server/ common/ updater/ cmake/ scripts/ tools/ sdk/ .github/`, kök derleme dosyaları | Aktarılır (`client/src/app/ImageProviders.cpp` içindeki ikon geometrilerinin kökeni ayrıca doğrulanmalı) |
| `public-doc` | README, CONTRIBUTING, SECURITY, CODE_OF_CONDUCT, `docs/*.md` | Aktarılır; `[TO BE FILLED]` alanlarını doldur |
| `tests` | `tests/` | Aktarılır |
| `third-party-source` | `third_party/`, `client/third_party/` | Lisans bildirimiyle aktarılır |
| `license-notice` | `licenses/`, `THIRD_PARTY_NOTICES.md`, `SOURCE_CODE.md`, SBOM, lisans önerisi | Aktarılır (silinmez) |
| `private-dev-doc` | `CLAUDE.md`, `HANDOFF.md`, `AI_WORKFLOW.md`, `*_PLAN.md`, `ITERATION_*` | **Onayın:** aktar ya da dışarıda bırak (bazı belgeler bunlara bağlantı verir) |
| `deployment-info` | `KURULUM.md`, kök `RELEASE_GUIDE.md`, `ETKINLIK-KILAVUZU.md`, `scripts/etkinlik-yukle.ps1` | Operasyonel ayrıntı/yol kalmadı mı diye elle incele |
| `machine-specific` | `client/.qmlls.ini` | Aktarılmaz |
| `signing-key` | `*.pem`, `*.sonakey`, test anahtarları | **Asla** (şu an izlenen yok; test anahtarları derleme klasöründe üretilir) |
| `unclear-license-asset` | `sounds/`, `sounds-candidates/`, `client/assets/*.png,ico`, `docs/*.png` | Hak durumu doğrulanmadan yayımlanmaz |

Tarama sonucu (2026-12-12): `public-ipv4` eşleşmeleri sürüm numaraları/test adresleri, tek `personal-path` eşleşmesi test
örnek yolu (`C:\Users\x\…`) olarak okundu; aktarım öncesi yeniden çalıştır. Araç Git geçmişine bakmaz.

`sounds/` çıkarılırsa derleme ve uygulama davranışı **denenmedi**.

## Ön koşullar (hepsi sağlanmadan başlama)
1. Lisans modeli onaylandı ve `LICENSE`/`LICENSES/`/SPDX başlıkları uygulandı (`docs/license-proposal/README.md`).
2. `licenses/PENDING.md` boş (ses, ikon, RNNoise modeli, Microsoft DLL'leri, Qt atıfları, barındırma adresi çözüldü).
3. Marka yalnız "Sona"; uygulama kimliği `Sona.Desktop` (24.5).

## Adımlar
1. **Aktarım kaynağı:** yalnız izlenen dosyalar, geçmişsiz:
   ```bash
   git -C <ÖZEL_DEPO> archive --format=tar --prefix=sona/ <ETİKET> | tar -x -C <ÜST_DİZİN>
   ```
   (`archive` yalnız izlenen dosyaları alır; `.cache`, `probe`, `compile_commands.json` gelmez. İzlenen **her** dosyayı alır:
   envanterde "HAYIR"/"ASLA" olanları ve onaylamadıklarını ilk commit'ten önce yeni dizinden sil.)
2. **Tarama (yeni dizinde):**
   ```bash
   rg -n -i -e "BEGIN [A-Z ]*PRIVATE KEY" -e "AKIA[0-9A-Z]{16}" -e "gh[pousr]_[A-Za-z0-9]{30,}" -e "xox[baprs]-" .
   rg -n --pcre2 "\b(?!127\.|10\.|192\.0\.2\.|192\.168\.|0\.)(\d{1,3}\.){3}\d{1,3}\b" -g "!third_party/**" .
   rg -n -i "OneDrive|C:\\\\Users\\\\|/home/[a-z]" .
   ```
   Beklenen: yalnız belge örnek aralıkları (192.0.2.x, 203.0.113.x) ve genel DNS (8.8.8.8, 1.1.1.1). Başka sonuç → durdur.
3. **Kimlik (yalnız yeni deponun yerel ayarı; küresel ayarlara dokunma):**
   - GitHub → Settings → Emails: "Keep my email addresses private" ve "Block command line pushes that expose my email" açık olsun.
   - Noreply adresi: `<SAYISAL_ID>+<KULLANICI_ADI>@users.noreply.github.com` (GitHub'daki Emails sayfasında yazar).
   - `git -C sona config user.name "<GÖRÜNEN_AD>"` ve `git -C sona config user.email "<noreply adresi>"`.
   - `git log --format='%an <%ae>%n%cn <%ce>'` ile kontrol.
4. **İlk commit:** `git init && git add -A && git commit -s -m "Sona <sürüm>: ilk herkese açık sürüm"`. Telif/atıf dosyaları (`THIRD_PARTY_NOTICES.md`, `licenses/`, `SOURCE_CODE.md`, SPDX başlıkları, DCO) bu commit'te bulunmalı. Önceki katkı geçmişi özel depoda arşivlenir; gerekirse `AUTHORS`/`NOTICE` dosyasına "ilk geliştirme 2026, özel depoda" notu eklenir (telif bildirimleri silinmez).
5. **Doğrulama:** temiz dizinde `scripts/build-windows.ps1` (paket `NOT-FOR-PUBLIC-DISTRIBUTION.txt` içermemeli), `SOURCE_CODE.md` boşlukları dolu, SBOM `documentNamespace` gerçek adresle güncel.
6. **Yayın (kullanıcı eylemi):** GitHub'da boş depo oluşturup `git remote add origin … && git push -u origin main --tags`; DCO uygulaması (ör. GitHub DCO uygulaması) ve katkı belgesi (`CONTRIBUTING.md`) etkinleştirilir.
7. **Sonrası:** sızmış olabilecek gerçek kimlik bilgisi varsa **önce iptal/yenile** (bu iterasyonda gerçek kimlik bilgisi bulunmadı; yalnız sunucu adresi ve alan adı özel depo geçmişinde duruyor).
