/* RNNoise 0.2 x86 çalışma zamanı seçimi (x86cpu.h) için gereken Opus yardımcı makrosu (sürüm paketinde eksik). */
#ifndef OPUS_DEFINES_H
#define OPUS_DEFINES_H
#if !defined(OPUS_GNUC_PREREQ)
#  if defined(__GNUC__) && defined(__GNUC_MINOR__)
#    define OPUS_GNUC_PREREQ(_maj, _min) ((__GNUC__ << 16) + __GNUC_MINOR__ >= ((_maj) << 16) + (_min))
#  else
#    define OPUS_GNUC_PREREQ(_maj, _min) 0
#  endif
#endif
#endif
