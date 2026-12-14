#include "perf/PerfCollector.h"

#include <algorithm>
#include <cstring>

namespace perf {

namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr uint64_t kGpuMaxAgeNs = 6ull * 1'000'000'000ull;  // GPU is sampled every 2 s; older than 3 samples = stale

inline float fv(const MVal& m) { return m.valid() ? float(m.v) : float(kNaN); }

// One percentile from the histogram interval summary (with unit conversion). Unmeasured (not 0) without samples.
MVal pct(const HistDelta::R& r, uint64_t v, double div, uint64_t nowNs) {
    if (!r.primed || r.reset) return MVal::with(MState::Warmup, nowNs);
    if (!r.s.count) return MVal::with(MState::Unmeasured, nowNs);
    return MVal::ok(double(v) / div, nowNs);
}
void copyName(char (&dst)[24], const char (&src)[24]) {
    std::memcpy(dst, src, sizeof(dst));
    dst[sizeof(dst) - 1] = 0;
}
}  // namespace

MVal PerfCollector::rate(Delta64& d, uint64_t cur, double dtS, uint64_t nowNs, double scale) {
    const auto r = d.step(cur);
    if (!r.primed || r.reset || dtS <= 0) return MVal::with(MState::Warmup, nowNs);
    return MVal::ok(double(r.delta) * scale / dtS, nowNs);
}

void PerfCollector::resetBaselines() {
    for (Delta64* d : {&dUdpTx, &dUdpRx, &dPktTx, &dPktRx, &dSendFail, &dTcpTx, &dTcpRx, &dFileDown, &dFileUp, &aOver, &aCapOv,
                       &aRefUnd, &aLost, &aLate, &aPlc, &aFec, &aUnderPlc, &aBytes, &aPkts, &vEnc, &vKey, &vBytes, &vDrop,
                       &vPace, &vErr, &uFrames, &uLong, &uIdle})
        d->forget();
    for (HistDelta* h : {&hCap, &hPlay, &hCapInt, &hPlayInt, &hDsp, &hJbDelay, &hVCapProc, &hVConv, &hVEnc, &hVC2s, &hVPace,
                         &hUiFrame, &hUiRender})
        h->forget();
    for (auto& s : rxs_) s = RxState();
    haveReconnects_ = false;
}

const EventRec& PerfCollector::eventAt(int i) const {
    const int n = eventCount();
    return ev_[size_t((evHead_ - n + i + 2 * kEvents) % kEvents)];
}

void PerfCollector::pushEvent(Ev e, Domain d, double v, const PerfInputs& in) {
    EventRec r{in.nowNs, in.wallMs, e, d, v};
    if (d == Domain::Ui && (e == Ev::HealthBusy || e == Ev::HealthProblem || e == Ev::HealthRecovered)) {
        const auto& tr = trackers_[size_t(Domain::Ui)];
        r.metric = uiReason_.metric;
        r.measured = uiReason_.measured;
        r.threshold = uiReason_.threshold;
        r.validSamples = uint8_t(tr.validCount());
        r.elevatedSamples = uint8_t(tr.elevatedCount());
        r.sustainedSec = uint16_t(std::min<double>(65535, tr.elevatedCount() * lastIntervalS_));
    }
    ev_[size_t(evHead_)] = r;
    evHead_ = (evHead_ + 1) % kEvents;
    ++nEvents_;
}

