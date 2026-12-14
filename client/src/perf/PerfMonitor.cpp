#include "perf/PerfMonitor.h"
#include "perf/PerfSourcesAudio.h"
#include "perf/PerfSourcesVideo.h"

#include <QAbstractEventDispatcher>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSysInfo>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <cstring>

#include "audio/AudioEngine.h"
#include "net/ControlClient.h"
#include "net/FileTransferManager.h"
#include "net/MediaTransport.h"
#include "video/StreamReceiver.h"
#include "video/StreamSender.h"

using namespace perf;

namespace {
constexpr uint64_t kClosedPeriodNs = 1'900'000'000ull;   // panel closed: ~2 s (onSlowTick comes every 1 s; every second turn)
constexpr uint64_t kOpenPeriodNs = 900'000'000ull;       // panel open: ~1 s
constexpr uint64_t kGpuPeriodNs = 1'900'000'000ull;      // GPU: abone varken ~2 sn

inline void setName(char (&dst)[24], const std::string& s) {
    std::strncpy(dst, s.c_str(), sizeof(dst) - 1);
    dst[sizeof(dst) - 1] = 0;
}
inline void setName(char (&dst)[24], const char* s) {
    std::strncpy(dst, s, sizeof(dst) - 1);
    dst[sizeof(dst) - 1] = 0;
}

QVariant mv(const MVal& m) {
    QVariantMap o;
    o["v"] = m.valid() ? QVariant(m.v) : QVariant();   // null if invalid: NOT 0
    o["s"] = QString::fromLatin1(stateName(m.s));
    return o;
}
const char* domainKey(int d) {
    static const char* k[] = {"system", "network", "audio", "video", "ui"};
    return d >= 0 && d < kDomains ? k[d] : "?";
}
const char* evName(Ev e) {
    switch (e) {
    case Ev::HealthBusy: return "health_busy";
    case Ev::HealthProblem: return "health_problem";
    case Ev::HealthRecovered: return "health_recovered";
    case Ev::Reconnected: return "reconnect_attempt";
    case Ev::DeviceLost: return "device_lost";
    case Ev::DeviceRecovered: return "device_recovered";
    case Ev::MicMissing: return "mic_missing";
    case Ev::DecoderStalled: return "decoder_stalled";
    case Ev::UiBlock: return "ui_block";
    }
    return "?";
}
const char* seriesKey(int i) {
    static const char* k[] = {"procCpu", "sysCpu", "privateMB", "ramPct", "rttMs", "pingLoss", "udpTxKbps",
                              "udpRxKbps", "dspBudget", "uiFrameP95Ms", "rxFps", "gpu3DProc", "gpu3DSys"};
    return i >= 0 && i < kSeriesCount ? k[i] : "?";
}
}  // namespace

PerfMonitor::PerfMonitor(QObject* parent) : QObject(parent) {
    // development/test: TELSIZ_PERF_GPU=1 -> GPU subscription WITHOUT the panel (imitates a non-UI consumer such as Adaptive Engine)
    if (qEnvironmentVariableIntValue("TELSIZ_PERF_GPU") == 1) acquireGpu();
    // development/test: TELSIZ_PERF_DIAG=<file> -> write the diagnostic report after 8 s (privacy review)
    if (const QString p = qEnvironmentVariable("TELSIZ_PERF_DIAG"); !p.isEmpty())
        QTimer::singleShot(8000, this, [this, p] {
            QFile f(p);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(diagnosticsJson().toUtf8());
        });
    if (const QString p = qEnvironmentVariable("TELSIZ_PERF_LOG"); !p.isEmpty()) {
        log_ = std::make_unique<QFile>(p);
        if (!log_->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) log_.reset();
    }
    // Main thread busyness: the time the event loop stays awake (DirectConnection; only reads the clock)
    if (auto* d = QAbstractEventDispatcher::instance()) {
        connect(d, &QAbstractEventDispatcher::awake, this, [this] { ui_.onAwake(audiometrics::nowNs()); }, Qt::DirectConnection);
        connect(d, &QAbstractEventDispatcher::aboutToBlock, this, [this] { ui_.onAboutToBlock(audiometrics::nowNs()); },
                Qt::DirectConnection);
    }
}

PerfMonitor::~PerfMonitor() {
    while (observers_ > 0) detach();
}

