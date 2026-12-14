#include "NoiseSuppressor.h"

#include <cstring>

#ifdef TELSIZ_HAVE_RNNOISE
extern "C" {
#include <rnnoise.h>
}
#endif

NoiseSuppressor::NoiseSuppressor() {
#ifdef TELSIZ_HAVE_RNNOISE
    st_ = rnnoise_create(nullptr);
#endif
}

NoiseSuppressor::~NoiseSuppressor() {
#ifdef TELSIZ_HAVE_RNNOISE
    if (st_) rnnoise_destroy(st_);
#endif
}

bool NoiseSuppressor::available() {
#ifdef TELSIZ_HAVE_RNNOISE
    return true;
#else
    return false;
#endif
}

float NoiseSuppressor::process(float* samples) {
#ifdef TELSIZ_HAVE_RNNOISE
    if (!st_) return -1.0f;
    // RNNoise expects float in int16 scale
    for (int i = 0; i < kFrameSize; ++i) tmp_[i] = samples[i] * 32768.0f;
    const float vad = rnnoise_process_frame(st_, tmp_, tmp_);
    const float wet = strength_;
    const float dry = 1.0f - strength_;
    constexpr float inv = 1.0f / 32768.0f;
    // RNNoise output is delayed by one frame (10 ms); delay the dry signal too so there is no phase shift
    for (int i = 0; i < kFrameSize; ++i) {
        const float in = samples[i];
        samples[i] = tmp_[i] * inv * wet + dry_[i] * dry;
        dry_[i] = in;
    }
    return vad;
#else
    (void)samples;
    return -1.0f;
#endif
}
