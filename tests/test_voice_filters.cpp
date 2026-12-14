// Ses filtreleri testi: g++ -O2 -std=c++20 -I client/src tests/test_voice_filters.cpp client/src/audio/VoiceFilters.cpp
#include "audio/VoiceFilters.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

static int failures = 0;
static void check(bool ok, const char* what, double v) {
    std::printf("%s %-58s %.2f\n", ok ? "[OK]  " : "[FAIL]", what, v);
    if (!ok) ++failures;
}
static double db(double p) { return 10.0 * std::log10(p + 1e-20); }
static double energy(const std::vector<float>& x, size_t a, size_t b) {
    double e = 0;
    for (size_t i = a; i < b && i < x.size(); ++i) e += double(x[i]) * x[i];
    return e;
}

constexpr int R = 48000;
constexpr float PI = 3.14159265f;

// Speech-like: 140 Hz fundamental + harmonics (formant-like amplitudes), slow amplitude envelope
static std::vector<float> voiced(int n, float amp, int fadeIn) {
    std::vector<float> v(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const float t = float(i) / R;
        const float f0 = 140.0f * (1.0f + 0.04f * std::sin(2 * PI * 3.0f * t));
        float s = 0;
        for (int h = 1; h <= 30; ++h) {
            const float f = f0 * h;
            if (f > 7000) break;
            const float form = std::exp(-std::pow((f - 700) / 400.0f, 2)) + 0.6f * std::exp(-std::pow((f - 1800) / 500.0f, 2)) +
                               0.25f * std::exp(-std::pow((f - 3000) / 700.0f, 2)) + 0.05f;
            s += form / h * std::sin(2 * PI * f * t + h);
        }
        const float env = 0.75f + 0.25f * std::sin(2 * PI * 4.0f * t);
        const float fi = fadeIn > 0 ? std::min(1.0f, float(i) / fadeIn) : 1.0f;
        v[size_t(i)] = amp * s * env * fi * 0.35f;
    }
    return v;
}

// Keyboard key: <1 ms rise, ≈12 ms decay broadband noise burst (slightly resonant)
static void addClick(std::vector<float>& x, size_t at, float amp, std::mt19937& rng) {
    std::normal_distribution<float> nd(0, 1);
    float prev = 0;
    for (int i = 0; i < R * 30 / 1000 && at + size_t(i) < x.size(); ++i) {
        const float env = std::min(1.0f, i / 30.0f) * std::exp(-float(i) / (R * 0.012f));
        float w = nd(rng);
        const float hp = w - 0.6f * prev;   // treble weighted
        prev = w;
        x[at + size_t(i)] += amp * env * hp;
    }
}

