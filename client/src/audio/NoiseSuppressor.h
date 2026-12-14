#pragma once
// AI noise suppression based on RNNoise (Xiph). 48 kHz, 480 sample (10 ms) frames.

#include <cstddef>

struct DenoiseState;

class NoiseSuppressor {
public:
    static constexpr int kFrameSize = 480;

    NoiseSuppressor();
    ~NoiseSuppressor();
    NoiseSuppressor(const NoiseSuppressor&) = delete;
    NoiseSuppressor& operator=(const NoiseSuppressor&) = delete;

    static bool available();

    // samples: kFrameSize floats in [-1, 1]; processed in place.
    // Return: speech probability (0..1). -1 without RNNoise.
    float process(float* samples);

    // 0..1: 1 = full suppression, 0.5 = half mixed with the original (natural voice)
    void setStrength(float s) { strength_ = s; }

private:
    DenoiseState* st_ = nullptr;
    float strength_ = 1.0f;
    float tmp_[kFrameSize];
    float dry_[kFrameSize] = {};
};
