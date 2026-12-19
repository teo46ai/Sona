# Sona 2.14.2 — release notes / sürüm notları

## English

- Screen sharing: in the default "Quality First" mode, sustained heavy packet loss (above 5% in 3 of 5 samples) now lowers the
  bitrate even when the viewer still receives most of the data. It never goes below 25% of your target for this reason and
  recovers when the link is clean. "Fixed" mode still keeps your target. With random loss that is not caused by congestion, this
  means a softer picture while the loss lasts.
- Fix: the "Watch" button on a person card opens the stream.
- Fix: when the last stream ends in full screen, the window leaves full screen and the title bar comes back.
- Server (optional update, by hand): the log now shows upload loss per user (`uplink loss: …`), to find where packets are lost.
  See `KURULUM.md`. Protocol v5 is unchanged; old and new clients and servers work together.

## Türkçe

- Ekran paylaşımı: varsayılan "Quality First" modunda kalıcı ağır paket kaybı (5 örneğin 3'ünde %5 üzeri) artık, izleyici
  verinin çoğunu alsa bile bit hızını düşürür. Bu nedenle hedefin %25'inin altına inmez; hat düzelince toparlanır. "Sabit" mod
  hedefi yine korur. Tıkanıklıktan kaynaklanmayan rastgele kayıpta, kayıp sürdükçe görüntü biraz yumuşar.
- Düzeltme: kişi kartındaki "İzle" düğmesi yayını açıyor.
- Düzeltme: son yayın tam ekrandayken biterse pencere tam ekrandan çıkıyor, başlık çubuğu geri geliyor.
- Sunucu (isteğe bağlı, elle güncelleme): günlükte kullanıcı başına yükleme yönü kaybı görünür (`uplink loss: …`); paketlerin
  nerede kaybolduğunu bulmak için. Bkz. `KURULUM.md`. Protokol v5 aynı; eski/yeni istemci ve sunucu birlikte çalışır.
