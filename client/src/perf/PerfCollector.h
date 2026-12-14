#pragma once
// =============================================================================
//  PerfCollector - produces PerfSnapshot / health / history from raw source values (no Qt)
//
//  PerfMonitor (Qt shell) reads the sources and fills PerfInputs; this class does the delta/ratio/percentile
//  computation, handles reset and validity, the health indicators and the history.
//  All runs on ONE thread (GUI); input collection (under lock) is separate from computation (outside).
//
//  Concurrency note: inputs are read from relaxed atomics of different threads; a snapshot is NOT
//  a FULLY SYNCHRONOUS measurement. Ratios are computed over the tick interval; no consistency is expected from one sample.
//  Labels: "RTT variation" is not voice jitter; "UDP ping loss" is not media packet loss.
// =============================================================================

#include <array>
#include <cstdint>

#include "perf/PerfHealth.h"
#include "perf/PerfSnapshot.h"
#include "perf/SystemStats.h"

namespace perf {

constexpr int kMaxRx = 8;  // limit of simultaneously watched streams (more are counted, without detail)

// ------------------------------------------------------------------ snapshot
struct SysSnap {
    MVal procCpuPct, sysCpuPct, workingSetMB, privateMB, ramUsedPct, ramAvailMB, batteryPct, onAc;
    MVal gpuProc[kEngCount], gpuSys[kEngCount];  // Sona process / whole system (SEPARATE)
    MVal vramLocalMB, vramSharedMB;              // Sona
    int logicalCpus = 0;
};

struct NetSnap {
    int connState = -1;  // AppController::ConnectionState (0 none, 1 connecting, 2 connected, 3 reconnecting); -1 unknown
    MVal udpOk;          // 1/0
    MVal rttMs, rttVarMs, pingLossPct;  // UDP ping RTT / RTT variation (rttvar) / UDP PING loss (not media loss)
    MVal udpTxKbps, udpRxKbps, udpTxPps, udpRxPps, sendFailPerS;
    MVal tcpTxKbps, tcpRxKbps, fileDownKbps, fileUpKbps;
    uint64_t reconnects = 0, sendFailTotal = 0;
};

struct AudioSnap {
    MVal active;  // 1 in a voice channel / 0 not
    MVal capP50Us, capP95Us, capP99Us, playP50Us, playP95Us, playP99Us;
    MVal capIntervalP99Us, playIntervalP99Us;
    MVal dspP95Us, dspBudgetPct, jbDelayP95Ms;
    MVal playOverPerS, capOverflowPerS, refUnderrunPerS, glitchPerS;
    MVal jbLostPerS, jbLatePerS, jbPlcPerS, jbFecPerS;
    MVal txKbps, txPps;
    int remotes = 0, speakers = 0, jbBufferedFrames = 0;
    uint64_t deviceLost = 0, deviceRecovered = 0;
    bool inputMissing = false, outputFallback = false, micMuted = false, deafened = false;
    bool aecActive = false, noiseSuppressionOn = false, fecCfg = false;
    int cfgBitrateKbps = 0, profile = 0;  // profile: 0 normal, 1 music, 2 low latency
};

struct VideoTxSnap {
    MVal active;
    int width = 0, height = 0;
    MVal fpsActual, fpsTarget, kbpsActual, kbpsTarget;
    char encoder[24] = {}, capture[24] = {};
    bool gpuPath = false, degraded = false;
    MVal captureProcP95Us, convertP95Us, encodeP50Us, encodeP95Us, encodeP99Us;
    MVal c2sP50Us, c2sP95Us, c2sP99Us, paceDelayP95Us;  // local path: capture → pacer queue (NOT end to end)
    MVal keyframesPerS, droppedPerS, errorsPerS;
    uint64_t keyframes = 0, encodeErrors = 0, encoderReopens = 0;
};

struct VideoRxSnap {
    bool used = false;
    int width = 0, height = 0, hw = -1;  // hw: -1 unknown, 0 software, 1 hardware
    char decoder[24] = {};
    MVal fps, kbps, decodeP95Us, decodeP99Us, transferP95Us, queueWaitP95Us;  // local decode path
    MVal droppedPerS, nackPerS, rtxPerS, fecPerS, latePerS;
    MVal stalled;  // 1: data arrives but no decoded frame
    uint64_t framesDecoded = 0, framesLost = 0, keyRequests = 0;
};

struct UiSnap {
    MVal visible;  // window visible and active
    // frameP*: ACTIVE frame interval (<= 250 ms; idle gaps excluded) — a diagnostic measure, NOT active render latency.
    MVal frameP50Ms, frameP95Ms, frameP99Ms, renderP95Ms, framesPerS, longFramesPerS;  // pencere gizliyken Inactive
    MVal activeFps;      // active (consecutive) frames/s
    MVal idleGapsPerS;   // idle gaps/s (information; not a problem)
    MVal idle;           // 1 = interface idle (no active frame flow): frame interval does NOT enter the health decision
    MVal mainBusyMaxMs, mainBlocks50, mainBlocks100;  // main thread stalls within the interval
};

struct PerfSnapshot {
    uint64_t seq = 0, tNs = 0, intervalNs = 0;
    int64_t wallMs = 0;  // for the report only (the clock may jump); NOT used in calculations
    SysSnap sys;
    NetSnap net;
    AudioSnap audio;
    VideoTxSnap vtx;
    std::array<VideoRxSnap, kMaxRx> vrx;
    int vrxCount = 0, vrxOverflow = 0;
    UiSnap ui;
    MVal monitorCostUs;  // tick time of the collector (self measurement)
    int observers = 0;
};

// ------------------------------------------------------------------ girdiler (ham)
struct InNet {
    int connState = -1;
    bool haveTransport = false, udpConfirmed = false;
    double rttMs = -1, rttVarMs = -1;
    int pingLossPct = -1;  // -1 bilinmiyor
    uint64_t udpTx = 0, udpRx = 0, pktTx = 0, pktRx = 0, sendFail = 0;
    uint64_t tcpTx = 0, tcpRx = 0, fileDown = 0, fileUp = 0, reconnects = 0;
};

struct InAudio {
    bool inVoice = false, haveEngine = false;
    HistDelta::Raw cap, play, capInt, playInt, dsp, jbDelay;
    uint64_t playOver = 0, capOverflow = 0, refUnderrun = 0, jbLost = 0, jbLate = 0, jbPlc = 0, jbUnderrunPlc = 0, jbFec = 0;
    uint64_t bytesSent = 0, packetsSent = 0, deviceLost = 0, deviceRecovered = 0;
    int remotes = 0, speakers = 0, jbBufferedFrames = 0, cfgBitrateKbps = 0, profile = 0;
    bool inputMissing = false, outputFallback = false, micMuted = false, deafened = false, aec = false, ns = false, fec = false;
};

struct InVideoTx {
    bool running = false;
    HistDelta::Raw captureProc, convert, encode, c2s, pace;
    uint64_t framesEncoded = 0, keyframes = 0, encodedBytes = 0, mailboxDropped = 0, pacerOverflow = 0, encodeErrors = 0,
             captureErrors = 0, reopens = 0;
    int tgtKbps = 0, tgtFps = 0, width = 0, height = 0;
    bool degraded = false, gpuPath = false, haveInfo = false;
    char encoder[24] = {}, capture[24] = {};
};

struct InRx {
    const void* ptr = nullptr;  // identity: a new receiver with the same id → delta bases reset
    uint32_t key = 0;
    HistDelta::Raw decode, transfer, queueWait;
    uint64_t bytesRx = 0, framesComplete = 0, framesDecoded = 0, framesLost = 0, keyRequests = 0, fec = 0, nack = 0, rtx = 0, late = 0,
             dropped = 0;
    int width = 0, height = 0, hw = -1;
    char decoder[24] = {};
};

struct InUi {
    bool haveWindow = false, visible = false;
    HistDelta::Raw frame, render;  // frame: active frame intervals ONLY (<= 250 ms, µs); render: sync->swap cost (µs)
    uint64_t frames = 0, long33 = 0;   // total swaps; those of the active intervals > 33 ms
    uint64_t idleGaps = 0;             // more than 250 ms between two swaps: idle wait (NOT counted as freeze/stutter)
    double mainBusyMaxMs = 0;  // in this interval (UiFrameStats read-and-reset)
    uint64_t blocks50 = 0, blocks100 = 0;  // in this interval
};

struct PerfInputs {
    uint64_t nowNs = 0;
    int64_t wallMs = 0;
    CoreSample core;
    GpuSample gpu;
    bool gpuSubscribed = false;
    InNet net;
    InAudio audio;
    InVideoTx vtx;
    std::array<InRx, kMaxRx> rx;
    int rxCount = 0, rxOverflow = 0;
    InUi ui;
    int observers = 0;
    uint64_t tickCostNs = 0;  // time of the previous tick
};

// ------------------------------------------------------------------ history
enum Series {
    SerProcCpu = 0, SerSysCpu, SerPrivateMB, SerRamPct, SerRttMs, SerPingLoss, SerUdpTxKbps, SerUdpRxKbps,
    SerDspBudget, SerUiFrameP95Ms, SerRxFps, SerGpu3DProc, SerGpu3DSys, kSeriesCount
};
using History = PerfHistory<120, kSeriesCount>;

// Event ring (warnings): codes, no free text (privacy; the interface translates)
enum class Ev : uint8_t {
    HealthBusy = 1, HealthProblem, HealthRecovered, Reconnected, DeviceLost, DeviceRecovered, MicMissing, DecoderStalled, UiBlock
};
struct EventRec {
    uint64_t tNs = 0;
    int64_t wallMs = 0;
    Ev ev = Ev::HealthBusy;
    Domain domain = Domain::System;
    double value = 0;
    // Reason of a state change (8.2): metric that triggered it, measured value, threshold, valid/elevated samples in the window
    uint8_t metric = 0;        // UiMetric
    double measured = 0, threshold = 0;
    uint8_t validSamples = 0, elevatedSamples = 0;
    uint16_t sustainedSec = 0; // approximate time the condition held (elevated samples × interval)
};
enum UiMetric : uint8_t { UmNone = 0, UmMainBlock, UmRenderP95 };

class PerfCollector {
public:
    static constexpr int kEvents = 32;

