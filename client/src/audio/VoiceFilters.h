#pragma once
// Extra voice filters for the microphone (48 kHz mono, float [-1, 1]):
//   HighPassFilter       — desk vibration, hum, wind/breath rumble (4th order Butterworth, 80 Hz)
//   TransientSuppressor  — suppresses sudden impulse sounds such as keyboard, mouse click, desk knock even while speaking
//   LevelGate            — downward expander attenuating sounds below a set loudness (coming from far away)
// All are real time, allocation free and designed for use on the audio thread.

#include <array>
#include <complex>
#include <cstdint>
#include <vector>

class HighPassFilter {
public:
    explicit HighPassFilter(float cutoffHz = 80.0f, float sampleRate = 48000.0f);
    void process(float* x, int n);
    void reset();

private:
    struct Biquad {
        float b0, b1, b2, a1, a2;
        float z1 = 0, z2 = 0;
    };
    std::array<Biquad, 2> s_{};
};

class TransientSuppressor {
public:
    static constexpr int kFft = 256;               // 5.3 ms pencere
    static constexpr int kHop = kFft / 2;          // 2.7 ms hop
    static constexpr int kBins = kFft / 2 + 1;
    static constexpr int kLatency = kFft;          // added delay: 256 samples (5.3 ms)

    TransientSuppressor();

    // 0: off (passes through, no delay), 1: medium, 2: strong
    void setLevel(int level);
    int level() const { return level_; }

    // Processes in place; when on, the output is delayed by kLatency samples.
    void process(float* x, int n);
    void reset();

    // Test/statistics: number of transients suppressed so far
    uint32_t transientsDetected() const { return detections_; }

private:
    void processHop();
    float voicing() const;    // periodicity of the last ~32 ms (0..1)

    int level_ = 1;
    // parameters (set with setLevel)
    float onsetRatio_ = 8.0f, jumpRatio_ = 4.0f, gMin_ = 0.2f, margin_ = 1.4f;
    int holdHops_ = 14;

    std::array<float, kFft> win_{};
    std::array<float, kFft> inBuf_{};      // last kFft input samples
    int inFill_ = 0;                       // new samples since the last processing
    std::array<float, kFft> ola_{};        // overlap-add
    std::vector<float> outFifo_;
    size_t outRead_ = 0;
    size_t outWrite_ = kFft - kHop;

    std::array<std::complex<float>, kFft> buf_{};
    std::array<std::complex<float>, kFft / 2> tw_{};
    std::array<uint16_t, kFft> rev_{};
    std::array<float, kBins> ref_{};       // (continuous) spectrum before the transient
    std::array<float, kBins> gain_{};
    float prevHi_ = 0.0f, prevFull_ = 0.0f;
    static constexpr int kHist = 6;
    std::array<float, kHist> histHi_{}, histFull_{};
    int histPos_ = 0;
    int hold_ = 0;
    bool fromQuiet_ = false;
    int voiceCheck_ = 0;
    int guard_ = 0;
    uint32_t detections_ = 0;

    // history downsampled to 8 kHz for periodicity
    std::array<float, 512> dec_{};
    int decPos_ = 0;
    float decAcc_ = 0.0f;
    int decCnt_ = 0;
};

class LevelGate {
public:
    LevelGate();
    void set(bool enabled, float thresholdDb);
    void process(float* x, int n);
    bool open() const { return gain_ > 0.5f; }

private:
    bool enabled_ = false;
    float thrDb_ = -45.0f;
    float env_ = 0.0f;          // kare ortalama
    float gain_ = 1.0f;
    int holdLeft_ = 0;
    float aEnvUp_, aEnvDown_, aGainUp_, aGainDown_;
};