void PerfMonitor::attachWindow(QQuickWindow* w) {
    win_ = w;
    // On the render thread (DirectConnection): no lock/allocation; only clock read + atomic histogram.
    // These hooks do NOT request rendering; with the window hidden no frames come and the value becomes Inactive.
    connect(w, &QQuickWindow::beforeSynchronizing, this, [this] { ui_.onBeforeSync(audiometrics::nowNs()); }, Qt::DirectConnection);
    connect(w, &QQuickWindow::frameSwapped, this, [this] { ui_.onFrameSwapped(audiometrics::nowNs()); }, Qt::DirectConnection);
}

void PerfMonitor::setDetailed(bool on) {
    if (detailed_ == on) return;
    detailed_ = on;
    if (observers_ > 0) {   // show the new key set at once (measurement is not repeated, built from the current snapshot)
        summary_ = buildSummary(detailed_);
        emit summaryChanged();
    }
}

void PerfMonitor::attach() {
    if (observers_++ == 0) gpu_.acquire();
    emit observersChanged();
    lastTickNs_ = 0;   // measure at once
    tick();
}

void PerfMonitor::detach() {
    if (observers_ <= 0) return;
    if (--observers_ == 0) {
        gpu_.release();
        summary_.clear();
    }
    emit observersChanged();
}

void PerfMonitor::tick() {
    const uint64_t now = audiometrics::nowNs();
    const uint64_t period = observers_ > 0 ? kOpenPeriodNs : kClosedPeriodNs;
    if (lastTickNs_ && now - lastTickNs_ < period) return;
    lastTickNs_ = now;

    PerfInputs in;
    in.nowNs = now;
    in.wallMs = QDateTime::currentMSecsSinceEpoch();
    in.observers = observers_;
    in.tickCostNs = lastCostNs_;
    collectInputs(in, now);
    col_.process(in);
    lastCostNs_ = audiometrics::nowNs() - now;
    tickCost_.record(lastCostNs_);

    if (observers_ > 0) {
        summary_ = buildSummary(detailed_);
        emit summaryChanged();
    }
    if (log_) {   // development: write the summary even when closed (cost only with this environment variable)
        QVariantMap m = observers_ > 0 && detailed_ ? summary_ : buildSummary(true);
        m["tickCostUs"] = double(lastCostNs_) / 1000.0;
        m["observers"] = observers_;
        log_->write(QJsonDocument::fromVariant(m).toJson(QJsonDocument::Compact) + '\n');
        log_->flush();
    }
}

void PerfMonitor::collectInputs(PerfInputs& in, uint64_t now) {
    in.core = sys_.sampleCore(now);

    // GPU: with a subscriber sample every ~2 s; in between the last value is carried (the collector watches its age → goes stale)
    in.gpuSubscribed = gpu_.subscribers() > 0;
    if (!in.gpuSubscribed) {
        in.gpu = gpu_.sample(now);   // no subscriber → all Inactive (cheap)
        lastGpuNs_ = 0;
    } else {
        if (!lastGpuNs_ || now - lastGpuNs_ >= kGpuPeriodNs) {
            lastGpu_ = gpu_.sample(now);
            lastGpuNs_ = now;
        }
        in.gpu = lastGpu_;
    }

    // ---- network
    InNet& n = in.net;
    n.connState = src_.connectionState ? src_.connectionState() : -1;
    n.reconnects = src_.reconnects ? src_.reconnects() : 0;
    if (src_.control) {
        n.tcpTx = src_.control->tcpBytesOut();
        n.tcpRx = src_.control->tcpBytesIn();
    }
    if (src_.files) {
        n.fileDown = src_.files->bytesDownTotal();
        n.fileUp = src_.files->bytesUpTotal();
    }
    if (const auto tr = src_.transport ? src_.transport() : nullptr; tr && tr->isOpen()) {
        n.haveTransport = true;
        n.udpConfirmed = tr->confirmed();
        n.rttMs = tr->rttMs();
        n.rttVarMs = tr->rttVarMs();
        n.pingLossPct = tr->lossPercent();
        n.udpTx = tr->bytesSent();
        n.udpRx = tr->bytesReceived();
        n.pktTx = tr->packetsSent();
        n.pktRx = tr->packetsReceived();
        n.sendFail = tr->sendFailures();
    }

    // ---- ses
    InAudio& a = in.audio;
    if (src_.audio)
        collectAudio(a, *src_.audio, src_.inVoice && src_.inVoice(), src_.speakers ? src_.speakers() : 0);

    // ---- video sender
    if (src_.sender) collectVideoTx(in.vtx, *src_.sender, observers_ > 0);

    // ---- video receivers: under the lock ONLY atomic reads + raw bucket copy (percentiles computed outside)
    if (src_.forEachReceiver) {
        src_.forEachReceiver([&](quint32 id, const StreamReceiver& r) {
            if (in.rxCount >= kMaxRx) {
                ++in.rxOverflow;
                return;
            }
            collectRx(in.rx[size_t(in.rxCount++)], id, r);
        });
    }

    // ---- interface
    {
        bool visible = false;
        if (win_) {
            const auto vis = win_->visibility();
            visible = win_->isVisible() && vis != QWindow::Minimized && vis != QWindow::Hidden;
        }
        ui_.fill(in.ui, win_ != nullptr, visible);
    }
}