    // Processes one tick and updates snapshot/health/history.
    const PerfSnapshot& process(const PerfInputs& in);

    const PerfSnapshot& latest() const { return snap_; }
    const HealthState& health() const { return health_; }
    const History& history() const { return hist_; }
    int eventCount() const { return nEvents_ < kEvents ? nEvents_ : kEvents; }
    const EventRec& eventAt(int i) const;  // 0 = oldest
    void setThresholds(const Thresholds& t) { th_ = t; }
    const Thresholds& thresholds() const { return th_; }
    // New session (reconnect / user change): forget delta bases. History is kept.
    void resetBaselines();

private:
    struct RxState {
        bool used = false, seen = false;
        const void* ptr = nullptr;
        uint32_t key = 0;
        Delta64 dBytes, dDecoded, dComplete, dLost, dFec, dNack, dRtx, dLate, dDropped;
        HistDelta decode, transfer, queueWait;
    };
    MVal rate(Delta64& d, uint64_t cur, double dtS, uint64_t nowNs, double scale = 1.0);
    void pushEvent(Ev e, Domain d, double v, const PerfInputs& in);
    void evaluateHealth(const PerfInputs& in);

    PerfSnapshot snap_;
    HealthState health_;
    History hist_;
    Thresholds th_ = defaultThresholds();
    uint64_t lastNs_ = 0, seq_ = 0;
    std::array<EventRec, kEvents> ev_{};
    struct { uint8_t metric = 0; double measured = 0, threshold = 0; } uiReason_;   // worst component of the interface level
    double lastIntervalS_ = 1;
    int nEvents_ = 0, evHead_ = 0;

    // delta durumu
    Delta64 dUdpTx, dUdpRx, dPktTx, dPktRx, dSendFail, dTcpTx, dTcpRx, dFileDown, dFileUp;
    Delta64 aOver, aCapOv, aRefUnd, aLost, aLate, aPlc, aFec, aUnderPlc, aBytes, aPkts;
    HistDelta hCap, hPlay, hCapInt, hPlayInt, hDsp, hJbDelay;
    Delta64 vEnc, vKey, vBytes, vDrop, vPace, vErr;
    HistDelta hVCapProc, hVConv, hVEnc, hVC2s, hVPace;
    std::array<RxState, kMaxRx> rxs_{};
    HistDelta hUiFrame, hUiRender;
    Delta64 uFrames, uLong, uIdle;
    uint64_t prevReconnects_ = 0, prevDevLost_ = 0, prevDevRec_ = 0;
    bool haveReconnects_ = false;

    // health
    std::array<HealthTracker, kDomains> trackers_{};
    std::array<Health, kDomains> lastHealth_{};
    std::array<SustainedFlag, kSignalCount> flags_{};
};

}  // namespace perf
