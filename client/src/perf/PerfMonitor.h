#pragma once
// =============================================================================
//  PerfMonitor - lightweight central measurement collector (Qt shell)
//
//  - NO new thread/timer: AppController::onSlowTick (1 s) calls it; without subscribers it measures every
//    ~2 s, with the panel open (observers > 0) every 1 s.
//  - Sources: existing atomic counters (audio/video/transport) + SystemStats (Win32) + GpuStats (PDH/DXGI).
//    GPU measurement runs only while there is a subscriber (acquireGpu); it need not be the QML panel.
//  - Computation and health logic are in the Qt-free PerfCollector; this fills the input and bridges to QML.
//  - An OBSERVATION tool: it changes NO media parameter (bitrate, resolution, encoder, priority).
//
//  Future Adaptive/Self-Healing engines read latest()/health()/history() without depending on QML
//  (GUI thread, read only) and request GPU measurement with acquireGpu() if needed.
// =============================================================================

#include <QObject>
#include <QUrl>
#include <atomic>
#include <QVariantList>
#include <QVariantMap>
#include <functional>
#include <memory>

#include "perf/PerfCollector.h"
#include "perf/SystemStats.h"
#include "perf/UiMeter.h"

class QQuickWindow;
class QFile;
class AudioEngine;
class StreamSender;
class StreamReceiver;
class ControlClient;
class FileTransferManager;
class MediaTransport;

class PerfMonitor : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap summary READ summary NOTIFY summaryChanged)
    Q_PROPERTY(int observers READ observers NOTIFY observersChanged)
public:
    struct Sources {
        AudioEngine* audio = nullptr;
        StreamSender* sender = nullptr;
        ControlClient* control = nullptr;
        FileTransferManager* files = nullptr;
        std::function<std::shared_ptr<MediaTransport>()> transport;
        // calls ReceiverSet::forEachLocked (under lock); the callback only does atomic reads (no allocation/compute)
        std::function<void(const std::function<void(quint32, const StreamReceiver&)>&)> forEachReceiver;
        std::function<int()> connectionState;     // AppController::ConnectionState
        std::function<quint64()> reconnects;      // number of reconnects over the session
        std::function<int()> speakers;            // number of speaking users (local not included)
        std::function<bool()> inVoice;            // in a voice channel
        std::function<bool()> encrypted;          // connected and v5 (TLS + protected UDP)
    };

    explicit PerfMonitor(QObject* parent = nullptr);
    ~PerfMonitor() override;
    void setSources(Sources s) { src_ = std::move(s); }
    void attachWindow(QQuickWindow* w);

    // AppController::onSlowTick calls it (GUI thread). It sets the measurement frequency itself.
    void tick();

    // ---- QML/panel observer
    Q_INVOKABLE void attach();   // panel opened: measure every 1 s + GPU subscription + summary publishing
    Q_INVOKABLE void detach();
    Q_INVOKABLE void setDetailed(bool on);   // is "Details" open in the panel: when closed the summary holds only the line keys
    int observers() const { return observers_; }
    QVariantMap summary() const { return summary_; }
    Q_INVOKABLE QVariantList history(const QString& series) const;   // NaN = could not be measured
    Q_INVOKABLE double historySpanSec() const;                       // from the real timestamp
    Q_INVOKABLE QVariantList events() const;
    Q_INVOKABLE bool saveDiagnostics(const QUrl& file) const;       // writes only to a local file
    Q_INVOKABLE QString diagnosticsJson() const;                     // local diagnostic report (not sent to the network)

    // ---- non-UI consumers (later Adaptive/Self-Healing/game mode): independent of QML
    void acquireGpu() { gpu_.acquire(); }
    void releaseGpu() { gpu_.release(); }
    const perf::PerfSnapshot& latest() const { return col_.latest(); }
    const perf::HealthState& health() const { return col_.health(); }
    const perf::History& historyRing() const { return col_.history(); }
    const perf::PerfCollector& collector() const { return col_; }
    const perf::GpuStats& gpu() const { return gpu_; }
    const audiometrics::Histogram& tickCost() const { return tickCost_; }   // tick time (ns) distribution

signals:
    void summaryChanged();
    void observersChanged();

private:
    void collectInputs(perf::PerfInputs& in, uint64_t now);
    QVariantMap buildSummary(bool detailed) const;

    Sources src_;
    perf::PerfCollector col_;
    perf::SystemStats sys_;
    perf::GpuStats gpu_;
    perf::GpuSample lastGpu_;
    uint64_t lastGpuNs_ = 0, lastTickNs_ = 0, lastCostNs_ = 0;
    audiometrics::Histogram tickCost_;
    int observers_ = 0;
    QVariantMap summary_;
    bool detailed_ = false;
    QQuickWindow* win_ = nullptr;
    std::unique_ptr<QFile> log_;   // only TELSIZ_PERF_LOG (development/benchmark): JSONL on each measurement

    // ---- interface frame/stall measurement (hooks do NOT request rendering); idle vs real blocking: UiMeter.h
    perf::UiMeter ui_;
};