QVariantMap PerfMonitor::buildSummary(bool detailed) const {
    const PerfSnapshot& s = col_.latest();
    const HealthState& h = col_.health();
    QVariantMap m;
    QVariantMap hs;
    for (int d = 0; d < kDomains; ++d) hs[QString::fromLatin1(domainKey(d))] = QString::fromLatin1(healthName(h.domain[size_t(d)]));
    m["health"] = hs;
    m["signals"] = int(h.active);
    m["seq"] = qint64(s.seq);
    m["intervalMs"] = double(s.intervalNs) / 1e6;
    m["connState"] = s.net.connState;
    m["reconnects"] = qint64(s.net.reconnects);
    auto put = [&](const char* k, const MVal& v) { m[QString::fromLatin1(k)] = mv(v); };
    put("procCpu", s.sys.procCpuPct); put("sysCpu", s.sys.sysCpuPct); put("workingSet", s.sys.workingSetMB);
    put("ramPct", s.sys.ramUsedPct);
    put("gpuProc3D", s.sys.gpuProc[0]);
    // With detail off (default) only the keys the summary lines need are built: lowers the QVariantMap cost
    if (detailed) {
        put("privateMB", s.sys.privateMB); put("ramAvail", s.sys.ramAvailMB);
        put("battery", s.sys.batteryPct); put("onAc", s.sys.onAc);
        static const char* eng[] = {"3D", "Copy", "Encode", "Decode"};
        for (int i = 1; i < kEngCount; ++i) put((std::string("gpuProc") + eng[i]).c_str(), s.sys.gpuProc[i]);
        for (int i = 0; i < kEngCount; ++i) put((std::string("gpuSys") + eng[i]).c_str(), s.sys.gpuSys[i]);
        put("vramLocal", s.sys.vramLocalMB); put("vramShared", s.sys.vramSharedMB);
        m["logicalCpus"] = s.sys.logicalCpus;
        put("rttVar", s.net.rttVarMs); put("udpOk", s.net.udpOk);
        put("udpTxPps", s.net.udpTxPps); put("udpRxPps", s.net.udpRxPps);
        put("sendFail", s.net.sendFailPerS); put("tcpTx", s.net.tcpTxKbps); put("tcpRx", s.net.tcpRxKbps);
        put("fileDown", s.net.fileDownKbps); put("fileUp", s.net.fileUpKbps);
        put("capP50", s.audio.capP50Us); put("capP95", s.audio.capP95Us); put("capP99", s.audio.capP99Us);
        put("playP50", s.audio.playP50Us); put("playP95", s.audio.playP95Us); put("playP99", s.audio.playP99Us);
        put("dspP95", s.audio.dspP95Us);
        put("glitch", s.audio.glitchPerS); put("jbLost", s.audio.jbLostPerS); put("jbLate", s.audio.jbLatePerS);
        put("jbPlc", s.audio.jbPlcPerS); put("jbFec", s.audio.jbFecPerS);
    }
    put("rtt", s.net.rttMs); put("pingLoss", s.net.pingLossPct);
    put("udpTx", s.net.udpTxKbps); put("udpRx", s.net.udpRxKbps);
    put("audioActive", s.audio.active);
    put("dspBudget", s.audio.dspBudgetPct); put("jbDelayP95", s.audio.jbDelayP95Ms); put("audioTx", s.audio.txKbps);
    m["remotes"] = s.audio.remotes; m["speakers"] = s.audio.speakers; m["jbBuffered"] = s.audio.jbBufferedFrames;
    m["deviceLost"] = qint64(s.audio.deviceLost); m["deviceRecovered"] = qint64(s.audio.deviceRecovered);
    m["inputMissing"] = s.audio.inputMissing; m["micMuted"] = s.audio.micMuted; m["deafened"] = s.audio.deafened;
    m["aec"] = s.audio.aecActive; m["ns"] = s.audio.noiseSuppressionOn; m["audioFec"] = s.audio.fecCfg;
    m["audioBitrate"] = s.audio.cfgBitrateKbps; m["audioProfile"] = s.audio.profile;
    put("vtxActive", s.vtx.active); put("vtxFps", s.vtx.fpsActual); put("vtxFpsTarget", s.vtx.fpsTarget);
    put("vtxKbps", s.vtx.kbpsActual); put("vtxKbpsTarget", s.vtx.kbpsTarget); put("vtxEncodeP95", s.vtx.encodeP95Us);
    put("vtxEncodeP99", s.vtx.encodeP99Us); put("vtxC2sP95", s.vtx.c2sP95Us); put("vtxC2sP99", s.vtx.c2sP99Us);
    put("vtxCaptureP95", s.vtx.captureProcP95Us); put("vtxConvertP95", s.vtx.convertP95Us);
    put("vtxPaceP95", s.vtx.paceDelayP95Us); put("vtxKeyframes", s.vtx.keyframesPerS); put("vtxDropped", s.vtx.droppedPerS);
    m["vtxW"] = s.vtx.width; m["vtxH"] = s.vtx.height; m["vtxEncoder"] = QString::fromUtf8(s.vtx.encoder);
    m["vtxCapture"] = QString::fromUtf8(s.vtx.capture); m["vtxGpuPath"] = s.vtx.gpuPath; m["vtxDegraded"] = s.vtx.degraded;
    QVariantList rx;
    for (int i = 0; i < s.vrxCount; ++i) {
        const auto& r = s.vrx[size_t(i)];
        if (!r.used) continue;
        QVariantMap o;
        o["w"] = r.width; o["h"] = r.height; o["hw"] = r.hw;
        o["fps"] = mv(r.fps); o["kbps"] = mv(r.kbps); o["decodeP95"] = mv(r.decodeP95Us); o["decodeP99"] = mv(r.decodeP99Us);
        o["transferP95"] = mv(r.transferP95Us); o["queueWaitP95"] = mv(r.queueWaitP95Us); o["dropped"] = mv(r.droppedPerS);
        o["nack"] = mv(r.nackPerS); o["rtx"] = mv(r.rtxPerS); o["fec"] = mv(r.fecPerS); o["late"] = mv(r.latePerS);
        o["stalled"] = mv(r.stalled);
        rx.push_back(o);
    }
    m["rx"] = rx;
    m["rxOverflow"] = s.vrxOverflow;
    put("uiVisible", s.ui.visible); put("uiFrameP95", s.ui.frameP95Ms); put("uiRenderP95", s.ui.renderP95Ms);
    put("uiIdle", s.ui.idle); put("uiBusyMax", s.ui.mainBusyMaxMs);
    if (detailed) {
        put("uiFrameP50", s.ui.frameP50Ms); put("uiFrameP99", s.ui.frameP99Ms); put("uiFps", s.ui.framesPerS);
        put("uiLongFrames", s.ui.longFramesPerS); put("uiActiveFps", s.ui.activeFps); put("uiIdleGaps", s.ui.idleGapsPerS);
        put("uiBlocks50", s.ui.mainBlocks50); put("uiBlocks100", s.ui.mainBlocks100);
        put("monitorCost", s.monitorCostUs);
    }
    m["historySpanSec"] = col_.history().spanMs() / 1000.0;
    return m;
}