const PerfSnapshot& PerfCollector::process(const PerfInputs& in) {
    const uint64_t now = in.nowNs;
    const double dt = lastNs_ && now > lastNs_ ? double(now - lastNs_) / 1e9 : 0;
    if (dt > 0) lastIntervalS_ = dt;
    PerfSnapshot s;
    s.seq = ++seq_;
    s.tNs = now;
    s.intervalNs = lastNs_ && now > lastNs_ ? now - lastNs_ : 0;
    s.wallMs = in.wallMs;
    s.observers = in.observers;
    lastNs_ = now;
    if (in.tickCostNs) s.monitorCostUs = MVal::ok(double(in.tickCostNs) / 1000.0, now);

    // ------------------------------------------------ sistem
    {
        SysSnap& y = s.sys;
        y.procCpuPct = in.core.procCpuPct;
        y.sysCpuPct = in.core.sysCpuPct;
        y.workingSetMB = in.core.workingSetMB;
        y.privateMB = in.core.privateMB;
        y.ramUsedPct = in.core.sysRamUsedPct;
        y.ramAvailMB = in.core.sysRamAvailMB;
        y.batteryPct = in.core.batteryPct;
        y.onAc = in.core.onAc;
        y.logicalCpus = in.core.logicalCpus;
        for (int i = 0; i < kEngCount; ++i) {
            y.gpuProc[i] = in.gpu.procEng[i].aged(now, kGpuMaxAgeNs);  // an old GPU value does not look fresh
            y.gpuSys[i] = in.gpu.sysEng[i].aged(now, kGpuMaxAgeNs);
        }
        y.vramLocalMB = in.gpu.vramLocalMB.aged(now, kGpuMaxAgeNs);
        y.vramSharedMB = in.gpu.vramSharedMB.aged(now, kGpuMaxAgeNs);
    }

    // ------------------------------------------------ network
    {
        NetSnap& n = s.net;
        const InNet& x = in.net;
        n.connState = x.connState;
        n.reconnects = x.reconnects;
        n.sendFailTotal = x.sendFail;
        // TCP / file: counters stop without a connection; the base is kept (monotonic)
        n.tcpTxKbps = rate(dTcpTx, x.tcpTx, dt, now, 8.0 / 1000.0);
        n.tcpRxKbps = rate(dTcpRx, x.tcpRx, dt, now, 8.0 / 1000.0);
        n.fileDownKbps = rate(dFileDown, x.fileDown, dt, now, 8.0 / 1000.0);
        n.fileUpKbps = rate(dFileUp, x.fileUp, dt, now, 8.0 / 1000.0);
        if (!x.haveTransport) {
            for (MVal* m : {&n.udpOk, &n.rttMs, &n.rttVarMs, &n.pingLossPct, &n.udpTxKbps, &n.udpRxKbps, &n.udpTxPps, &n.udpRxPps,
                            &n.sendFailPerS})
                *m = MVal::with(MState::Inactive, now);
            for (Delta64* d : {&dUdpTx, &dUdpRx, &dPktTx, &dPktRx, &dSendFail}) d->forget();
        } else {
            n.udpOk = MVal::ok(x.udpConfirmed ? 1 : 0, now);
            n.rttMs = x.rttMs >= 0 ? MVal::ok(x.rttMs, now) : MVal::with(MState::Unmeasured, now);
            n.rttVarMs = x.rttVarMs >= 0 ? MVal::ok(x.rttVarMs, now) : MVal::with(MState::Unmeasured, now);
            n.pingLossPct = x.pingLossPct >= 0 ? MVal::ok(x.pingLossPct, now) : MVal::with(MState::Unmeasured, now);
            n.udpTxKbps = rate(dUdpTx, x.udpTx, dt, now, 8.0 / 1000.0);
            n.udpRxKbps = rate(dUdpRx, x.udpRx, dt, now, 8.0 / 1000.0);
            n.udpTxPps = rate(dPktTx, x.pktTx, dt, now);
            n.udpRxPps = rate(dPktRx, x.pktRx, dt, now);
            n.sendFailPerS = rate(dSendFail, x.sendFail, dt, now);
        }
        if (haveReconnects_ && x.reconnects > prevReconnects_) pushEvent(Ev::Reconnected, Domain::Network, double(x.reconnects), in);
        prevReconnects_ = x.reconnects;
        haveReconnects_ = true;
    }

    // ------------------------------------------------ ses
    {
        AudioSnap& a = s.audio;
        const InAudio& x = in.audio;
        a.active = x.haveEngine ? MVal::ok(x.inVoice ? 1 : 0, now) : MVal::with(MState::Inactive, now);
        a.remotes = x.remotes;
        a.speakers = x.speakers;
        a.jbBufferedFrames = x.jbBufferedFrames;
        a.deviceLost = x.deviceLost;
        a.deviceRecovered = x.deviceRecovered;
        a.inputMissing = x.inputMissing;
        a.outputFallback = x.outputFallback;
        a.micMuted = x.micMuted;
        a.deafened = x.deafened;
        a.aecActive = x.aec;
        a.noiseSuppressionOn = x.ns;
        a.fecCfg = x.fec;
        a.cfgBitrateKbps = x.cfgBitrateKbps;
        a.profile = x.profile;
        if (x.haveEngine && prevDevLost_ && x.deviceLost > prevDevLost_) pushEvent(Ev::DeviceLost, Domain::Audio, double(x.deviceLost), in);
        if (x.haveEngine && prevDevRec_ && x.deviceRecovered > prevDevRec_) pushEvent(Ev::DeviceRecovered, Domain::Audio, double(x.deviceRecovered), in);
        if (x.haveEngine) {
            prevDevLost_ = std::max<uint64_t>(x.deviceLost, 1);
            prevDevRec_ = std::max<uint64_t>(x.deviceRecovered, 1);
        }
        if (!x.haveEngine || !x.inVoice) {
            for (MVal* m : {&a.capP50Us, &a.capP95Us, &a.capP99Us, &a.playP50Us, &a.playP95Us, &a.playP99Us, &a.capIntervalP99Us,
                            &a.playIntervalP99Us, &a.dspP95Us, &a.dspBudgetPct, &a.jbDelayP95Ms, &a.playOverPerS, &a.capOverflowPerS,
                            &a.refUnderrunPerS, &a.glitchPerS, &a.jbLostPerS, &a.jbLatePerS, &a.jbPlcPerS, &a.jbFecPerS, &a.txKbps,
                            &a.txPps})
                *m = MVal::with(MState::Inactive, now);
            // base forgotten: on rejoin the first interval is Warmup (no invented counter/histogram difference from outside the channel)
            for (Delta64* d : {&aOver, &aCapOv, &aRefUnd, &aLost, &aLate, &aPlc, &aFec, &aUnderPlc, &aBytes, &aPkts}) d->forget();
            for (HistDelta* h : {&hCap, &hPlay, &hCapInt, &hPlayInt, &hDsp, &hJbDelay}) h->forget();
        } else {
            const auto cap = hCap.step(x.cap), play = hPlay.step(x.play), ci = hCapInt.step(x.capInt), pi = hPlayInt.step(x.playInt),
                       dsp = hDsp.step(x.dsp), jd = hJbDelay.step(x.jbDelay);
            a.capP50Us = pct(cap, cap.s.p50, 1e3, now);
            a.capP95Us = pct(cap, cap.s.p95, 1e3, now);
            a.capP99Us = pct(cap, cap.s.p99, 1e3, now);
            a.playP50Us = pct(play, play.s.p50, 1e3, now);
            a.playP95Us = pct(play, play.s.p95, 1e3, now);
            a.playP99Us = pct(play, play.s.p99, 1e3, now);
            a.capIntervalP99Us = pct(ci, ci.s.p99, 1e3, now);
            a.playIntervalP99Us = pct(pi, pi.s.p99, 1e3, now);
            a.dspP95Us = pct(dsp, dsp.s.p95, 1e3, now);
            a.dspBudgetPct = pct(dsp, dsp.s.p95, 10e6 / 100.0, now);  // p95 / 10 ms budget × 100
            a.jbDelayP95Ms = pct(jd, jd.s.p95, 1e6, now);
            a.playOverPerS = rate(aOver, x.playOver, dt, now);
            a.capOverflowPerS = rate(aCapOv, x.capOverflow, dt, now);
            a.refUnderrunPerS = rate(aRefUnd, x.refUnderrun, dt, now);
            a.jbLostPerS = rate(aLost, x.jbLost, dt, now);
            a.jbLatePerS = rate(aLate, x.jbLate, dt, now);
            a.jbPlcPerS = rate(aPlc, x.jbPlc, dt, now);
            a.jbFecPerS = rate(aFec, x.jbFec, dt, now);
            const MVal up = rate(aUnderPlc, x.jbUnderrunPlc, dt, now);
            a.txKbps = rate(aBytes, x.bytesSent, dt, now, 8.0 / 1000.0);
            a.txPps = rate(aPkts, x.packetsSent, dt, now);
            // glitch = playback budget overrun + capture overflow + PLC on underrun (if all three are measurable)
            if (a.playOverPerS.valid() && a.capOverflowPerS.valid() && up.valid())
                a.glitchPerS = MVal::ok(a.playOverPerS.v + a.capOverflowPerS.v + up.v, now);
            else
                a.glitchPerS = MVal::with(MState::Warmup, now);
        }
    }

    // ------------------------------------------------ video (sender)
    {
        VideoTxSnap& v = s.vtx;
        const InVideoTx& x = in.vtx;
        v.active = MVal::ok(x.running ? 1 : 0, now);
        if (!x.running) {
            for (MVal* m : {&v.fpsActual, &v.fpsTarget, &v.kbpsActual, &v.kbpsTarget, &v.captureProcP95Us, &v.convertP95Us, &v.encodeP50Us,
                            &v.encodeP95Us, &v.encodeP99Us, &v.c2sP50Us, &v.c2sP95Us, &v.c2sP99Us, &v.paceDelayP95Us, &v.keyframesPerS,
                            &v.droppedPerS, &v.errorsPerS})
                *m = MVal::with(MState::Inactive, now);
            for (Delta64* d : {&vEnc, &vKey, &vBytes, &vDrop, &vPace, &vErr}) d->forget();
            for (HistDelta* h : {&hVCapProc, &hVConv, &hVEnc, &hVC2s, &hVPace}) h->forget();
        } else {
            v.width = x.width;
            v.height = x.height;
            v.gpuPath = x.gpuPath;
            v.degraded = x.degraded;
            copyName(v.encoder, x.encoder);
            copyName(v.capture, x.capture);
            v.keyframes = x.keyframes;
            v.encodeErrors = x.encodeErrors;
            v.encoderReopens = x.reopens;
            v.fpsTarget = x.tgtFps > 0 ? MVal::ok(x.tgtFps, now) : MVal::with(MState::Unmeasured, now);
            v.kbpsTarget = x.tgtKbps > 0 ? MVal::ok(x.tgtKbps, now) : MVal::with(MState::Unmeasured, now);
            v.fpsActual = rate(vEnc, x.framesEncoded, dt, now);
            v.kbpsActual = rate(vBytes, x.encodedBytes, dt, now, 8.0 / 1000.0);
            v.keyframesPerS = rate(vKey, x.keyframes, dt, now);
            v.droppedPerS = rate(vDrop, x.mailboxDropped + x.pacerOverflow, dt, now);
            v.errorsPerS = rate(vErr, x.encodeErrors + x.captureErrors, dt, now);
            (void)vPace;
            const auto cp = hVCapProc.step(x.captureProc), cv = hVConv.step(x.convert), en = hVEnc.step(x.encode),
                       c2 = hVC2s.step(x.c2s), pc = hVPace.step(x.pace);
            v.captureProcP95Us = pct(cp, cp.s.p95, 1, now);
            v.convertP95Us = pct(cv, cv.s.p95, 1, now);
            v.encodeP50Us = pct(en, en.s.p50, 1, now);
            v.encodeP95Us = pct(en, en.s.p95, 1, now);
            v.encodeP99Us = pct(en, en.s.p99, 1, now);
            v.c2sP50Us = pct(c2, c2.s.p50, 1, now);
            v.c2sP95Us = pct(c2, c2.s.p95, 1, now);
            v.c2sP99Us = pct(c2, c2.s.p99, 1, now);
            v.paceDelayP95Us = pct(pc, pc.s.p95, 1, now);
        }
    }

    // ------------------------------------------------ video (receivers)
    {
        s.vrxCount = std::min(in.rxCount, kMaxRx);
        s.vrxOverflow = in.rxOverflow + std::max(0, in.rxCount - kMaxRx);
        for (auto& st : rxs_) st.seen = false;
        for (int i = 0; i < s.vrxCount; ++i) {
            const InRx& x = in.rx[size_t(i)];
            RxState* st = nullptr;
            for (auto& c : rxs_)
                if (c.used && c.key == x.key) {
                    st = &c;
                    break;
                }
            if (st && st->ptr != x.ptr) {  // NEW receiver with the same id: bases invalid
                *st = RxState();
                st = nullptr;
            }
            if (!st)
                for (auto& c : rxs_)
                    if (!c.used) {
                        st = &c;
                        break;
                    }
            VideoRxSnap& o = s.vrx[size_t(i)];
            if (!st) {  // no slot (id clash etc.): count without detail
                ++s.vrxOverflow;
                continue;
            }
            st->used = st->seen = true;
            st->ptr = x.ptr;
            st->key = x.key;
            o.used = true;
            o.width = x.width;
            o.height = x.height;
            o.hw = x.hw;
            copyName(o.decoder, x.decoder);
            o.framesDecoded = x.framesDecoded;
            o.framesLost = x.framesLost;
            o.keyRequests = x.keyRequests;
            const auto bytes = st->dBytes.step(x.bytesRx), dec = st->dDecoded.step(x.framesDecoded), comp = st->dComplete.step(x.framesComplete);
            const bool okRates = bytes.ok() && dec.ok() && comp.ok() && dt > 0;
            o.fps = okRates ? MVal::ok(double(dec.delta) / dt, now) : MVal::with(MState::Warmup, now);
            o.kbps = bytes.ok() && dt > 0 ? MVal::ok(double(bytes.delta) * 8.0 / 1000.0 / dt, now) : MVal::with(MState::Warmup, now);
            // data arrives (bytes + full frames) but no decoded frame → decoder not progressing. Without data (still desktop) NOT a fault.
            o.stalled = okRates ? MVal::ok(bytes.delta > 0 && comp.delta > 0 && dec.delta == 0 ? 1 : 0, now) : MVal::with(MState::Warmup, now);
            o.droppedPerS = rate(st->dDropped, x.dropped, dt, now);
            o.nackPerS = rate(st->dNack, x.nack, dt, now);
            o.rtxPerS = rate(st->dRtx, x.rtx, dt, now);
            o.fecPerS = rate(st->dFec, x.fec, dt, now);
            o.latePerS = rate(st->dLate, x.late, dt, now);
            (void)st->dLost;
            const auto de = st->decode.step(x.decode), tr = st->transfer.step(x.transfer), qw = st->queueWait.step(x.queueWait);
            o.decodeP95Us = pct(de, de.s.p95, 1, now);
            o.decodeP99Us = pct(de, de.s.p99, 1, now);
            o.transferP95Us = pct(tr, tr.s.p95, 1, now);
            o.queueWaitP95Us = pct(qw, qw.s.p95, 1, now);
        }
        // unwatched slots are released (bases of a stopped receiver do not pile up)
        for (auto& c : rxs_)
            if (c.used && !c.seen) c = RxState();
    }

    // ------------------------------------------------ interface
    {
        UiSnap& u = s.ui;
        const InUi& x = in.ui;
        if (!x.haveWindow) {
            u.visible = MVal::with(MState::Unmeasured, now);
        } else {
            u.visible = MVal::ok(x.visible ? 1 : 0, now);
            // main thread stalls count even with the window hidden (a UI freeze can affect media timing)
            u.mainBusyMaxMs = MVal::ok(x.mainBusyMaxMs, now);
            u.mainBlocks50 = MVal::ok(double(x.blocks50), now);
            u.mainBlocks100 = MVal::ok(double(x.blocks100), now);
        }
        if (!x.haveWindow || !x.visible) {
            // Window hidden: no frames and render/animation is NOT triggered for measuring → Inactive
            const MState st = x.haveWindow ? MState::Inactive : MState::Unmeasured;
            for (MVal* m : {&u.frameP50Ms, &u.frameP95Ms, &u.frameP99Ms, &u.renderP95Ms, &u.framesPerS, &u.longFramesPerS,
                            &u.activeFps, &u.idleGapsPerS, &u.idle})
                *m = MVal::with(st, now);
            hUiFrame.forget();
            hUiRender.forget();
            uFrames.forget();
            uLong.forget();
            uIdle.forget();
        } else {
            const auto fr = hUiFrame.step(x.frame), rn = hUiRender.step(x.render);
            u.frameP50Ms = pct(fr, fr.s.p50, 1e3, now);
            u.frameP95Ms = pct(fr, fr.s.p95, 1e3, now);
            u.frameP99Ms = pct(fr, fr.s.p99, 1e3, now);
            u.renderP95Ms = pct(rn, rn.s.p95, 1e3, now);
            u.framesPerS = rate(uFrames, x.frames, dt, now);
            u.longFramesPerS = rate(uLong, x.long33, dt, now);
            u.idleGapsPerS = rate(uIdle, x.idleGaps, dt, now);
            // active frame flow: number of active frame intervals in the interval / time. If unmeasurable (warmup/reset) NO idle DECISION.
            if (fr.ok() && dt > 0) {
                u.activeFps = MVal::ok(double(fr.s.count) / dt, now);
                u.idle = MVal::ok(u.activeFps.v < th_.uiActiveFpsMin ? 1 : 0, now);
            } else {
                u.activeFps = MVal::with(MState::Warmup, now);
                u.idle = MVal::with(MState::Warmup, now);
            }
        }
    }

    // ------------------------------------------------ history
    {
        std::array<float, kSeriesCount> v;
        v.fill(float(kNaN));
        v[SerProcCpu] = fv(s.sys.procCpuPct);
        v[SerSysCpu] = fv(s.sys.sysCpuPct);
        v[SerPrivateMB] = fv(s.sys.privateMB);
        v[SerRamPct] = fv(s.sys.ramUsedPct);
        v[SerRttMs] = fv(s.net.rttMs);
        v[SerPingLoss] = fv(s.net.pingLossPct);
        v[SerUdpTxKbps] = fv(s.net.udpTxKbps);
        v[SerUdpRxKbps] = fv(s.net.udpRxKbps);
        v[SerDspBudget] = fv(s.audio.dspBudgetPct);
        v[SerUiFrameP95Ms] = fv(s.ui.frameP95Ms);
        if (s.vrxCount > 0) v[SerRxFps] = fv(s.vrx[0].fps);
        v[SerGpu3DProc] = fv(s.sys.gpuProc[kEng3D]);
        v[SerGpu3DSys] = fv(s.sys.gpuSys[kEng3D]);
        hist_.push(now, v);
    }

    snap_ = s;
    evaluateHealth(in);
    return snap_;
}

