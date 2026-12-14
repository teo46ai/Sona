/* RNNoise 0.2 sürüm paketinde eksik olan Opus yardımcı başlığı (genel/SIMD olmayan kod yolu için) */
#ifndef OS_SUPPORT_H
#define OS_SUPPORT_H
#include <stdlib.h>
#include <string.h>
#define OPUS_COPY(dst, src, n) (memcpy((dst), (src), (n) * sizeof(*(dst))))
#define OPUS_MOVE(dst, src, n) (memmove((dst), (src), (n) * sizeof(*(dst))))
#define OPUS_CLEAR(dst, n) (memset((dst), 0, (n) * sizeof(*(dst))))
static inline void *opus_alloc(size_t size) { return malloc(size); }
static inline void opus_free(void *ptr) { free(ptr); }
#endif