QVariantList PerfMonitor::history(const QString& series) const {
    int idx = -1;
    for (int i = 0; i < kSeriesCount; ++i)
        if (series == QLatin1String(seriesKey(i))) idx = i;
    QVariantList out;
    if (idx < 0) return out;
    const auto& h = col_.history();
    out.reserve(h.size());
    for (int i = 0; i < h.size(); ++i) {
        const float v = h.valueAt(i, idx);
        out.push_back(std::isnan(v) ? QVariant() : QVariant(double(v)));   // null = could not be measured
    }
    return out;
}

double PerfMonitor::historySpanSec() const { return col_.history().spanMs() / 1000.0; }

QVariantList PerfMonitor::events() const {
    QVariantList out;
    for (int i = col_.eventCount() - 1; i >= 0; --i) {   // newest first
        const EventRec& e = col_.eventAt(i);
        QVariantMap o;
        o["t"] = qint64(e.wallMs);
        o["code"] = QString::fromLatin1(evName(e.ev));
        o["domain"] = QString::fromLatin1(domainKey(int(e.domain)));
        o["value"] = e.value;
        if (e.metric) {   // reason of the state change (interface)
            o["metric"] = QString::fromLatin1(e.metric == UmMainBlock ? "ui_main_block_ms" : "ui_render_p95_ms");
            o["measured"] = e.measured;
            o["threshold"] = e.threshold;
            o["validSamples"] = int(e.validSamples);
            o["elevatedSamples"] = int(e.elevatedSamples);
            o["sustainedSec"] = int(e.sustainedSec);
        }
        out.push_back(o);
    }
    return out;
}