int main() {
    std::mt19937 rng(7);
    const int L = TransientSuppressor::kLatency;

    // 1) Bit exact pass through without impulses (except delay)
    {
        TransientSuppressor ts;
        std::vector<float> in = voiced(R, 0.3f, R / 20), out = in;   // 50 ms soft start
        for (size_t i = 0; i < out.size(); i += 480) ts.process(out.data() + i, int(std::min<size_t>(480, out.size() - i)));
        double err = 0;
        for (size_t i = 2000; i + L < in.size(); ++i) err = std::max(err, double(std::fabs(out[i + L] - in[i])));
        check(err < 1e-3, "a signal without transients passes undamaged (largest difference)", err);
        check(ts.transientsDetected() <= 1, "no false triggering in continuous speech (except the start)", ts.transientsDetected());
    }

    // 2) Keyboard while speaking: how much click energy drops, how well speech is kept
    for (int level = 1; level <= 2; ++level) {
        TransientSuppressor ts;
        ts.setLevel(level);
        const std::vector<float> speech = voiced(R * 3, 0.25f, 0);
        std::vector<float> clicks(speech.size(), 0.0f);
        std::vector<size_t> at;
        for (size_t p = size_t(R * 0.3); p < speech.size() - R / 10; p += size_t(R * 0.17)) {
            addClick(clicks, p, 0.35f, rng);
            at.push_back(p);
        }
        std::vector<float> mix(speech.size());
        for (size_t i = 0; i < mix.size(); ++i) mix[i] = speech[i] + clicks[i];
        std::vector<float> out = mix;
        for (size_t i = 0; i < out.size(); i += 480) ts.process(out.data() + i, int(std::min<size_t>(480, out.size() - i)));
        // gecikmeyi geri al
        std::vector<float> o(out.size(), 0.0f);
        for (size_t i = 0; i + L < out.size(); ++i) o[i] = out[i + L];

        double clickIn = 0, clickRes = 0, spIn = 0, spErr = 0;
        for (size_t p : at) {
            for (size_t i = p; i < p + R * 30 / 1000; ++i) {
                clickIn += double(clicks[i]) * clicks[i];
                const double res = double(o[i]) - speech[i];
                clickRes += res * res;
            }
        }
        // speech parts between clicks
        for (size_t k = 0; k + 1 < at.size(); ++k)
            for (size_t i = at[k] + R * 60 / 1000; i < at[k + 1]; ++i) {
                spIn += double(speech[i]) * speech[i];
                const double d = double(o[i]) - speech[i];
                spErr += d * d;
            }
        char buf[128];
        std::snprintf(buf, sizeof buf, "level %d: click suppression during speech (dB)", level);
        const double red = db(clickIn) - db(clickRes);
        check(red > (level == 1 ? 9.0 : 12.0), buf, red);   // bins where speech dominates are not touched
        std::snprintf(buf, sizeof buf, "level %d: speech undistorted outside clicks (SNR dB)", level);
        const double snr = db(spIn) - db(spErr);
        check(snr > 25.0, buf, snr);
        std::snprintf(buf, sizeof buf, "level %d: clicks detected (expected %zu)", level, at.size());
        check(ts.transientsDetected() >= at.size() * 8 / 10 && ts.transientsDetected() <= at.size() + 2, buf, ts.transientsDetected());
    }

    // 2b) Keyboard in silence (clicks only)
    for (int level = 1; level <= 2; ++level) {
        TransientSuppressor ts;
        ts.setLevel(level);
        std::vector<float> clicks(size_t(R) * 2, 0.0f);
        for (size_t p = size_t(R * 0.3); p < clicks.size() - R / 10; p += size_t(R * 0.2)) addClick(clicks, p, 0.2f, rng);
        std::vector<float> out = clicks;
        for (size_t i = 0; i < out.size(); i += 480) ts.process(out.data() + i, 480);
        char buf[128];
        std::snprintf(buf, sizeof buf, "level %d: click suppression in silence (dB)", level);
        const double red = db(energy(clicks, 0, clicks.size() - L)) - db(energy(out, L, out.size()));
        check(red > (level == 1 ? 12.0 : 20.0), buf, red);
    }

    // 3) Sudden speech onset from silence: is the energy of the first 80 ms kept
    {
        TransientSuppressor ts;
        ts.setLevel(2);
        std::vector<float> sig(static_cast<size_t>(R), 0.0f);
        const std::vector<float> v = voiced(R / 2, 0.3f, 48);  // a vowel opening in 1 ms (hard onset)
        for (size_t i = 0; i < v.size(); ++i) sig[size_t(R / 4) + i] = v[i];
        std::vector<float> out = sig;
        for (size_t i = 0; i < out.size(); i += 480) ts.process(out.data() + i, 480);
        const size_t a = size_t(R / 4);
        const double ein = energy(sig, a, a + R * 80 / 1000);
        const double eout = energy(out, a + L, a + L + R * 80 / 1000);
        check(db(ein) - db(eout) < 1.5, "loss in the first 80 ms of a hard speech onset (dB)", db(ein) - db(eout));
    }

    // 4) High pass
    {
        auto gainAt = [](float f) {
            HighPassFilter hp;
            std::vector<float> x(static_cast<size_t>(R));
            for (int i = 0; i < R; ++i) x[size_t(i)] = std::sin(2 * PI * f * i / R);
            const double ein = energy(x, R / 2, R);
            hp.process(x.data(), R);
            return db(energy(x, R / 2, R)) - db(ein);
        };
        check(gainAt(25) < -35, "25 Hz desk vibration suppression (dB)", gainAt(25));
        check(gainAt(50) < -15, "50 Hz hum suppression (dB)", gainAt(50));
        check(gainAt(200) > -0.5, "200 Hz speech pass-through (dB)", gainAt(200));
    }

    // 5) Level gate (threshold −45 dBFS)
    {
        auto through = [](float levelDb) {
            LevelGate g;
            g.set(true, -45);
            std::normal_distribution<float> nd(0, 1);
            std::mt19937 r2(3);
            const float amp = std::pow(10.0f, levelDb / 20.0f);
            std::vector<float> x(static_cast<size_t>(R));
            for (auto& s : x) s = amp * nd(r2);
            const double ein = energy(x, R / 2, R);
            g.process(x.data(), R);
            return db(energy(x, R / 2, R)) - db(ein);
        };
        check(through(-30) > -0.5, "near voice (−30 dB) passes (dB)", through(-30));
        check(through(-60) < -30, "far voice (−60 dB) is attenuated (dB)", through(-60));
        check(through(-52) < -18, "7 dB below the threshold is attenuated (dB)", through(-52));
        check(through(-43) > -1.0, "2 dB above the threshold passes (dB)", through(-43));
    }

    std::printf(failures ? "\n%d tests FAILED\n" : "\nAll tests passed\n", failures);
    return failures ? 1 : 0;
}
