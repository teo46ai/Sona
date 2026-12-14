#!/usr/bin/env bash
# =============================================================================
#  Sona audio engine — Linux sanitizer suite (single command, no root, no network)
#    OPUS_TAR=... SPEEXDSP_TAR=... RNNOISE_DIR=... MINIAUDIO_DIR=... \
#      ./scripts/test-audio-linux.sh [source_dir]
#
#  Dependencies are built from local sources under $WORK/deps (without sanitizers):
#    OPUS_TAR      xiph opus source archive (e.g. vcpkg downloads/xiph-opus-v1.6.1.tar.gz)
#    SPEEXDSP_TAR  speexdsp-1.2.1.tar.gz
#    RNNOISE_DIR   rnnoise source directory (FetchContent _deps/rnnoise-src)
#    MINIAUDIO_DIR directory holding miniaudio.h (_deps/miniaudio-src)
#  What runs: test_audio_engine (no Qt, the production AudioEngine sources)
#    - ASan + UBSan (+LSan): all tests
#    - TSan: concurrency tests (mix, churn, clip, startstop, lifecycle, reliab, drain, drainclick, device, deafen, ratest, aecfrac)
#    - C malloc counting (no sanitizer, -Wl,--wrap=malloc/calloc/realloc/free): no allocation in real time
#      callbacks, C libraries (Opus/SpeexDSP/RNNoise/miniaudio) included (mix, churn, clip, tx20, tx10)
#  Non zero exit code on failure.
# =============================================================================
set -uo pipefail

SRC="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
WORK="${SONA_AUDIO_WORK:-$HOME/.cache/sona-audio}"
DEPS="$WORK/deps"
FAIL=0
log()  { printf '\n==> %s\n' "$*"; }
fail() { printf 'ERROR: %s\n' "$*" >&2; FAIL=1; }
mkdir -p "$DEPS"

# ------------------------------------------------------------- dependencies
if [ ! -f "$DEPS/lib/libopus.a" ]; then
    log "Opus derleniyor"
    [ -f "${OPUS_TAR:-}" ] || { echo "OPUS_TAR missing"; exit 2; }
    rm -rf "$DEPS/opus-src" && mkdir -p "$DEPS/opus-src"
    tar -xzf "$OPUS_TAR" -C "$DEPS/opus-src" --strip-components=1
    cmake -S "$DEPS/opus-src" -B "$DEPS/opus-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DOPUS_BUILD_TESTING=OFF -DOPUS_BUILD_PROGRAMS=OFF \
        -DCMAKE_INSTALL_PREFIX="$DEPS" >"$WORK/opus.log" 2>&1 \
        && cmake --build "$DEPS/opus-build" --target install >>"$WORK/opus.log" 2>&1 \
        || { tail -20 "$WORK/opus.log"; exit 2; }
fi
if [ ! -f "$DEPS/lib/libspeexdsp.a" ]; then
    log "SpeexDSP derleniyor"
    [ -f "${SPEEXDSP_TAR:-}" ] || { echo "SPEEXDSP_TAR missing"; exit 2; }
    rm -rf "$DEPS/speex-src" && mkdir -p "$DEPS/speex-src"
    tar -xzf "$SPEEXDSP_TAR" -C "$DEPS/speex-src" --strip-components=1
    S="$DEPS/speex-src"
    mkdir -p "$DEPS/include/speex" "$DEPS/speex-obj"
    cat > "$S/include/speex/speexdsp_config_types.h" <<'EOF'
