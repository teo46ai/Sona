/* =============================================================================
 *  RNNoise x86 çalışma zamanı seçimi (iterasyon 16.3). Üst kaynağın src/x86/x86cpu.c yerine derlenir.
 *  Fark: AVX2 yolu için işletim sisteminin YMM durumunu kaydettiği de denetlenir (CPUID OSXSAVE + XGETBV);
 *  üst kaynak yalnız CPUID bitlerine bakıyor (AVX'i kapatılmış sanal makinede geçersiz komut riski).
 *  Dönüş: 0 = SSE2 (x64 tabanı), 1 = SSE4.1, 2 = AVX2+FMA. Test/ölçüm: TELSIZ_RNN_ARCH=0|1|2 yalnız AŞAĞI düşürür.
 * ============================================================================= */
#include <stdlib.h>
#if defined(_MSC_VER)
#  include <intrin.h>
#  include <immintrin.h>
static void cpuid_ex(unsigned leaf, unsigned sub, unsigned r[4]) {
    int v[4];
    __cpuidex(v, (int)leaf, (int)sub);
    r[0] = (unsigned)v[0]; r[1] = (unsigned)v[1]; r[2] = (unsigned)v[2]; r[3] = (unsigned)v[3];
}
static unsigned long long xgetbv0(void) { return _xgetbv(0); }
#else
#  include <cpuid.h>
static void cpuid_ex(unsigned leaf, unsigned sub, unsigned r[4]) {
    if (!__get_cpuid_count(leaf, sub, &r[0], &r[1], &r[2], &r[3])) r[0] = r[1] = r[2] = r[3] = 0;
}
static unsigned long long xgetbv0(void) {
    unsigned eax, edx;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    return ((unsigned long long)edx << 32) | eax;
}
#endif

static int detect(void) {
    unsigned r[4];
    cpuid_ex(0, 0, r);
    const unsigned maxLeaf = r[0];
    if (maxLeaf < 1) return 0;
    cpuid_ex(1, 0, r);
    const int sse41 = (r[2] >> 19) & 1;
    if (!sse41) return 0;
    const int fma = (r[2] >> 12) & 1, osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
    if (!(fma && osxsave && avx) || maxLeaf < 7) return 1;
    if ((xgetbv0() & 0x6) != 0x6) return 1;   // işletim sistemi XMM+YMM durumunu kaydetmiyor
    cpuid_ex(7, 0, r);
    return ((r[1] >> 5) & 1) ? 2 : 1;          // AVX2
}

int rnn_select_arch(void) {
    int arch = detect();
    const char* cap = getenv("TELSIZ_RNN_ARCH");
    if (cap && cap[0] >= '0' && cap[0] <= '2' && cap[0] - '0' < arch) arch = cap[0] - '0';
    return arch;
}
