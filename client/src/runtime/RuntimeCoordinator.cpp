#include "runtime/RuntimeCoordinator.h"

#include <algorithm>
#include <cstdio>

namespace runtime {

static_assert(healing::kMaxRx == perf::kMaxRx, "healing::kMaxRx perf::kMaxRx ile aynı olmalı");

void Coordinator::configure(const Config& c) {
    adaptMode_ = adaptive::Mode(std::clamp(c.adaptiveMode, 0, 2));
    healMode_ = healing::Mode(std::clamp(c.healingMode, 0, 2));
    resMode_ = resource::Mode(std::clamp(c.resourceMode, 0, 2));
    adaptForced_ = c.adaptiveForced;
    healForced_ = c.healingForced;
    resForced_ = c.resourceForced;
    adaptLog_ = c.adaptiveLog;
    healLog_ = c.healingLog;
    resLog_ = c.resourceLog;
}

void Coordinator::tick(Host& h) {
    runHealing(h);    // Self-Healing: after the perf sample, before Adaptive (Adaptive waits while recovery runs)
    runAdaptive(h);   // Adaptive Engine: same tick (no new timer); exits when off/idle
    runResource(h);   // Resource management: same tick; produces no quality parameter, only removes unneeded work
}

void Coordinator::shutdown(Host& h) {
    if (adaptGpu_) {
        adaptGpu_ = false;
        h.gpuSubscribe(false);
    }
}

// ------------------------------------------------------------------ modlar
bool Coordinator::setAdaptiveMode(int mode) {
    if (adaptForced_) return false;   // pinned by the TELSIZ_ADAPTIVE environment variable
    const auto m = adaptive::Mode(std::clamp(mode, 0, 2));
    if (m == adaptMode_) return false;
    adaptMode_ = m;
    return true;
}

bool Coordinator::setHealingMode(int mode, Host& h) {
    if (healForced_) return false;   // pinned by the TELSIZ_HEALING environment variable
    const auto m = healing::Mode(std::clamp(mode, 0, 2));
    if (m == healMode_) return false;
    healMode_ = m;
    if (m != healing::Mode::Active) h.revokeEncoderToken();   // HC-1
    return true;
}

bool Coordinator::setResourceMode(int mode) {
    if (resForced_) return false;   // pinned by the TELSIZ_RESOURCE environment variable
    const auto m = resource::Mode(std::clamp(mode, 0, 2));
    if (m == resMode_) return false;
    resMode_ = m;
    return true;
}

void Coordinator::setStageVisible(bool visible, Host& h) {
    if (stageVisible_ == visible) return;
    stageVisible_ = visible;
    runResource(h);   // visibility gain/cost without waiting for a tick
}

void Coordinator::setWindowState(int state, Host& h) {
    const auto w = resource::WindowState(std::clamp(state, 0, 3));
    if (w == winState_) return;
    winState_ = w;
    runResource(h);
}

// ------------------------------------------------------------------ Resource management
void Coordinator::runResource(Host& h) {
    if (resMode_ == resource::Mode::Off && resource_.mode() == resource::Mode::Off) return;   // off: cost ≈ 0
    resource::Input in;
    in.nowNs = h.nowNs();
    in.mode = resMode_;
    in.window = winState_;
    in.stageVisible = stageVisible_;
    in.streamsWatched = h.watchedStreams();
    const resource::StepResult res = resource_.step(in);
    if (res.changed) applyResource(res, h);
    if (resLog_ && res.changed) {
        const resource::Decision& d = res.want;
        char buf[160];
        std::snprintf(buf, sizeof buf, "RESOURCE mode=%d flags=0x%x why=%d apply=%d window=%d stage=%d rx=%d", int(resMode_),
                      unsigned(d.flags), int(d.why), res.apply ? 1 : 0, int(winState_), stageVisible_ ? 1 : 0, in.streamsWatched);
        h.log(buf);
    }
}

void Coordinator::applyResource(const resource::StepResult& r, Host& h) {
    // Shadow/Off: nothing applied (no indirect intervention). Active: only the difference between want and the applied state.
    const resource::Decision target = r.apply ? r.want : resource::Decision{};
    const resource::Decision prev = resApplied_;
    resApplied_ = target;

    // E1/E2: invisible streams. Decoding continues; only presentation pauses and (hardware decode) GPU->CPU transfer thins.
    const bool hid = target.has(resource::kPauseHiddenPresentation), thr = target.has(resource::kThrottleHiddenTransfer);
    if (hid != prev.has(resource::kPauseHiddenPresentation) || thr != prev.has(resource::kThrottleHiddenTransfer))
        h.applyReceiverHidden(hid, thr);

    // E3: suppress hidden interface signals (the host emits them itself when the state changes).
    h.setUiQuiet(target.has(resource::kQuietHiddenUi));
}

// ------------------------------------------------------------------ Adaptive Engine
// Reads the PerfMonitor snapshot, asks AdaptivePolicy, gives only a TEMPORARY ceiling to the sender.
// StreamSender::adaptTick is the only writer of bitrate/FPS. In Shadow no ceiling is applied (decision record only).
void Coordinator::runAdaptive(Host& h) {
    const perf::PerfSnapshot* snap = h.perfLatest();
    if (!snap) return;
    const bool streaming = h.streaming();
    // GPU measurement: only while the engine is on and streaming (subscription independent of the panel)
    const bool wantGpu = adaptMode_ != adaptive::Mode::Off && streaming;
    if (wantGpu != adaptGpu_) {
        adaptGpu_ = wantGpu;
        h.gpuSubscribe(wantGpu);
    }
    // no work when not in effect
    if (adaptMode_ == adaptive::Mode::Off && adaptive_.phase() == adaptive::Phase::Off) return;
    if (adaptMode_ != adaptive::Mode::Off && !streaming && adaptive_.phase() == adaptive::Phase::Idle) return;

    adaptive::Input in = adaptive::fromSnapshot(*snap);
    if (in.seq == 0 && streaming && adaptMode_ != adaptive::Mode::Off) return;   // no measurement yet
    in.nowNs = h.nowNs();
    in.gen = h.generation();
    in.mode = adaptMode_;
    in.streaming = streaming;
    in.recoveryHold = healHold_;   // Self-Healing encoder recovery in progress
    if (streaming) h.collectAdaptive(in);
    const adaptive::StepResult res = adaptive_.step(in);
    // generation and stream are checked again right before applying (step is in the same call; still defensive)
    if (in.gen == h.generation()) h.setPolicyCeiling(res.apply ? res.ceilKbps : 0, res.apply ? res.ceilFps : 0);

    if (adaptLog_ && adaptive_.last().tNs != adaptLastLogNs_) {
        const adaptive::Decision& d = adaptive_.last();
        adaptLastLogNs_ = d.tNs;
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "ADAPTIVE mode=%d action=%d reason=%d level=%d->%d metric=%d measured=%.3f thr=%.3f sustained=%us ceil=%d/%d apply=%d",
                      int(adaptMode_), int(d.action), int(d.reason), int(d.fromLevel), int(d.toLevel), int(d.metric), double(d.measured),
                      double(d.threshold), unsigned(d.sustainedSec), d.ceilKbps, d.ceilFps, res.apply ? 1 : 0);
        h.log(buf);
    }
}