void PerfCollector::evaluateHealth(const PerfInputs& in) {
    const PerfSnapshot& s = snap_;
    const Thresholds& t = th_;
    const uint64_t now = in.nowNs;

    // ---- sistem
    Level sysL[] = {levelHigh(s.sys.sysCpuPct, t.cpuBusy, t.cpuBad), levelHigh(s.sys.ramUsedPct, t.ramBusy, t.ramBad)};
    // ---- network
    Level netL = Level::Unmeasured;
    switch (s.net.connState) {
    case 0: netL = Level::Inactive; break;       // not connected (user disconnect / not yet connected)
    case 1: netL = Level::Busy; break;           // connecting
    case 3: netL = Level::Bad; break;            // connection dropped, retrying
    case 2: {
        Level l[] = {levelHigh(s.net.rttMs, t.rttBusy, t.rttBad), levelHigh(s.net.pingLossPct, t.lossBusy, t.lossBad)};
        netL = worst(l, 2);
        break;
    }
    default: break;
    }
    // ---- ses
    Level audL = Level::Unmeasured;
    if (s.audio.active.s == MState::Inactive || (s.audio.active.valid() && s.audio.active.v < 0.5)) {
        audL = Level::Inactive;                  // not in a voice channel: a silent call/idle is not a fault, and not Normal either
    } else if (s.audio.active.valid()) {
        Level l[3] = {levelHigh(s.audio.dspBudgetPct, t.dspBusy, t.dspBad), levelHigh(s.audio.glitchPerS, 0.2, 2.0),
                      s.audio.inputMissing ? Level::Bad : Level::Unmeasured};
        audL = worst(l, 3);
    }
    // ---- video
    Level vidL = Level::Unmeasured;
    const bool txOn = s.vtx.active.valid() && s.vtx.active.v > 0.5;
    if (!txOn && s.vrxCount == 0) {
        vidL = Level::Inactive;                  // no stream / no watched stream
    } else {
        Level l[2 + kMaxRx * 2];
        int n = 0;
        if (txOn) {
            if (s.vtx.fpsTarget.valid() && s.vtx.fpsTarget.v > 0 && s.vtx.c2sP95Us.valid())
                l[n++] = levelHigh(MVal::ok(s.vtx.c2sP95Us.v / (1e6 / s.vtx.fpsTarget.v), now), t.encBusyFrac, t.encBadFrac);
            l[n++] = levelHigh(s.vtx.droppedPerS, 1.0, 10.0);
        }
        for (int i = 0; i < s.vrxCount; ++i) {
            if (!s.vrx[size_t(i)].used) continue;
            const MVal& st = s.vrx[size_t(i)].stalled;
            l[n++] = st.valid() ? (st.v > 0.5 ? Level::Bad : Level::Ok) : Level::Unmeasured;
            l[n++] = levelHigh(s.vrx[size_t(i)].droppedPerS, 2.0, 10.0);
        }
        vidL = worst(l, n);
    }
    // ---- interface
    Level uiL = Level::Unmeasured;
    if (s.ui.visible.valid() && s.ui.visible.v < 0.5) {
        uiL = Level::Inactive;                   // pencere gizli/simge durumu
    } else if (s.ui.visible.valid()) {
        // Real GUI blocking and render cost are always evaluated. The frame INTERVAL counts only while the interface is ACTIVE
        // (consecutive frame flow) with enough samples: idle waiting (Qt Quick draws only on change) is not a freeze.
        // The decision rests ONLY on verified GUI blocking (main thread busyness) and render processing cost. Frame interval/FPS
        // (uiFrame*, uiFps, uiLongFrames) are for diagnostics: render demand cannot be measured, so low frequency drawing is no problem.
        // Render cost is beforeSynchronizing -> frameSwapped: sync + draw + present call (may include vsync/GPU waits);
        // so it is read as an upper bound, and the thresholds (33/66 ms) are above the vsync period (≈16.7 ms).
        const Level lb = levelHigh(s.ui.mainBusyMaxMs, t.uiBlockBusyMs, t.uiBlockBadMs);
        const Level lr = levelHigh(s.ui.renderP95Ms, t.uiRenderBusyMs, t.uiRenderBadMs);
        const Level l2[2] = {lb, lr};
        uiL = worst(l2, 2);
        const bool blockWorse = lb >= lr;
        uiReason_.metric = blockWorse ? UmMainBlock : UmRenderP95;
        uiReason_.measured = blockWorse ? s.ui.mainBusyMaxMs.v : s.ui.renderP95Ms.v;
        const Level wl = blockWorse ? lb : lr;
        uiReason_.threshold = blockWorse ? (wl == Level::Bad ? t.uiBlockBadMs : t.uiBlockBusyMs) : (wl == Level::Bad ? t.uiRenderBadMs : t.uiRenderBusyMs);
    }

    const Level lv[kDomains] = {worst(sysL, 2), netL, audL, vidL, uiL};
    for (int d = 0; d < kDomains; ++d) {
        trackers_[size_t(d)].push(lv[d]);
        const Health h = trackers_[size_t(d)].state();
        health_.domain[size_t(d)] = h;
        if (h != lastHealth_[size_t(d)]) {
            if (h == Health::Problem) pushEvent(Ev::HealthProblem, Domain(d), 0, in);
            else if (h == Health::Busy) pushEvent(Ev::HealthBusy, Domain(d), 0, in);
            else if (h == Health::Normal && (lastHealth_[size_t(d)] == Health::Problem || lastHealth_[size_t(d)] == Health::Busy))
                pushEvent(Ev::HealthRecovered, Domain(d), 0, in);
            lastHealth_[size_t(d)] = h;
        }
    }

    // ---- sustained signals
    auto flag = [&](Signal sg, bool known, bool cond) {
        int idx = 0;
        for (uint32_t m = sg; m > 1; m >>= 1) ++idx;
        flags_[size_t(idx)].push(known, cond, now);
    };
    flag(SigSustainedCpu, s.sys.sysCpuPct.valid(), s.sys.sysCpuPct.v >= t.cpuBusy);
    flag(SigSustainedGpu, s.sys.gpuSys[kEng3D].valid(), s.sys.gpuSys[kEng3D].v >= 90.0);
    flag(SigPacketLoss, s.net.pingLossPct.valid(), s.net.pingLossPct.v >= t.lossBusy);
    const double rttSlope = slopePerSec(hist_, SerRttMs, 30ull * 1'000'000'000ull);
    flag(SigRttRising, !std::isnan(rttSlope), rttSlope > 1.0);
    flag(SigAudioUnderrunRising, s.audio.glitchPerS.valid(), s.audio.glitchPerS.v > 0);
    const bool encKnown = s.vtx.fpsTarget.valid() && s.vtx.fpsTarget.v > 0 && s.vtx.c2sP95Us.valid();
    flag(SigEncoderBacklog, encKnown, encKnown && s.vtx.c2sP95Us.v / (1e6 / s.vtx.fpsTarget.v) >= t.encBusyFrac);
    bool stKnown = false, stCond = false, dropKnown = false, dropCond = false;
    for (int i = 0; i < s.vrxCount; ++i) {
        const auto& r = s.vrx[size_t(i)];
        if (!r.used) continue;
        if (r.stalled.valid()) {
            stKnown = true;
            stCond = stCond || r.stalled.v > 0.5;
        }
        if (r.droppedPerS.valid()) {
            dropKnown = true;
            dropCond = dropCond || r.droppedPerS.v >= 1.0;
        }
    }
    if (s.vtx.droppedPerS.valid()) {
        dropKnown = true;
        dropCond = dropCond || s.vtx.droppedPerS.v > 0;
    }
    flag(SigDecoderStalled, stKnown, stCond);
    flag(SigFrameDropRising, dropKnown, dropCond);
    flag(SigUiLongBlocks, s.ui.mainBusyMaxMs.valid(), s.ui.mainBusyMaxMs.v >= t.uiBlockBusyMs);
    flag(SigMicLost, s.audio.active.valid() && s.audio.active.v > 0.5, s.audio.inputMissing);
    flag(SigNetworkDown, s.net.connState >= 0, s.net.connState == 3);
    const double memSlope = hist_.spanMs() >= 60000.0 ? slopePerSec(hist_, SerPrivateMB, 120ull * 1'000'000'000ull) : std::numeric_limits<double>::quiet_NaN();
    // Ongoing growth: 120 s slope > 0.25 MB/s AND last 40 s slope > 0.1 MB/s. After a one-off large allocation (e.g. 4K
    // buffers at stream start) the flag drops within ~40 s.
    const double memSlopeRecent = hist_.spanMs() >= 60000.0 ? slopePerSec(hist_, SerPrivateMB, 40ull * 1'000'000'000ull) : std::numeric_limits<double>::quiet_NaN();
    flag(SigMemoryGrowth, !std::isnan(memSlope) && !std::isnan(memSlopeRecent), memSlope > 0.25 && memSlopeRecent > 0.1);

    uint32_t bits = 0;
    for (int i = 0; i < int(kSignalCount); ++i) {
        if (flags_[size_t(i)].on()) bits |= 1u << i;
        health_.since[size_t(i)] = flags_[size_t(i)].sinceNs();
    }
    if ((bits & SigMicLost) && !(health_.active & SigMicLost)) pushEvent(Ev::MicMissing, Domain::Audio, 0, in);
    if ((bits & SigDecoderStalled) && !(health_.active & SigDecoderStalled)) pushEvent(Ev::DecoderStalled, Domain::Video, 0, in);
    if ((bits & SigUiLongBlocks) && !(health_.active & SigUiLongBlocks)) pushEvent(Ev::UiBlock, Domain::Ui, s.ui.mainBusyMaxMs.v, in);
    health_.active = bits;
}

}  // namespace perf