bool PerfMonitor::saveDiagnostics(const QUrl& url) const {
    QFile f(url.toLocalFile());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return f.write(diagnosticsJson().toUtf8()) >= 0;
}

// Local diagnostic report. Only numeric measurements, fixed codes/labels and hardware/version info.
// EXCLUDED: server address/IP, user/room names and ids, device names, message/password/token, lastError text.
QString PerfMonitor::diagnosticsJson() const {
    const PerfSnapshot& s = col_.latest();
    QJsonObject root;
    root["schema"] = 1;
    root["generatedUtc"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    root["transportEncrypted"] = src_.encrypted && src_.encrypted();   // transport encryption (NOT end to end)

    QJsonObject app;
    app["version"] = QCoreApplication::applicationVersion();
    app["qt"] = QString::fromLatin1(qVersion());
    app["os"] = QSysInfo::prettyProductName();
    app["kernel"] = QSysInfo::kernelVersion();
    app["arch"] = QSysInfo::currentCpuArchitecture();
    app["logicalCpus"] = s.sys.logicalCpus;
    // sceneGraphBackend() is set only for software/custom backends; for the default RHI, once the scene graph starts
    // rendererInterface()->graphicsApi() is the reliable source. If not started "unknown" (not empty, not invented).
    {
        QString gb = QString::fromLatin1(QQuickWindow::sceneGraphBackend().toLatin1());
        if (gb.isEmpty() && win_ && win_->rendererInterface()) {
            switch (win_->rendererInterface()->graphicsApi()) {
            case QSGRendererInterface::Direct3D11: gb = QStringLiteral("d3d11"); break;
            case QSGRendererInterface::Direct3D12: gb = QStringLiteral("d3d12"); break;
            case QSGRendererInterface::OpenGL: gb = QStringLiteral("opengl"); break;
            case QSGRendererInterface::Vulkan: gb = QStringLiteral("vulkan"); break;
            case QSGRendererInterface::Metal: gb = QStringLiteral("metal"); break;
            case QSGRendererInterface::Software: gb = QStringLiteral("software"); break;
            case QSGRendererInterface::Null: gb = QStringLiteral("null"); break;
            default: break;
            }
        }
        app["graphicsBackend"] = gb.isEmpty() ? QStringLiteral("unknown") : gb;
    }
    root["app"] = app;

    QJsonArray gpus;
    for (const auto& a : gpu_.adapters()) {
        QJsonObject g;
        g["name"] = QString::fromStdString(a.name);
        g["vendorId"] = int(a.vendorId);
        g["vramMB"] = double(a.dedicatedVramMB);
        gpus.push_back(g);
    }
    root["gpuAdapters"] = gpus;

    // last snapshot: buildSummary() holds only numeric/label fields (no free text)
    root["latest"] = QJsonObject::fromVariantMap(buildSummary(true));

    // last 60 samples (null = could not be measured)
    QJsonObject hist;
    const auto& h = col_.history();
    const int n = std::min(60, h.size());
    for (int i = 0; i < kSeriesCount; ++i) {
        QJsonArray a;
        for (int k = h.size() - n; k < h.size(); ++k) {
            const float v = h.valueAt(k, i);
            a.push_back(std::isnan(v) ? QJsonValue(QJsonValue::Null) : QJsonValue(double(v)));
        }
        hist[QString::fromLatin1(seriesKey(i))] = a;
    }
    root["history60"] = hist;

    QJsonArray evs;
    for (const QVariant& e : events()) evs.push_back(QJsonObject::fromVariantMap(e.toMap()));
    root["events"] = evs;
    root["note"] = QCoreApplication::translate("PerfMonitor", "Yerel rapor; hiçbir yere gönderilmez. Kişisel veri, adres, ad ve kimlik içermez.");
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented));
}