// ------------------------------------------------------------------ Self-Healing Engine
// Detects certain faults (H1..H5), triggers the EXISTING safe recovery paths and verifies real progress.
// In Shadow only detection + reason record. Existing recovery (A-08/A-12, reconnect, IDR/NACK) works the same in every mode.
void Coordinator::runHealing(Host& h) {
    if (healMode_ == healing::Mode::Off && healing_.mode() == healing::Mode::Off) { healHold_ = false; return; }
    const uint64_t now = h.nowNs();
    h.injectFaults(now);

    healing::Input in;
    in.nowNs = now;
    in.gen = h.generation();
    in.audioEpoch = h.audioEpoch();
    in.mode = healMode_;
    h.collectHealing(in);

    if (const perf::PerfSnapshot* s = h.perfLatest()) {
        in.perfSeq = s->seq;
        constexpr uint64_t kMaxAgeNs = 6'000'000'000ull;   // with the panel closed a sample comes every ~2 s
        const bool fresh = s->seq != 0 && now >= s->tNs && now - s->tNs <= kMaxAgeNs;
        in.netValid = fresh;
        in.udpRxValid = fresh && s->net.udpRxPps.valid();
        in.udpTxValid = fresh && s->net.udpTxPps.valid();
        in.udpRxPps = s->net.udpRxPps.v;
        in.udpTxPps = s->net.udpTxPps.v;
    } else {
        in.udpOk = false;   // original behaviour: udpOk was filled only when PerfMonitor existed
    }

    if (healLog_ && now - healLastStatusNs_ >= 10'000'000'000ull) {   // development: one status line every 10 s
        healLastStatusNs_ = now;
        char buf[200];
        std::snprintf(buf, sizeof buf, "HEALING_STATUS mode=%d conn=%d udp=%d rx=%d streaming=%d audioUp=%d usable=%d", int(healMode_),
                      h.connectionState(), in.udpOk ? 1 : 0, in.nRx, in.streaming ? 1 : 0, in.audioUp ? 1 : 0, in.devUsable ? 1 : 0);
        h.log(buf);
        if (in.nRx > 0) {
            const healing::RxIn& x = in.rx[0];
            std::snprintf(buf, sizeof buf, "HEALING_RX bytes=%llu complete=%llu decoded=%llu keyReq=%llu decErr=%llu waitKey=%llu",
                          (unsigned long long)x.bytes, (unsigned long long)x.complete, (unsigned long long)x.decoded,
                          (unsigned long long)x.keyReq, (unsigned long long)x.decodeErr, (unsigned long long)x.waitKey);
            h.log(buf);
        }
    }
    const healing::StepResult res = healing_.step(in);
    healHold_ = res.hold && healMode_ == healing::Mode::Active;

    // Apply: only in Active mode and only through existing safe paths. step verified the current sample in the same call.
    using K = healing::ActKind;
    switch (res.act.kind) {
    case K::RequestAudioRecovery:
        h.requestAudioRecovery();   // existing A-08 path; device selection/mute/PTT unchanged
        break;
    case K::ReconnectControl:
        if (!h.dropControlForRecovery()) healing_.reportApplyFailed(res.act.fault, 0, now);   // on success the existing loop with backoff takes over
        break;
    case K::ArmEncoderToken:
        h.grantEncoderToken();
        break;
    case K::Rewatch:
        if (!h.rewatch(res.act.key)) healing_.reportApplyFailed(res.act.fault, res.act.key, now);
        break;
    case K::None:
        break;
    }

    if (healLog_ && healing_.last().tNs != healLastLogNs_) {
        const healing::Event& e = healing_.last();
        healLastLogNs_ = e.tNs;
        char buf[240];
        std::snprintf(buf, sizeof buf, "HEALING mode=%d fault=%d ev=%d why=%d attempt=%d measured=%.1f thr=%.1f dur=%ums act=%d",
                      int(healMode_), int(e.fault), int(e.ev), int(e.why), int(e.attempt), double(e.measured), double(e.threshold),
                      unsigned(e.durationMs), int(res.act.kind));
        h.log(buf);
    }
}

}  // namespace runtime
