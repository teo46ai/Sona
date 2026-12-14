#pragma once
// Interface measurement (development/benchmark). Created only when TELSIZ_UI_METRICS=<file.jsonl> is set;
// otherwise no hook, signal connection or timer is set up (zero cost in production).
//
// What it measures (JSON lines, read by scripts/bench-ui.py):
//  - startup phases (ms since process creation): main, engine, shown, first_frame, session, ...
//  - frame interval and render time percentiles, dropped frames (render thread -> lock free SPSC ring)
//  - main thread busyness: event loop awake times (awake -> aboutToBlock; no extra wakeups)
//  - main / render thread CPU time (Windows: GetThreadTimes)
//  - signal (AppController NOTIFY) and model update counts / s
//  - live QObject count (Qt tool hook qtHookData, as used by GammaRay), visual items / visible items /
//    running timers / running animations (visual tree scan; its cost is written as obj_ms)
//  - TELSIZ_UI_BENCH scenario: interaction latency (call time + time to the next frame)
// Process CPU/RSS/private memory/GPU are measured from outside so the measurement does not count its own cost.

#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <functional>
#include <cstdint>

class QJsonObject;
class QQuickWindow;
class QQmlApplicationEngine;
class QTimer;
class AppController;

namespace uimetrics {
// Called on the first line of main(): if the variable is set installs the QObject counter hook and takes the start time.
void markProcessStart();
bool enabled();
// Startup checkpoint (callable before UiMetrics exists; does nothing when measuring is off)
void checkpoint(const char* name);
}

class UiMetrics : public QObject {
    Q_OBJECT
private slots:
    void onMainLoaded();
public:
    // nullptr without the environment variable
    static UiMetrics* create(QQmlApplicationEngine* engine, AppController* app, QObject* parent);
    ~UiMetrics() override;

    void mark(const char* name);          // startup/event mark (written the first time)
    void event(const QString& name, const QJsonObject& data);   // event written every time (e.g. single instance activation)
    void attachWindow(QQuickWindow* w);

public slots:
    void onAnySignal();

private:
    UiMetrics(QQmlApplicationEngine* engine, AppController* app, const QString& path, QObject* parent);
    struct Frame { double t; double interval; double renderMs; };
    void sample();
    void drainFrames(QVector<Frame>* into);
    void objectSnapshot(QJsonObject& o);
    void write(const QJsonObject& o);
    double nowMs() const;
    void countSignals(QObject* obj, const QString& prefix);
    // senaryo (TELSIZ_UI_BENCH)
    void nextStep();
    void beginPhase(const QString& name);
    void endPhase();
    void measureAction(const QString& kind, const std::function<void()>& fn);
    void closePopups();

    QQmlApplicationEngine* engine_;
    AppController* app_;
    QPointer<QQuickWindow> win_;
    QFile out_;
    QTimer* sampleTimer_ = nullptr;
    int sampleMs_ = 1000;
    int objEvery_ = 5;
    int sampleNo_ = 0;
    QHash<QString, bool> marked_;

    // event loop busyness (main thread)
    double awakeAt_ = -1;
    double busyMs_ = 0, busyMax_ = 0;
    int busyOver16_ = 0, busyOver50_ = 0, busyOver100_ = 0;
    double phaseBusyMax_ = 0;

    // render thread -> main thread (single producer / single consumer)
    static constexpr int kRing = 8192;
    Frame ring_[kRing];
    std::atomic<uint32_t> head_{0}, tail_{0};
    std::atomic<uint32_t> ringDrops_{0};
    double syncStart_ = 0, lastSwap_ = 0;   // render thread only
    std::atomic<bool> pendingFirstFrame_{true};
    std::atomic<uint64_t> frames_{0};
    std::atomic<void*> renderThread_{nullptr};
    void* mainThread_ = nullptr;
    double lastMainCpu_ = 0, lastRenderCpu_ = 0, lastSampleAt_ = 0;
    double refreshMs_ = 1000.0 / 60.0;

    // signal counters: (sender, signal index) -> count
    QHash<quint64, int> sigCount_;
    QHash<quint64, QString> sigName_;

    // senaryo
    QStringList steps_;
    int stepIdx_ = 0;
    QString phase_;
    double phaseStart_ = 0;
    QVector<Frame> phaseFrames_;
    struct Pending { QString kind; double callMs; double t0; };
    QVector<Pending> pendingActions_;
    QVector<double> latCall_, latFrame_;
    QString latKind_;
};
