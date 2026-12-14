#include "app/TrNoop.h"
#include "SoundSynth.h"

#include <algorithm>
#include <cmath>

namespace sound {
namespace {

constexpr int kRate = 48000;
constexpr float kTwoPi = 6.28318530718f;

struct Note { float freq; int startMs; float amp; };

std::vector<Note> pattern(Event e) {
    switch (e) {
    case Event::Message:     return {{1046.5f, 0, 1.0f}, {1568.0f, 85, 0.75f}};
    case Event::Mention:     return {{1318.5f, 0, 1.0f}, {1568.0f, 80, 0.9f}, {2093.0f, 160, 0.8f}};
    case Event::Join:        return {{659.3f, 0, 1.0f}, {987.8f, 90, 1.0f}};
    case Event::Leave:       return {{987.8f, 0, 1.0f}, {659.3f, 90, 1.0f}};
    case Event::Mute:        return {{587.3f, 0, 1.0f}, {440.0f, 70, 0.9f}};
    case Event::Unmute:      return {{440.0f, 0, 0.9f}, {587.3f, 70, 1.0f}};
    case Event::Connect:     return {{523.3f, 0, 1.0f}, {659.3f, 80, 1.0f}, {784.0f, 160, 1.0f}};
    case Event::Disconnect:  return {{784.0f, 0, 1.0f}, {659.3f, 80, 1.0f}, {523.3f, 160, 1.0f}};
    case Event::StreamStart: return {{784.0f, 0, 1.0f}, {1174.7f, 90, 1.0f}};
    }
    return {};
}

// Sound of a single note (mono) -> added to buf
void renderNote(Theme t, float f, float amp, int start, std::vector<float>& buf) {
    int len = 0;
    switch (t) {
    case Theme::Soft: len = kRate * 55 / 100; break;
    case Theme::Modern: len = kRate * 35 / 100; break;
    case Theme::Crystal: len = kRate * 110 / 100; break;
    case Theme::Drop: len = kRate * 28 / 100; break;
    case Theme::Classic: len = kRate * 8 / 100; break;
    }
    if (buf.size() < size_t(start + len)) buf.resize(size_t(start + len), 0.0f);
    float phase = 0;
    for (int i = 0; i < len; ++i) {
        const float tt = float(i) / kRate;
        float s = 0;
        switch (t) {
        case Theme::Soft: {
            // soft bell: sine + light 2nd and 3rd harmonics, slow attack, exponential decay
            const float env = std::min(1.0f, tt / 0.008f) * std::exp(-tt / 0.17f);
            s = env * (std::sin(kTwoPi * f * tt) + 0.18f * std::sin(kTwoPi * 2.0f * f * tt) +
                       0.05f * std::sin(kTwoPi * 3.0f * f * tt));
            s *= 0.20f;
            break;
        }
        case Theme::Modern: {
            // marimba: fast decaying FM brightness, short body
            const float env = std::min(1.0f, tt / 0.002f) * std::exp(-tt / 0.11f);
            const float index = 1.8f * std::exp(-tt / 0.025f);
            s = env * std::sin(kTwoPi * f * tt + index * std::sin(kTwoPi * 4.0f * f * tt));
            s *= 0.20f;
            break;
        }
        case Theme::Crystal: {
            // glass bell: FM with inharmonic ratio (3.5), long tail
            const float env = std::min(1.0f, tt / 0.003f) * std::exp(-tt / 0.45f);
            const float index = 2.4f * std::exp(-tt / 0.35f);
            s = env * std::sin(kTwoPi * f * tt + index * std::sin(kTwoPi * 3.5f * f * tt));
            s *= 0.12f;
            break;
        }
        case Theme::Drop: {
            // water drop: frequency sliding down fast
            const float fi = f * (1.0f + 1.3f * std::exp(-tt / 0.012f));
            phase += kTwoPi * fi / kRate;
            const float env = std::min(1.0f, tt / 0.002f) * std::exp(-tt / 0.07f);
            s = env * std::sin(phase) * 0.26f;
            break;
        }
        case Theme::Classic: {
            const int fade = kRate * 6 / 1000;
            float env = 1.0f;
            if (i < fade) env = float(i) / fade;
            else if (i > len - fade) env = float(len - i) / fade;
            s = env * std::sin(kTwoPi * f * tt) * 0.13f;
            break;
        }
        }
        buf[size_t(start + i)] += s * amp;
    }
}


// Small room reverb + peak normalization + slight stereo width
std::vector<float> finalizeMono(std::vector<float>& mono, bool reverb, int lagSamples, float gain) {
    if (reverb) {
        const int d1 = kRate * 37 / 1000, d2 = kRate * 71 / 1000;
        const size_t n0 = mono.size();
        mono.resize(n0 + size_t(d2) + kRate / 10, 0.0f);
        for (size_t i = n0 + d2 + kRate / 10; i-- > 0;) {
            float add = 0;
            if (i >= size_t(d1) && i - d1 < n0) add += mono[i - d1] * 0.16f;
            if (i >= size_t(d2) && i - d2 < n0) add += mono[i - d2] * 0.09f;
            mono[i] += add;
        }
    }
    float peak = 0;
    for (float v : mono) peak = std::max(peak, std::fabs(v));
    const float norm = peak > 1e-6f ? 0.32f / peak : 1.0f;
    std::vector<float> out(mono.size() * 2);
    for (size_t i = 0; i < mono.size(); ++i) {
        out[i * 2] = mono[i] * norm * gain;
        out[i * 2 + 1] = (i >= size_t(lagSamples) ? mono[i - size_t(lagSamples)] : 0.0f) * norm * gain;
    }
    return out;
}

// ---- building blocks of the soft sounds (added to a mono buffer)
struct Partial { float ratio, amp, decayMul; };

void ensure(std::vector<float>& b, size_t n) { if (b.size() < n) b.resize(n, 0.0f); }

// Bell/tone: sum of partials, soft attack, exponential decay
void addBell(std::vector<float>& b, float startMs, float f, float amp, float decay, float attack,
             std::initializer_list<Partial> partials, float lenSec = 0) {
    const int start = int(startMs * kRate / 1000);
    const int len = int((lenSec > 0 ? lenSec : decay * 6.0f) * kRate);
    ensure(b, size_t(start + len));
    const int attackLen = std::max(1, int(attack * kRate));
    // each partial: rotating phasor (sin/cos recursion) × constant ratio exponential decay — no sin/exp per sample
    for (const Partial& p : partials) {
        const double w = 2.0 * 3.14159265358979 * double(f) * double(p.ratio) / kRate;
        if (w >= 3.14159265358979) continue;   // above Nyquist
        const double cw = std::cos(w), sw = std::sin(w);
        const double k = std::exp(-1.0 / (double(kRate) * double(decay) * double(p.decayMul)));
        double re = 1.0, im = 0.0, env = double(amp) * double(p.amp);
        float* dst = b.data() + start;
        for (int i = 0; i < len; ++i) {
            const float att = i < attackLen ? float(i) / float(attackLen) : 1.0f;
            dst[i] += float(env * im) * att;
            const double nr = re * cw - im * sw;
            im = re * sw + im * cw;
            re = nr;
            env *= k;
            if ((i & 4095) == 4095) {   // avoid numerical drift: bring the phasor back to unit length
                const double m = 1.0 / std::sqrt(re * re + im * im);
                re *= m;
                im *= m;
            }
        }
    }
}

// Sine with sliding frequency (bubble, drop)
void addSweep(std::vector<float>& b, float startMs, float f0, float f1, float glideSec, float amp, float decay) {
    const int start = int(startMs * kRate / 1000);
    const int len = int(decay * 7.0f * kRate);
    ensure(b, size_t(start + len));
    float phase = 0;
    for (int i = 0; i < len; ++i) {
        const float t = float(i) / kRate;
        const float k = std::min(1.0f, t / glideSec);
        const float f = f0 + (f1 - f0) * (1.0f - (1.0f - k) * (1.0f - k));
        phase += kTwoPi * f / kRate;
        const float env = std::min(1.0f, t / 0.003f) * std::exp(-t / decay);
        b[size_t(start + i)] += amp * env * std::sin(phase);
    }
}

// Karplus-Strong string (harp)
void addPluck(std::vector<float>& b, float startMs, float f, float amp, float lenSec) {
    const int start = int(startMs * kRate / 1000);
    const int len = int(lenSec * kRate);
    ensure(b, size_t(start + len));
    const int period = std::max(2, int(kRate / f));
    std::vector<float> line(static_cast<size_t>(period));
    uint32_t seed = uint32_t(f * 1000.0f) | 1u;
    for (auto& v : line) {   // deterministic noise (same sound every time)
        seed = seed * 1664525u + 1013904223u;
        v = (float(seed >> 9) / float(1u << 23)) * 2.0f - 1.0f;
    }
    float prev = 0;
    for (int i = 0; i < len; ++i) {
        const size_t k = size_t(i % period);
        const float cur = line[k];
        const float next = 0.5f * (cur + line[(k + 1) % size_t(period)]) * 0.996f;
        line[k] = next;
        // smoothing: one pole low pass
        prev = prev + 0.35f * (cur - prev);
        b[size_t(start + i)] += amp * prev * std::min(1.0f, float(i) / 48.0f);
    }
}

// Soft pad arriving with a slow attack (chord), slight vibrato
void addPad(std::vector<float>& b, float f, float amp, float attack, float hold, float release, float fmIndex = 0) {
    const int len = int((attack + hold + release * 5.0f) * kRate);
    ensure(b, size_t(len));
    for (int i = 0; i < len; ++i) {
        const float t = float(i) / kRate;
        float env = t < attack ? t / attack : t < attack + hold ? 1.0f : std::exp(-(t - attack - hold) / release);
        env = env * env * (3.0f - 2.0f * std::min(env, 1.0f));   // soft curve
        const float vib = 1.0f + 0.003f * std::sin(kTwoPi * 5.0f * t);
        const float mod = fmIndex * std::sin(kTwoPi * f * 2.0f * t) * std::exp(-t / 0.6f);
        b[size_t(i)] += amp * env * std::sin(kTwoPi * f * vib * t + mod);
    }
}

} // namespace

std::vector<float> synthesize(Event e, Theme t, float gain) {
    std::vector<float> mono;
    // Crystal and Drop sound more natural an octave up; Classic keeps notes short
    const float transpose = (t == Theme::Crystal) ? 1.0f : (t == Theme::Drop ? 0.75f : 1.0f);
    for (const Note& n : pattern(e))
        renderNote(t, n.freq * transpose, n.amp, kRate * n.startMs / 1000, mono);

    const bool reverb = t == Theme::Soft || t == Theme::Crystal || t == Theme::Modern;
    // stereo: right channel delayed 0.35 ms (slight width)
    const int lag = (t == Theme::Classic) ? 0 : kRate * 35 / 100000;
    return finalizeMono(mono, reverb, lag, gain);
}

const std::vector<SoftSound>& softCatalog() {
    static const std::vector<SoftSound> c = {
        {"softnotify", QT_TRANSLATE_NOOP("Sound", "Yumuşak bildirim")}, {"kalimba", QT_TRANSLATE_NOOP("Sound", "Kalimba")},       {"windchime", QT_TRANSLATE_NOOP("Sound", "Rüzgâr çanı")},
        {"bubble", QT_TRANSLATE_NOOP("Sound", "Kabarcık")},             {"sparkle", QT_TRANSLATE_NOOP("Sound", "Pırıltı")},       {"bowl", QT_TRANSLATE_NOOP("Sound", "Şarkı söyleyen kâse")},
        {"gong", QT_TRANSLATE_NOOP("Sound", "Yumuşak gong")},           {"knock", QT_TRANSLATE_NOOP("Sound", "Tahta tık")},       {"breath", QT_TRANSLATE_NOOP("Sound", "Nefes")},
        {"drops", QT_TRANSLATE_NOOP("Sound", "Damla ikilisi")},         {"chord", QT_TRANSLATE_NOOP("Sound", "Akor")},            {"rise", QT_TRANSLATE_NOOP("Sound", "Yükselen")},
        {"fall", QT_TRANSLATE_NOOP("Sound", "Alçalan")},                {"ping", QT_TRANSLATE_NOOP("Sound", "Ping")},             {"marimba", QT_TRANSLATE_NOOP("Sound", "Marimba ikilisi")},
        {"harp", QT_TRANSLATE_NOOP("Sound", "Arp")},                    {"space", QT_TRANSLATE_NOOP("Sound", "Uzay")},            {"glass", QT_TRANSLATE_NOOP("Sound", "Cam tık")},
    };
    return c;
}

std::vector<float> synthesizeSoft(int index) {
    std::vector<float> m;
    bool reverb = true;
    const std::initializer_list<Partial> softBell = {{1.0f, 1.0f, 1.0f}, {2.0f, 0.16f, 0.6f}, {3.0f, 0.05f, 0.4f}};
    const std::initializer_list<Partial> chime = {{1.0f, 1.0f, 1.0f}, {2.76f, 0.30f, 0.5f}, {5.40f, 0.12f, 0.3f}};
    switch (index) {
    case 0:   // soft notification: two sweet notes
        addBell(m, 0, 880.0f, 1.0f, 0.22f, 0.010f, softBell);
        addBell(m, 110, 1318.5f, 0.85f, 0.28f, 0.010f, softBell);
        break;
    case 1:   // kalimba: metal tine, short bright upper partial
        addBell(m, 0, 1046.5f, 1.0f, 0.30f, 0.002f, {{1.0f, 1.0f, 1.0f}, {5.4f, 0.22f, 0.12f}, {8.9f, 0.06f, 0.06f}});
        addBell(m, 120, 1568.0f, 0.8f, 0.30f, 0.002f, {{1.0f, 1.0f, 1.0f}, {5.4f, 0.20f, 0.12f}});
        break;
    case 2:   // wind chime
        addBell(m, 0, 2093.0f, 0.8f, 0.55f, 0.002f, chime, 1.6f);
        addBell(m, 75, 2637.0f, 0.7f, 0.55f, 0.002f, chime, 1.6f);
        addBell(m, 160, 3136.0f, 0.6f, 0.55f, 0.002f, chime, 1.6f);
        addBell(m, 260, 2349.3f, 0.65f, 0.55f, 0.002f, chime, 1.6f);
        break;
    case 3:   // bubble
        addSweep(m, 0, 380.0f, 980.0f, 0.06f, 1.0f, 0.05f);
        addSweep(m, 120, 520.0f, 1250.0f, 0.05f, 0.8f, 0.045f);
        break;
    case 4:   // sparkle: fast upward arpeggio
        addBell(m, 0, 1318.5f, 0.8f, 0.22f, 0.003f, softBell);
        addBell(m, 50, 1568.0f, 0.8f, 0.22f, 0.003f, softBell);
        addBell(m, 100, 1975.5f, 0.8f, 0.24f, 0.003f, softBell);
        addBell(m, 150, 2637.0f, 0.7f, 0.30f, 0.003f, softBell);
        break;
    case 5:   // singing bowl: slight beating (two close frequencies)
        addBell(m, 0, 528.0f, 1.0f, 0.75f, 0.030f, {{1.0f, 1.0f, 1.0f}, {1.004f, 0.6f, 1.0f}, {2.71f, 0.35f, 0.6f}, {5.15f, 0.12f, 0.3f}}, 2.0f);
        break;
    case 6:   // soft gong
        addBell(m, 0, 196.0f, 1.0f, 0.55f, 0.015f, {{1.0f, 1.0f, 1.0f}, {1.48f, 0.5f, 0.8f}, {2.2f, 0.35f, 0.6f}, {2.9f, 0.2f, 0.4f}}, 1.6f);
        break;
    case 7:   // wood click
        addBell(m, 0, 880.0f, 1.0f, 0.028f, 0.0008f, {{1.0f, 1.0f, 1.0f}, {2.4f, 0.5f, 0.5f}}, 0.25f);
        addBell(m, 130, 980.0f, 0.9f, 0.028f, 0.0008f, {{1.0f, 1.0f, 1.0f}, {2.4f, 0.5f, 0.5f}}, 0.25f);
        reverb = false;
        break;
    case 8:   // breath: slowly arriving chord
        addPad(m, 440.0f, 0.5f, 0.14f, 0.12f, 0.12f);
        addPad(m, 554.4f, 0.4f, 0.14f, 0.12f, 0.12f);
        addPad(m, 659.3f, 0.35f, 0.14f, 0.12f, 0.12f);
        break;
    case 9:   // damla ikilisi
        addSweep(m, 0, 2600.0f, 1150.0f, 0.02f, 1.0f, 0.06f);
        addSweep(m, 140, 3000.0f, 1450.0f, 0.02f, 0.85f, 0.06f);
        break;
    case 10:  // chord (strum)
        addBell(m, 0, 523.3f, 0.7f, 0.40f, 0.004f, softBell);
        addBell(m, 30, 659.3f, 0.65f, 0.40f, 0.004f, softBell);
        addBell(m, 60, 784.0f, 0.6f, 0.40f, 0.004f, softBell);
        addBell(m, 90, 1046.5f, 0.55f, 0.45f, 0.004f, softBell);
        break;
    case 11:  // rising
        addBell(m, 0, 523.3f, 0.9f, 0.26f, 0.006f, softBell);
        addBell(m, 100, 587.3f, 0.9f, 0.26f, 0.006f, softBell);
        addBell(m, 200, 784.0f, 0.9f, 0.32f, 0.006f, softBell);
        break;
    case 12:  // falling
        addBell(m, 0, 784.0f, 0.9f, 0.26f, 0.006f, softBell);
        addBell(m, 100, 587.3f, 0.9f, 0.26f, 0.006f, softBell);
        addBell(m, 200, 523.3f, 0.9f, 0.32f, 0.006f, softBell);
        break;
    case 13:  // ping
        addBell(m, 0, 1760.0f, 1.0f, 0.35f, 0.004f, {{1.0f, 1.0f, 1.0f}, {2.0f, 0.08f, 0.5f}}, 1.4f);
        break;
    case 14: {  // marimba ikilisi (FM)
        for (int n = 0; n < 2; ++n) {
            const float f = n == 0 ? 784.0f : 1046.5f;
            const int start = n * kRate * 110 / 1000;
            const int len = kRate * 40 / 100;
            ensure(m, size_t(start + len));
            for (int i = 0; i < len; ++i) {
                const float t = float(i) / kRate;
                const float env = std::min(1.0f, t / 0.002f) * std::exp(-t / 0.10f);
                const float idx = 1.6f * std::exp(-t / 0.02f);
                m[size_t(start + i)] += env * std::sin(kTwoPi * f * t + idx * std::sin(kTwoPi * 4.0f * f * t));
            }
        }
        break;
    }
    case 15:  // arp
        addPluck(m, 0, 392.0f, 0.8f, 0.9f);
        addPluck(m, 60, 493.9f, 0.75f, 0.9f);
        addPluck(m, 120, 587.3f, 0.7f, 0.9f);
        addPluck(m, 180, 784.0f, 0.65f, 1.0f);
        break;
    case 16:  // space: FM pad
        addPad(m, 330.0f, 0.6f, 0.18f, 0.10f, 0.18f, 1.2f);
        addPad(m, 495.0f, 0.3f, 0.22f, 0.08f, 0.18f, 0.8f);
        break;
    case 17:  // glass click
        addBell(m, 0, 2637.0f, 0.9f, 0.10f, 0.001f, {{1.0f, 1.0f, 1.0f}, {3.5f, 0.2f, 0.4f}}, 0.6f);
        addBell(m, 90, 3520.0f, 0.8f, 0.10f, 0.001f, {{1.0f, 1.0f, 1.0f}, {3.5f, 0.2f, 0.4f}}, 0.6f);
        break;
    default:
        addBell(m, 0, 880.0f, 1.0f, 0.22f, 0.01f, softBell);
        break;
    }
    // trim trailing silence (drop below -70 dB from the end), then reverb + normalization
    float peak = 0;
    for (float v : m) peak = std::max(peak, std::fabs(v));
    size_t end = m.size();
    while (end > 0 && std::fabs(m[end - 1]) < peak * 2e-3f) --end;   // drop the tail below ≈ -54 dB
    m.resize(end);
    const size_t fade = std::min<size_t>(end, kRate / 40);           // 25 ms soft ending
    for (size_t i = 0; i < fade; ++i) m[end - 1 - i] *= float(i) / float(fade);
    return finalizeMono(m, reverb, kRate * 35 / 100000, 1.0f);
}

} // namespace sound