#ifndef SPEEXDSP_CONFIG_TYPES_H
#define SPEEXDSP_CONFIG_TYPES_H
#include <stdint.h>
typedef int16_t spx_int16_t;
typedef uint16_t spx_uint16_t;
typedef int32_t spx_int32_t;
typedef uint32_t spx_uint32_t;
#endif
EOF
    cp "$S"/include/speex/*.h "$DEPS/include/speex/"
    for f in mdf preprocess filterbank fftwrap smallft buffer resample scal jitter; do
        gcc -O2 -fPIC -DFLOATING_POINT -DUSE_SMALLFT -DEXPORT= -I"$DEPS/include" -I"$S/include" \
            -c "$S/libspeexdsp/$f.c" -o "$DEPS/speex-obj/$f.o" || exit 2
    done
    ar rcs "$DEPS/lib/libspeexdsp.a" "$DEPS"/speex-obj/*.o
fi
# 16.3: x86 SIMD paths (SSE4.1 / AVX2+FMA, chosen at run time) with the same source list as the client; a separate name
# so an old cache (librnnoise.a without SIMD) does not mix in
RNNLIB="$DEPS/lib/librnnoise-rtcd.a"
if [ ! -f "$RNNLIB" ]; then
    log "RNNoise derleniyor (x86 RTCD)"
    [ -d "${RNNOISE_DIR:-}" ] || { echo "RNNOISE_DIR missing"; exit 2; }
    mkdir -p "$DEPS/rnn-rtcd-obj" "$DEPS/include"
    RNI=(-I"$RNNOISE_DIR/include" -I"$RNNOISE_DIR/src" -I"$SRC/client/third_party/rnnoise_compat")
    for f in denoise rnn pitch kiss_fft celt_lpc nnet nnet_default parse_lpcnet_weights rnnoise_data rnnoise_tables \
             x86/x86_dnn_map; do
        gcc -O3 -w -fPIC -DRNN_ENABLE_X86_RTCD "${RNI[@]}" -c "$RNNOISE_DIR/src/$f.c" \
            -o "$DEPS/rnn-rtcd-obj/$(basename $f).o" || exit 2
    done
    gcc -O3 -w -fPIC -DRNN_ENABLE_X86_RTCD -msse4.1 "${RNI[@]}" -c "$RNNOISE_DIR/src/x86/nnet_sse4_1.c" \
        -o "$DEPS/rnn-rtcd-obj/nnet_sse4_1.o" || exit 2
    gcc -O3 -w -fPIC -DRNN_ENABLE_X86_RTCD -mavx2 -mfma "${RNI[@]}" -c "$RNNOISE_DIR/src/x86/nnet_avx2.c" \
        -o "$DEPS/rnn-rtcd-obj/nnet_avx2.o" || exit 2
    gcc -O3 -w -fPIC -c "$SRC/client/third_party/rnnoise_compat/rnn_x86_select.c" \
        -o "$DEPS/rnn-rtcd-obj/rnn_x86_select.o" || exit 2
    ar rcs "$RNNLIB" "$DEPS"/rnn-rtcd-obj/*.o
    cp "$RNNOISE_DIR/include/rnnoise.h" "$DEPS/include/"
fi
MA="${MINIAUDIO_DIR:-$DEPS/miniaudio}"
[ -f "$MA/miniaudio.h" ] || { echo "MINIAUDIO_DIR/miniaudio.h missing"; exit 2; }

# ------------------------------------------------------------------ derleme
build() {   # $1 output, $2.. sanitizer flags
    local out="$1"; shift
    log "Derleme: $out ($*)"
    local objdir="$WORK/obj-$out"; mkdir -p "$objdir"
    gcc -std=c11 -g -O1 "$@" -DMA_NO_ENCODING -DMA_NO_GENERATION -DMA_NO_RESOURCE_MANAGER -DMA_NO_NODE_GRAPH \
        -DMA_NO_ENGINE -I"$MA" -c "$SRC/client/src/audio/miniaudio_impl.c" -o "$objdir/miniaudio.o" || return 1
    g++ -std=c++20 -g -O1 "$@" -D_USE_MATH_DEFINES -DTELSIZ_HAVE_SPEEXDSP -DTELSIZ_HAVE_RNNOISE -DTELSIZ_RNNOISE_X86_RTCD \
        -I"$SRC/common" -I"$SRC/client/src" -I"$SRC/client/src/audio" -I"$MA" -I"$DEPS/include" -I"$DEPS/include/opus" \
        "$SRC/tests/test_audio_engine.cpp" \
        "$SRC/client/src/audio/AudioEngine.cpp" "$SRC/client/src/audio/SoundSynth.cpp" \
        "$SRC/client/src/audio/JitterBuffer.cpp" "$SRC/client/src/audio/NoiseSuppressor.cpp" \
        "$SRC/client/src/audio/VoiceFilters.cpp" "$SRC/client/src/platform/Platform.cpp" "$objdir/miniaudio.o" \
        "$DEPS/lib/libopus.a" "$DEPS/lib/libspeexdsp.a" "$RNNLIB" \
        -lpthread -ldl -lm -o "$WORK/$out" || return 1
}

build audio_asan -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
    || fail "ASan derleme"
build audio_tsan -fsanitize=thread || fail "TSan derleme"
build audio_cmalloc -DSONA_WRAP_MALLOC -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free \
    || fail "C malloc counting build"

if [ -x "$WORK/audio_asan" ]; then
    log "ASan + UBSan + LSan: all audio tests"
    ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
        "$WORK/audio_asan" >"$WORK/audio_asan.log" 2>&1
    rc=$?
    tail -3 "$WORK/audio_asan.log"
    grep -E "ERROR: (Address|Leak)Sanitizer|runtime error" "$WORK/audio_asan.log" | head -5
    [ $rc -eq 0 ] || fail "ASan paketi (rc $rc) — $WORK/audio_asan.log"
fi
if [ -x "$WORK/audio_tsan" ]; then
    for t in mix churn clip startstop lifecycle reliab drain drainclick device deafen ratest aecfrac; do
        log "TSan: $t"
        TSAN_OPTIONS="halt_on_error=1:exitcode=66" "$WORK/audio_tsan" "$t" >"$WORK/audio_tsan_$t.log" 2>&1
        rc=$?
        grep -E "WARNING: ThreadSanitizer" -A12 "$WORK/audio_tsan_$t.log" | head -30
        tail -2 "$WORK/audio_tsan_$t.log"
        # TSan slowdown may break real time thresholds: only a TSan finding (66) and a crash count as errors
        if [ $rc -eq 66 ] || [ $rc -ge 128 ]; then fail "TSan $t (rc $rc)"; fi
    done
fi

if [ -x "$WORK/audio_cmalloc" ]; then
    for t in mix churn clip tx20 tx10; do
        log "C malloc count: $t"
        "$WORK/audio_cmalloc" "$t" >"$WORK/audio_cmalloc_$t.log" 2>&1
        rc=$?
        grep -E "alloc|FAILED|PASSED" "$WORK/audio_cmalloc_$t.log" | head -6
        [ $rc -eq 0 ] || fail "C malloc count $t (rc $rc) — $WORK/audio_cmalloc_$t.log"
    done
fi

echo
if [ $FAIL -eq 0 ]; then echo "ALL LINUX AUDIO TESTS PASSED"; else echo "LINUX AUDIO TESTS HAD FAILURES"; fi
exit $FAIL
