#include "healing/RecoveryPolicy.h"

#include <algorithm>

namespace healing {

namespace {
constexpr size_t idx(Fault f) { return size_t(f); }
}

void State::resetAll() {
    for (auto& t : tr_) t = Track{};
    for (auto& t : rxTr_) t = Track{};
    holdUntilNs_ = 0;
}

void State::record(Fault f, int slot, Ev ev, const Track& t, float measured, float thr, uint32_t durMs, BlockWhy why, uint64_t now) {
    Event e;
    e.tNs = now;
    e.fault = f;
    e.ev = ev;
    e.why = why;
    e.attempt = uint8_t(std::min(t.failures + (ev == Ev::Acted ? 1 : 0), 255));
    e.slot = uint8_t(slot < 0 ? 0 : slot);
    e.measured = measured;
    e.threshold = thr;
    e.durationMs = durMs;
    ring_.push(e);
    last_ = e;
    switch (ev) {
    case Ev::Suspected: ++cnt_.suspected; break;
    case Ev::Cleared: ++cnt_.cleared; break;
    case Ev::WouldAct: ++cnt_.wouldAct; break;
    case Ev::Acted: ++cnt_.acted; ++cnt_.actedBy[idx(f)]; break;
    case Ev::Success: ++cnt_.success; ++cnt_.successBy[idx(f)]; break;
    case Ev::Failed: ++cnt_.failed; ++cnt_.failedBy[idx(f)]; break;
    case Ev::Cancelled: ++cnt_.cancelled; break;
    case Ev::Deferred: ++cnt_.deferred; break;
    case Ev::Blocked: ++cnt_.blocked; break;
    default: break;
    }
}

bool State::budgetOk(uint64_t now) const {
    int used = 0;
    for (uint64_t t : budget_)
        if (t != 0 && now >= t && now - t < tune_.renewNs) ++used;
    return used < std::min(tune_.budgetMax, int(budget_.size()));
}

void State::budgetUse(uint64_t now) {
    size_t oldest = 0;
    for (size_t i = 0; i < budget_.size(); ++i)
        if (budget_[i] < budget_[oldest]) oldest = i;
    budget_[oldest] = now ? now : 1;
}

bool State::userActionRequired() const {
    for (const auto& t : tr_) if (t.phase == Phase::Blocked) return true;
    for (const auto& t : rxTr_) if (t.phase == Phase::Blocked) return true;
    return false;
}

uint64_t State::cooldownLeftNs(Fault f, uint64_t now) const {
    const Track& t = tr_[idx(f)];
    return t.phase == Phase::Cooldown && t.untilNs > now ? t.untilNs - now : 0;
}

void State::deactivate(Track& t, Fault f, int slot, uint64_t now) {
    if (t.phase == Phase::Verifying) record(f, slot, Ev::Cancelled, t, 0, 0, uint32_t((now - t.actionNs) / 1'000'000), BlockWhy::None, now);
    if (t.phase == Phase::Suspected || t.phase == Phase::Verifying) { t.phase = Phase::Healthy; t.samples = 0; }
    t.expectGen = false;
}

void State::failTrack(Track& t, Fault f, int slot, uint64_t now) {
    ++t.failures;
    t.lastFailNs = now;
    record(f, slot, Ev::Failed, t, t.lastMeasured, 0, uint32_t((now - t.actionNs) / 1'000'000), BlockWhy::None, now);
    if (t.failures >= tune_.failLimit) {
        t.phase = Phase::Blocked;
        t.okSinceNs = 0;
        record(f, slot, Ev::Blocked, t, 0, 0, 0, BlockWhy::FailLimit, now);
    } else {
        uint64_t cd = tune_.cooldownBaseNs;
        for (int i = 0; i < t.failures; ++i) cd *= 3;
        toCooldown(t, now + cd);
    }
}

// General track advancer. true → an action should be proposed this tick (t already moved to Verifying).
bool State::advance(Track& t, Fault f, int slot, Cond c, float measured, float thr, const Spec& sp, const Input& in,
                    bool gap, bool genChg, bool epochChg) {
    const uint64_t now = in.nowNs;
    t.lastMeasured = measured;

    if (gap) {   // sleep / GUI freeze: durations are unreliable
        deactivate(t, f, slot, now);
    }
    if (genChg && sp.useGen) {
        if (t.phase == Phase::Suspected) { t.phase = Phase::Healthy; t.samples = 0; }
        else if (t.phase == Phase::Verifying) {
            if (t.expectGen) t.expectGen = false;   // expected result of our own action (reconnect)
            else deactivate(t, f, slot, now);
        } else if (t.phase == Phase::Blocked) {
            t.phase = Phase::Healthy; t.failures = 0;
            record(f, slot, Ev::Renewed, t, 0, 0, 0, BlockWhy::None, now);
        }
    }
    if (epochChg && sp.useEpoch && t.phase == Phase::Blocked) {
        t.phase = Phase::Healthy; t.failures = 0;
        record(f, slot, Ev::Renewed, t, 0, 0, 0, BlockWhy::None, now);
    }

    switch (t.phase) {
    case Phase::Inactive:
        t.phase = Phase::Healthy;
        [[fallthrough]];
    case Phase::Healthy:
        if (t.failures > 0 && t.lastFailNs != 0 && now - t.lastFailNs >= tune_.renewNs) t.failures = 0;
        if (c == Cond::Bad) {
            t.phase = Phase::Suspected;
            t.sinceNs = t.lastBadNs = now;
            t.samples = 1;
            record(f, slot, Ev::Suspected, t, measured, thr, 0, BlockWhy::None, now);
        }
        return false;

    case Phase::Suspected:
        if (c == Cond::Ok) {
            t.phase = Phase::Healthy; t.samples = 0;
            record(f, slot, Ev::Cleared, t, measured, thr, uint32_t((now - t.sinceNs) / 1'000'000), BlockWhy::None, now);
            return false;
        }
        if (c == Cond::Bad) {
            t.lastBadNs = now;
            ++t.samples;
            if (now - t.sinceNs < sp.spanNs || t.samples < sp.minSamples) return false;
            // Confirmed fault candidate: the condition still holds in the last sample (c == Bad)
            if (in.mode != Mode::Active || !sp.canAct) {
                record(f, slot, Ev::WouldAct, t, measured, thr, uint32_t((now - t.sinceNs) / 1'000'000), BlockWhy::None, now);
                toCooldown(t, now + tune_.shadowCooldownNs);
                t.samples = 0;
                return false;
            }
            if (sp.cannotWhy != BlockWhy::None) {
                t.phase = Phase::Blocked; t.okSinceNs = 0;
                record(f, slot, Ev::Blocked, t, measured, thr, 0, sp.cannotWhy, now);
                return false;
            }
            if (!budgetOk(now)) {
                t.phase = Phase::Blocked; t.okSinceNs = 0;
                record(f, slot, Ev::Blocked, t, measured, thr, 0, BlockWhy::Budget, now);
                return false;
            }
            budgetUse(now);
            t.phase = Phase::Verifying;
            t.actionNs = now;
            record(f, slot, Ev::Acted, t, measured, thr, 0, BlockWhy::None, now);
            return true;
        }
        if (c != Cond::Skip && t.lastBadNs != 0 && now - t.lastBadNs > sp.gapNs) {   // evidence stopped: suspicion drops
            t.phase = Phase::Healthy; t.samples = 0;
        }
        return false;

    case Phase::Verifying:
        if (c == Cond::Ok) {
            record(f, slot, Ev::Success, t, measured, thr, uint32_t((now - t.actionNs) / 1'000'000), BlockWhy::None, now);
            t.failures = 0;
            t.expectGen = false;
            toCooldown(t, now + tune_.cooldownBaseNs);
            return false;
        }
        if (c != Cond::Skip && now - t.actionNs >= sp.verifyNs) {
            t.expectGen = false;
            if (c == Cond::Defer) {   // the failure is not ours (e.g. server unreachable): the existing mechanism continues
                record(f, slot, Ev::Deferred, t, measured, thr, uint32_t((now - t.actionNs) / 1'000'000), BlockWhy::None, now);
                t.phase = Phase::Healthy; t.samples = 0;
            } else {
                failTrack(t, f, slot, now);
            }
        }
        return false;

    case Phase::Cooldown:
        if (now >= t.untilNs) { t.phase = Phase::Healthy; t.samples = 0; }
        return false;

    case Phase::Blocked:
        if (c == Cond::Ok) {
            if (t.okSinceNs == 0) t.okSinceNs = now;
            if (now - t.okSinceNs >= tune_.renewNs) {
                t.phase = Phase::Healthy; t.failures = 0; t.okSinceNs = 0;
                record(f, slot, Ev::Renewed, t, 0, 0, 0, BlockWhy::None, now);
            }
        } else if (c == Cond::Bad) {
            t.okSinceNs = 0;
        }
        return false;
    }
    return false;
}

State::Track* State::trackFor(Fault f, uint32_t key, int* slot) {
    if (f != Fault::DecoderStuck) { if (slot) *slot = 0; return &tr_[idx(f)]; }
    for (size_t i = 0; i < rxTr_.size(); ++i)
        if (rxTr_[i].key == key && key != 0) { if (slot) *slot = int(i); return &rxTr_[i]; }
    return nullptr;
}

void State::reportApplyFailed(Fault f, uint32_t key, uint64_t now) {
    int slot = 0;
    Track* t = trackFor(f, key, &slot);
    if (t && t->phase == Phase::Verifying) failTrack(*t, f, slot, now);
}

// ------------------------------------------------------------------------------------------------ ses (H1, H2)
void State::evalAudio(const Input& in, StepResult& r, bool gap, bool epochChg) {
    Track& t1 = tr_[idx(Fault::AudioUnusable)];
    Track& t2 = tr_[idx(Fault::AudioStall)];
    const uint64_t now = in.nowNs;
    if (!in.audioUp) {   // engine off / no context: turned off by the user or a permanent error (diagnostics only)
        deactivate(t1, Fault::AudioUnusable, 0, now);
        deactivate(t2, Fault::AudioStall, 0, now);
        return;
    }
    const bool capFresh = !in.capOpen || (in.capAgeMs >= 0 && in.capAgeMs <= tune_.healthyAgeMs);
    const bool playFresh = !in.playOpen || (in.playAgeMs >= 0 && in.playAgeMs <= tune_.healthyAgeMs);
    const bool fresh = capFresh && playFresh;

    // H1: a device that should be open is not and A-08 (deviceLost_) is not active
    Cond c1 = Cond::Unknown;
    if (!in.devUsable && !in.devLost) c1 = Cond::Bad;
    else if (in.devUsable && !in.devLost && fresh) c1 = Cond::Ok;
    const Spec s1{tune_.audioSpanNs, tune_.audioVerifyNs, tune_.liveGapNs, tune_.audioMinSamples, false, true, true, BlockWhy::None};

    // H2: the device is open but callbacks stopped without notice (looks at callback TIME, not recording LEVEL)
    const bool stall = (in.playOpen && in.playAgeMs > tune_.stallAgeMs) || (in.capOpen && in.capAgeMs > tune_.stallAgeMs);
    Cond c2 = Cond::Unknown;
    if (in.devLost || !in.devUsable) c2 = Cond::Unknown;   // A-08 / H1 territory
    else if (stall) c2 = Cond::Bad;
    else if (fresh) c2 = Cond::Ok;
    const Spec s2 = s1;
    if (c2 == Cond::Bad && r.act.kind != ActKind::None) c2 = Cond::Skip;

    // Do not issue two actions at once: H1 has priority; H2 only if H1 has no action
    if (advance(t1, Fault::AudioUnusable, 0, c1, 0, 1, s1, in, gap, false, epochChg)) {
        r.act = {ActKind::RequestAudioRecovery, Fault::AudioUnusable, 0};
        return;
    }
    const float age = float(std::max(in.capOpen ? in.capAgeMs : 0, in.playOpen ? in.playAgeMs : 0));
    if (advance(t2, Fault::AudioStall, 0, c2, age, float(tune_.stallAgeMs), s2, in, gap, false, epochChg)) {
        if (r.act.kind == ActKind::None) r.act = {ActKind::RequestAudioRecovery, Fault::AudioStall, 0};
    }
}

// ------------------------------------------------------------------------------------------------ UDP (H3)
void State::evalUdp(const Input& in, StepResult& r, bool newPerf, bool gap, bool genChg) {
    Track& t = tr_[idx(Fault::UdpDead)];
    Cond c = Cond::Skip;
    float rx = float(in.udpRxPps);
    if (in.userDisc) deactivate(t, Fault::UdpDead, 0, in.nowNs);   // the user disconnected on purpose
    if (newPerf) {
        c = Cond::Unknown;
        if (!in.netValid || in.userDisc) c = Cond::Unknown;
        else if (!in.connected) c = (t.phase == Phase::Verifying) ? Cond::Defer : Cond::Unknown;
        else if (in.udpRxValid && in.udpRxPps > 0) c = Cond::Ok;
        else if (in.udpOk && in.udpRxValid && in.udpRxPps == 0 && in.udpTxValid && in.udpTxPps > 0) c = Cond::Bad;
    }
    if (c == Cond::Bad && r.act.kind != ActKind::None) c = Cond::Skip;   // one action per step
    // Reconnecting while streaming cuts the stream (rewatch/stream do not restart): no automatic action
    const Spec sp{tune_.udpSpanNs, tune_.udpVerifyNs, tune_.perfGapNs, tune_.udpMinSamples, true, false, true,
                  in.ownStream ? BlockWhy::UserAction : BlockWhy::None};
    if (advance(t, Fault::UdpDead, 0, c, rx, 0, sp, in, gap, genChg, false)) {
        t.expectGen = true;   // teardownSession will increase the generation: expected
        r.act = {ActKind::ReconnectControl, Fault::UdpDead, 0};
    }
}

// ------------------------------------------------------------------------------------------------ encoder (H4)
void State::evalEncoder(const Input& in, StepResult& r, bool newPerf, bool gap, bool genChg) {
    Track& t = tr_[idx(Fault::EncoderFatal)];
    const uint64_t now = in.nowNs;
    if (!in.streaming) {
        holdUntilNs_ = 0;   // HC-3: stream ended, the post-action wait must not leak into the warm-up of a new stream
        deactivate(t, Fault::EncoderFatal, 0, now);
        t.havePrev = false;
        if (t.phase == Phase::Blocked || t.phase == Phase::Cooldown) { t.phase = Phase::Healthy; t.failures = 0; }
        return;
    }
    if (genChg || !t.havePrev) {   // new stream: base counters
        if (genChg) {
            holdUntilNs_ = 0;   // HC-3
            if (t.phase == Phase::Verifying) deactivate(t, Fault::EncoderFatal, 0, now);
            t.phase = Phase::Healthy; t.failures = 0; t.samples = 0;
        }
        t.base[0] = in.fatalRecTotal;
        t.prev[0] = in.encErrTotal;
        t.prev[1] = in.framesEncTotal;
        t.havePrev = true;
        return;
    }
    if (gap) deactivate(t, Fault::EncoderFatal, 0, now);

    if (in.mode == Mode::Active) {
        // Token consumption = the encoder hit a fatal error and was reopened in place (encoding thread)
        if (in.fatalRecTotal > t.base[0]) {
            t.base[0] = in.fatalRecTotal;
            if (t.phase != Phase::Verifying) {
                budgetUse(now);
                t.phase = Phase::Verifying;
                t.actionNs = now;
                t.base[1] = in.framesEncTotal;
                record(Fault::EncoderFatal, 0, Ev::Acted, t, float(in.encErrTotal - std::min(in.encErrTotal, t.prev[0])), 10, 0, BlockWhy::None, now);
            }
        }
        switch (t.phase) {
        case Phase::Verifying:
            holdUntilNs_ = now + 5'000'000'000ull;
            if (in.framesEncTotal > t.base[1]) {   // real progress
                record(Fault::EncoderFatal, 0, Ev::Success, t, 0, 0, uint32_t((now - t.actionNs) / 1'000'000), BlockWhy::None, now);
                t.failures = 0;
                toCooldown(t, now + tune_.cooldownBaseNs);
            } else if (now - t.actionNs >= tune_.encVerifyNs) {
                failTrack(t, Fault::EncoderFatal, 0, now);
            }
            break;
        case Phase::Cooldown:
            if (now >= t.untilNs) t.phase = Phase::Healthy;
            break;
        case Phase::Healthy:
        case Phase::Inactive:
        case Phase::Suspected:
            t.phase = Phase::Healthy;
            if (in.encTokens == 0 && t.failures < tune_.failLimit && budgetOk(now)) {
                r.act = {ActKind::ArmEncoderToken, Fault::EncoderFatal, 0};   // not an action, preparation: no budget consumption
                ++cnt_.armed;
            }
            break;
        case Phase::Blocked:
            break;
        }
    } else {
        // Shadow: sign of a fatal error (errors rising, encoded frames not) → only a "would have" record
        const Spec sp{tune_.encSpanNs, tune_.encVerifyNs, tune_.perfGapNs, tune_.encMinSamples, true, false, false, BlockWhy::None};
        if (newPerf && in.txValid) {
            Cond c;
            const uint64_t dErr = in.encErrTotal >= t.prev[0] ? in.encErrTotal - t.prev[0] : 0;
            const uint64_t dEnc = in.framesEncTotal >= t.prev[1] ? in.framesEncTotal - t.prev[1] : 0;
            c = (dErr > 0 && dEnc == 0) ? Cond::Bad : (dEnc > 0 ? Cond::Ok : Cond::Unknown);
            t.prev[0] = in.encErrTotal;
            t.prev[1] = in.framesEncTotal;
            advance(t, Fault::EncoderFatal, 0, c, float(dErr), 1, sp, in, false, false, false);
        } else {
            advance(t, Fault::EncoderFatal, 0, Cond::Skip, 0, 1, sp, in, false, false, false);
        }
        t.base[0] = in.fatalRecTotal;
    }
    if (t.phase != Phase::Verifying) { t.prev[0] = in.encErrTotal; t.prev[1] = in.framesEncTotal; }
}

// ------------------------------------------------------------------------------------------------ decoder (H5)
void State::evalDecoders(const Input& in, StepResult& r, bool newPerf, bool gap, bool genChg) {
    const uint64_t now = in.nowNs;
    std::array<bool, kMaxRx> seen{};
    const int n = std::min(in.nRx, kMaxRx);
    for (int i = 0; i < n; ++i) {
        const RxIn& x = in.rx[size_t(i)];
        if (!x.used || x.key == 0) continue;
        int slot = -1;
        for (int k = 0; k < kMaxRx; ++k) if (rxTr_[size_t(k)].key == x.key) { slot = k; break; }
        if (slot < 0)
            for (int k = 0; k < kMaxRx; ++k) if (rxTr_[size_t(k)].key == 0) { slot = k; rxTr_[size_t(k)] = Track{}; rxTr_[size_t(k)].key = x.key; break; }
        if (slot < 0) continue;   // table full (kMaxRx): the rest are not tracked
        seen[size_t(slot)] = true;
        Track& t = rxTr_[size_t(slot)];

        if (t.id != x.id) {   // new receiver object
            const bool expected = t.phase == Phase::Verifying;   // kendi yeniden izlememiz
            if (!expected) { if (t.phase == Phase::Suspected) { t.phase = Phase::Healthy; t.samples = 0; } }
            t.id = x.id;
            t.havePrev = false;
            t.base[0] = x.decoded;
        }
        Cond c = Cond::Skip;
        if (newPerf) {
            c = Cond::Unknown;
            if (x.valid) {
                if (t.phase == Phase::Verifying) {
                    c = x.decoded > t.base[0] ? Cond::Ok : Cond::Unknown;
                } else if (t.havePrev && x.bytes >= t.prev[0] && x.decoded >= t.prev[2]) {
                    const uint64_t dBytes = x.bytes - t.prev[0];
                    const uint64_t dComplete = x.complete >= t.prev[1] ? x.complete - t.prev[1] : 0;
                    const uint64_t dDecoded = x.decoded - t.prev[2];
                    const uint64_t dKey = x.keyReq >= t.prev[3] ? x.keyReq - t.prev[3] : 0;
                    const uint64_t dErr = x.decodeErr >= t.prev[4] ? x.decodeErr - t.prev[4] : 0;
                    const uint64_t dWait = x.waitKey >= t.prev[5] ? x.waitKey - t.prev[5] : 0;
                    // Fault candidate: processable data came but no frame came out and the decoder asks for recovery (IDR).
                    // A decoder receiving no data (dBytes == 0) is healthy.
                    if (dBytes > 0 && dDecoded == 0 && (dComplete > 0 || dWait > 0 || dErr > 0) && dKey > 0) c = Cond::Bad;
                    else c = Cond::Ok;
                }
                t.prev = {x.bytes, x.complete, x.decoded, x.keyReq, x.decodeErr, x.waitKey};
                t.havePrev = true;
            }
        }
        // useGen=false (HC-2): the generation also increases with starting/stopping one's own stream; receivers are unaffected. On a
        // session change the watches drop (the track is reset on the "no longer watched" path), the receiver id (serial) is enough.
        const Spec sp{tune_.decSpanNs, tune_.decVerifyNs, tune_.perfGapNs, tune_.decMinSamples, false, false, true, BlockWhy::None};
        if (c == Cond::Bad && r.act.kind != ActKind::None) c = Cond::Skip;   // one action per step
        if (advance(t, Fault::DecoderStuck, slot, c, float(x.keyReq), 1, sp, in, gap, genChg, false)) {
            t.base[0] = x.decoded;
            t.havePrev = false;
            r.act = {ActKind::Rewatch, Fault::DecoderStuck, x.key};
        }
    }
    for (int k = 0; k < kMaxRx; ++k) {   // streams no longer watched
        Track& t = rxTr_[size_t(k)];
        if (t.key != 0 && !seen[size_t(k)]) {
            deactivate(t, Fault::DecoderStuck, k, now);
            t = Track{};
        }
    }
}

// ------------------------------------------------------------------------------------------------ main step
StepResult State::step(const Input& in) {
    StepResult r;
    const uint64_t now = in.nowNs;
    if (in.mode != mode_) {
        const bool first = !haveStep_;
        mode_ = in.mode;
        resetAll();
        if (!first) { Track dummy; record(Fault::None, 0, Ev::ModeChanged, dummy, float(uint8_t(mode_)), 0, 0, BlockWhy::None, now); }
    }
    ++cnt_.evals;
    if (mode_ == Mode::Off) { lastStepNs_ = now; haveStep_ = true; return r; }

    const bool gap = haveStep_ && now > lastStepNs_ && now - lastStepNs_ > tune_.stepGapNs;
    lastStepNs_ = now;
    haveStep_ = true;
    const bool newPerf = !havePerf_ || in.perfSeq != lastSeq_;
    lastSeq_ = in.perfSeq;
    havePerf_ = true;
    const bool genChg = haveGen_ && in.gen != gen_;
    gen_ = in.gen; haveGen_ = true;
    const bool epochChg = haveEpoch_ && in.audioEpoch != epoch_;
    epoch_ = in.audioEpoch; haveEpoch_ = true;

    evalAudio(in, r, gap, epochChg);
    evalUdp(in, r, newPerf, gap, genChg);
    evalEncoder(in, r, newPerf, gap, genChg);
    evalDecoders(in, r, newPerf, gap, genChg);

    r.hold = now < holdUntilNs_ || tr_[idx(Fault::EncoderFatal)].phase == Phase::Verifying;
    return r;
}

}  // namespace healing
