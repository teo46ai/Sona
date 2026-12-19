#include "UiMetrics.h"

#include "AppController.h"

#include <QAbstractEventDispatcher>
#include <QAbstractItemModel>
#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMetaMethod>
#include <QPropertyAnimation>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QWheelEvent>
#include <QElapsedTimer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QSet>
#include <QThread>
#include <QPointer>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>

#ifdef _WIN32
#include <windows.h>
#endif

// Qt tool hook (used by GammaRay / the Qt Creator debugger, called in QObject constructor/destructor).
// Installed only while measuring is enabled. Array indexes as in qhooks_p.h: AddQObject = 3, RemoveQObject = 4.
QT_BEGIN_NAMESPACE
extern quintptr Q_CORE_EXPORT qtHookData[];
QT_END_NAMESPACE

namespace {
using Clock = std::chrono::steady_clock;
Clock::time_point g_start;
double g_procOffsetMs = 0;       // time from process creation to entering main()
bool g_enabled = false;
std::atomic<int64_t> g_liveObjects{0};
using HookFn = void (*)(QObject*);
HookFn g_prevAdd = nullptr, g_prevRemove = nullptr;

void hookAdd(QObject* o) {
    g_liveObjects.fetch_add(1, std::memory_order_relaxed);
    if (g_prevAdd) g_prevAdd(o);
}
void hookRemove(QObject* o) {
    g_liveObjects.fetch_sub(1, std::memory_order_relaxed);
    if (g_prevRemove) g_prevRemove(o);
}

double msSinceStart() {
    return g_procOffsetMs + std::chrono::duration<double, std::milli>(Clock::now() - g_start).count();
}

double pct(QVector<double> v, double p) {
    if (v.isEmpty()) return 0;
    std::sort(v.begin(), v.end());
    const int i = std::clamp(int(std::ceil(p / 100.0 * v.size())) - 1, 0, int(v.size()) - 1);
    return v[i];
}

double r2(double v) { return std::round(v * 100.0) / 100.0; }

// Startup checkpoints before the UiMetrics object exists: name + time; written once the object is created
QVector<QPair<QString, double>> g_early;

#ifdef _WIN32
double threadCpuMs(void* h) {
    if (!h) return 0;
    FILETIME c, e, k, u;
    if (!GetThreadTimes(HANDLE(h), &c, &e, &k, &u)) return 0;
    auto f = [](const FILETIME& t) { return double((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10000.0; };
    return f(k) + f(u);
}
void* openCurrentThread() {
    return OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentThreadId());
}
#else
double threadCpuMs(void*) { return 0; }
void* openCurrentThread() { return nullptr; }
#endif
}  // namespace

namespace uimetrics {
void markProcessStart() {
    g_start = Clock::now();
    g_enabled = !qEnvironmentVariableIsEmpty("TELSIZ_UI_METRICS");
    if (!g_enabled) return;
#ifdef _WIN32
    FILETIME c, e, k, u, now;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
        GetSystemTimePreciseAsFileTime(&now);
        auto f = [](const FILETIME& t) { return int64_t((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
        g_procOffsetMs = double(f(now) - f(c)) / 10000.0;
    }
#endif
    // QObject counter (chains an earlier hook if present)
    g_prevAdd = reinterpret_cast<HookFn>(qtHookData[3]);
    g_prevRemove = reinterpret_cast<HookFn>(qtHookData[4]);
    qtHookData[3] = reinterpret_cast<quintptr>(&hookAdd);
    qtHookData[4] = reinterpret_cast<quintptr>(&hookRemove);
}
bool enabled() { return g_enabled; }
void checkpoint(const char* name) {
    if (g_enabled) g_early.push_back({QString::fromLatin1(name), msSinceStart()});
}
}  // namespace uimetrics

// =====================================================================================================
UiMetrics* UiMetrics::create(QQmlApplicationEngine* engine, AppController* app, QObject* parent) {
    if (!g_enabled) return nullptr;
    return new UiMetrics(engine, app, qEnvironmentVariable("TELSIZ_UI_METRICS"), parent);
}

UiMetrics::UiMetrics(QQmlApplicationEngine* engine, AppController* app, const QString& path, QObject* parent)
    : QObject(parent), engine_(engine), app_(app), out_(path) {
    out_.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
    mainThread_ = openCurrentThread();
    if (const int ms = qEnvironmentVariableIntValue("TELSIZ_UI_METRICS_MS"); ms >= 100) sampleMs_ = ms;
    if (qEnvironmentVariableIsSet("TELSIZ_UI_METRICS_OBJ")) objEvery_ = qEnvironmentVariableIntValue("TELSIZ_UI_METRICS_OBJ");

    write(QJsonObject{{"type", "start"}, {"proc_offset_ms", r2(g_procOffsetMs)}, {"sample_ms", sampleMs_},
                      {"platform", QGuiApplication::platformName()}, {"qt", qVersion()}});
    mark("main");
    for (const auto& e : g_early) {   // early checkpoints (QApplication, controller, services)
        marked_.insert(e.first, true);
        write(QJsonObject{{"type", "mark"}, {"name", e.first}, {"t", r2(e.second)}, {"early", true}});
    }
    g_early.clear();

    // main thread busyness: the time the event loop stays awake
    if (auto* d = QAbstractEventDispatcher::instance()) {
        connect(d, &QAbstractEventDispatcher::awake, this, [this] {
            if (awakeAt_ < 0) awakeAt_ = msSinceStart();
        }, Qt::DirectConnection);
        connect(d, &QAbstractEventDispatcher::aboutToBlock, this, [this] {
            if (awakeAt_ < 0) return;
            const double now = msSinceStart();
            const double b = now - awakeAt_;
            awakeAt_ = -1;
            busyMs_ += b;
            busyMax_ = std::max(busyMax_, b);
            phaseBusyMax_ = std::max(phaseBusyMax_, b);
            if (b > 16) ++busyOver16_;
            if (b > 50) ++busyOver50_;
            if (b > 100) ++busyOver100_;
            // long uninterrupted busyness: recorded with its start time (where startup freezes are)
            if (b > 50) write(QJsonObject{{"type", "block"}, {"t0", r2(now - b)}, {"ms", r2(b)}});
            if (marked_.contains("shown") && !marked_.contains("usable")) mark("usable");
        }, Qt::DirectConnection);
    }

    // signal counters: AppController NOTIFYs + models
    countSignals(app_, QString());
    const QMetaObject* mo = app_->metaObject();
    for (int i = 0; i < mo->propertyCount(); ++i) {
        const QMetaProperty p = mo->property(i);
        if (p.metaType().id() != QMetaType::QObjectStar) continue;
        if (auto* m = qobject_cast<QAbstractItemModel*>(p.read(app_).value<QObject*>())) countSignals(m, QString::fromLatin1(p.name()) + ".");
    }
    connect(app_, &AppController::connectionStateChanged, this, [this] {
        if (app_->connectionState() == 2) mark("session");
    });
    if (auto* chat = qobject_cast<QAbstractItemModel*>(app_->chat())) {
        connect(chat, &QAbstractItemModel::modelReset, this, [this, chat] {
            if (chat->rowCount() > 0) mark("chat_filled");
        });
    }

    sampleTimer_ = new QTimer(this);
    sampleTimer_->setInterval(sampleMs_);
    connect(sampleTimer_, &QTimer::timeout, this, &UiMetrics::sample);
    sampleTimer_->start();
    lastSampleAt_ = msSinceStart();
    lastMainCpu_ = threadCpuMs(mainThread_);

    const QString bench = qEnvironmentVariable("TELSIZ_UI_BENCH");
    if (!bench.isEmpty()) {
        steps_ = bench.split(';', Qt::SkipEmptyParts);
        QTimer::singleShot(0, this, &UiMetrics::nextStep);
    }
}

UiMetrics::~UiMetrics() {
#ifdef _WIN32
    if (mainThread_) CloseHandle(HANDLE(mainThread_));
    if (void* h = renderThread_.load()) CloseHandle(HANDLE(h));
#endif
}

double UiMetrics::nowMs() const { return msSinceStart(); }

void UiMetrics::write(const QJsonObject& o) {
    if (!out_.isOpen()) return;
    out_.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    out_.write("\n");
    out_.flush();
}

void UiMetrics::onMainLoaded() { mark("main_ready"); }

void UiMetrics::event(const QString& name, const QJsonObject& data) {
    QJsonObject o = data;
    o["type"] = QStringLiteral("event");
    o["name"] = name;
    o["t"] = r2(nowMs());
    write(o);
}

void UiMetrics::mark(const char* name) {
    const QString n = QString::fromLatin1(name);
    if (marked_.contains(n)) return;
    marked_.insert(n, true);
    write(QJsonObject{{"type", "mark"}, {"name", n}, {"t", r2(nowMs())}, {"qobjects", qint64(g_liveObjects.load())}});
}

void UiMetrics::countSignals(QObject* obj, const QString& prefix) {
    const QMetaObject* mo = obj->metaObject();
    const QMetaMethod slot = metaObject()->method(metaObject()->indexOfSlot("onAnySignal()"));
    for (int i = QObject::staticMetaObject.methodCount(); i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.methodType() != QMetaMethod::Signal) continue;
        const QByteArray nm = m.name();
        // only the update signals of QAbstractItemModel
        if (!prefix.isEmpty() && nm != "dataChanged" && nm != "rowsInserted" && nm != "rowsRemoved" &&
            nm != "modelReset" && nm != "layoutChanged" && nm != "countChanged")
            continue;
        const quint64 key = (quint64(quintptr(obj)) << 16) ^ quint64(m.methodIndex());
        sigName_.insert(key, prefix + QString::fromLatin1(nm));
        connect(obj, m, this, slot);
    }
}

void UiMetrics::onAnySignal() {
    QObject* s = sender();
    const int idx = senderSignalIndex();
    if (!s || idx < 0) return;
    ++sigCount_[(quint64(quintptr(s)) << 16) ^ quint64(idx)];
}

void UiMetrics::attachWindow(QQuickWindow* w) {
    win_ = w;
    // 15.2.2: when the main view (asynchronous) is loaded — "server main screen ready" with automatic sign-in
    if (QObject* ml = w->findChild<QObject*>(QStringLiteral("mainLoader"))) {
        connect(ml, SIGNAL(loaded()), this, SLOT(onMainLoaded()));
        if (ml->property("item").value<QObject*>()) mark("main_ready");   // with automatic sign-in it was already built on the first load
    }
    if (w->screen() && w->screen()->refreshRate() > 1) refreshMs_ = 1000.0 / w->screen()->refreshRate();
    // On the render thread (DirectConnection): no lock, only written to the SPSC ring
    connect(w, &QQuickWindow::beforeSynchronizing, this, [this] {
        if (!renderThread_.load(std::memory_order_relaxed)) renderThread_.store(openCurrentThread());
        syncStart_ = msSinceStart();
    }, Qt::DirectConnection);
    connect(w, &QQuickWindow::frameSwapped, this, [this] {
        const double now = msSinceStart();
        const Frame f{now, lastSwap_ > 0 ? now - lastSwap_ : 0, syncStart_ > 0 ? now - syncStart_ : 0};
        lastSwap_ = now;
        const uint32_t h = head_.load(std::memory_order_relaxed);
        if (h - tail_.load(std::memory_order_acquire) < uint32_t(kRing)) {
            ring_[h % kRing] = f;
            head_.store(h + 1, std::memory_order_release);
        } else {
            ringDrops_.fetch_add(1, std::memory_order_relaxed);
        }
        frames_.fetch_add(1, std::memory_order_relaxed);
        if (pendingFirstFrame_.exchange(false)) {
            QMetaObject::invokeMethod(this, [this, now] {
                marked_.insert("first_frame", true);
                write(QJsonObject{{"type", "mark"}, {"name", "first_frame"}, {"t", r2(now)}, {"qobjects", qint64(g_liveObjects.load())}});
            }, Qt::QueuedConnection);
        }
    }, Qt::DirectConnection);
    connect(w, &QWindow::visibleChanged, this, [this](bool v) { if (v) mark("shown"); });
    if (w->isVisible()) mark("shown");
}

void UiMetrics::drainFrames(QVector<Frame>* into) {
    uint32_t t = tail_.load(std::memory_order_relaxed);
    const uint32_t h = head_.load(std::memory_order_acquire);
    for (; t != h; ++t) {
        const Frame& f = ring_[t % kRing];
        into->push_back(f);
        if (!phase_.isEmpty()) phaseFrames_.push_back(f);
        // pending interactions: the first frame after the call ends
        for (int i = 0; i < pendingActions_.size();) {
            if (f.t >= pendingActions_[i].t0 + pendingActions_[i].callMs) {
                latFrame_.push_back(f.t - pendingActions_[i].t0);
                pendingActions_.removeAt(i);
            } else {
                ++i;
            }
        }
    }
    tail_.store(t, std::memory_order_release);
}

namespace {
struct FrameStats {
    int n = 0;
    double p50 = 0, p95 = 0, p99 = 0, max = 0, r50 = 0, r95 = 0, r99 = 0, rmax = 0;
    int dropped = 0;
};
template <class V>
FrameStats frameStats(const V& frames, double refreshMs) {
    FrameStats s;
    QVector<double> iv, rv;
    for (const auto& f : frames) {
        ++s.n;
        rv.push_back(f.renderMs);
        // intervals during continuous drawing (idle wait intervals are not counted as dropped frames)
        if (f.interval > 0 && f.interval < 250) {
            iv.push_back(f.interval);
            s.dropped += std::max(0, int(std::lround(f.interval / refreshMs)) - 1);
        }
    }
    s.p50 = pct(iv, 50); s.p95 = pct(iv, 95); s.p99 = pct(iv, 99); s.max = iv.isEmpty() ? 0 : *std::max_element(iv.begin(), iv.end());
    s.r50 = pct(rv, 50); s.r95 = pct(rv, 95); s.r99 = pct(rv, 99); s.rmax = rv.isEmpty() ? 0 : *std::max_element(rv.begin(), rv.end());
    return s;
}
void putFrames(QJsonObject& o, const FrameStats& s) {
    o["frames"] = s.n;
    o["int_p50"] = r2(s.p50); o["int_p95"] = r2(s.p95); o["int_p99"] = r2(s.p99); o["int_max"] = r2(s.max);
    o["render_p50"] = r2(s.r50); o["render_p95"] = r2(s.r95); o["render_p99"] = r2(s.r99); o["render_max"] = r2(s.rmax);
    o["dropped"] = s.dropped;
}
}  // namespace

void UiMetrics::sample() {
    QVector<Frame> frames;
    drainFrames(&frames);
    const double now = nowMs();
    const double dt = std::max(1.0, now - lastSampleAt_);
    lastSampleAt_ = now;

    QJsonObject o{{"type", "sample"}, {"t", r2(now)}, {"phase", phase_}};
    putFrames(o, frameStats(frames, refreshMs_));
    o["fps"] = r2(frames.size() * 1000.0 / dt);
    // if the event loop never waits (always busy) aboutToBlock does not come: count the running busy time too
    if (awakeAt_ >= 0) {
        const double b = now - awakeAt_;
        busyMs_ += b;
        busyMax_ = std::max(busyMax_, b);
        phaseBusyMax_ = std::max(phaseBusyMax_, b);
        awakeAt_ = now;
    }
    o["busy_ms"] = r2(busyMs_); o["busy_max"] = r2(busyMax_);
    o["busy16"] = busyOver16_; o["busy50"] = busyOver50_; o["busy100"] = busyOver100_;
    busyMs_ = busyMax_ = 0;
    busyOver16_ = busyOver50_ = busyOver100_ = 0;

    const double mc = threadCpuMs(mainThread_);
    const double rc = threadCpuMs(renderThread_.load());
    o["main_cpu"] = r2((mc - lastMainCpu_) / dt * 100.0);
    o["render_cpu"] = r2(renderThread_.load() && renderThread_.load() != mainThread_ ? (rc - lastRenderCpu_) / dt * 100.0 : 0);
    lastMainCpu_ = mc;
    lastRenderCpu_ = rc;
    o["qobjects"] = qint64(g_liveObjects.load());
    if (const uint32_t d = ringDrops_.exchange(0)) o["ring_drops"] = int(d);

    QJsonObject sig;
    for (auto it = sigCount_.cbegin(); it != sigCount_.cend(); ++it)
        if (it.value()) sig[sigName_.value(it.key(), QStringLiteral("?"))] = sig[sigName_.value(it.key())].toInt() + it.value();
    sigCount_.clear();
    o["sig"] = sig;

    if (objEvery_ > 0 && (sampleNo_++ % objEvery_) == 0) objectSnapshot(o);
    write(o);
}

void UiMetrics::objectSnapshot(QJsonObject& o) {
    QElapsedTimer et;
    et.start();
    int items = 0, visible = 0, detached = 0, timers = 0, anims = 0, timersTotal = 0, animsTotal = 0;
    QSet<QObject*> seen;
    // 1) visual tree of the scene (from the window content item; open popups are under the overlay item)
    std::function<void(QQuickItem*)> scene = [&](QQuickItem* it) {
        if (!it || seen.contains(it)) return;
        seen.insert(it);
        ++items;
        if (it->isVisible()) ++visible;
        for (QQuickItem* c : it->childItems()) scene(c);
    };
    if (win_) scene(win_->contentItem());
    // 2) QObject tree: off-scene items (closed popups, inactive content), timers, animations
    QSet<QObject*> visited;
    // 16.1: QML file that created the object (context base URL) → count. Only with TELSIZ_UI_METRICS_BYFILE=1:
    // qmlContext() lazily creates QQmlContext QObjects for internal context data, so counting itself raises the live object
    // count (breaks the ui_regression leak check).
    static const bool wantByFile = qEnvironmentVariableIntValue("TELSIZ_UI_METRICS_BYFILE") == 1;
    QHash<QString, int> byFile;
    std::function<void(QObject*)> objs = [&](QObject* obj) {
        if (!obj || visited.contains(obj)) return;
        visited.insert(obj);
        if (wantByFile) {
            if (const QQmlContext* ctx = qmlContext(obj)) ++byFile[ctx->baseUrl().fileName()];
            else ++byFile[QStringLiteral("(c++)")];
        }
        if (auto* it = qobject_cast<QQuickItem*>(obj)) {
            if (!seen.contains(it)) ++detached;
            for (QQuickItem* c : it->childItems()) objs(c);
        } else if (obj->inherits("QQmlTimer")) {
            ++timersTotal;
            if (obj->property("running").toBool()) ++timers;
        } else if (obj->inherits("QQuickAbstractAnimation")) {
            ++animsTotal;
            if (obj->property("running").toBool()) ++anims;
        }
        for (QObject* c : obj->children()) objs(c);
    };
    if (win_) objs(win_->contentItem());
    for (QObject* r : engine_->rootObjects()) objs(r);
    o["items"] = items;
    o["visible_items"] = visible;
    o["detached_items"] = detached;
    o["timers_running"] = timers;
    o["timers_total"] = timersTotal;
    o["anims_running"] = anims;
    o["anims_total"] = animsTotal;
    if (wantByFile) {
        QJsonObject files;
        for (auto it = byFile.cbegin(); it != byFile.cend(); ++it)
            if (it.value() >= 20) files[it.key().isEmpty() ? QStringLiteral("(?)") : it.key()] = it.value();
        o["by_file"] = files;   // objects reached from the tree; fewer than 20 are not written
    }
    o["obj_ms"] = r2(et.nsecsElapsed() / 1e6);
}

// ============================================================================ senaryo
void UiMetrics::beginPhase(const QString& name) {
    QVector<Frame> tmp;
    drainFrames(&tmp);   // frames of the previous phase must not mix into this one
    phase_ = name;
    phaseStart_ = nowMs();
    phaseFrames_.clear();
    phaseBusyMax_ = 0;
    latCall_.clear();
    latFrame_.clear();
    pendingActions_.clear();
}

void UiMetrics::endPhase() {
    if (phase_.isEmpty()) return;
    QVector<Frame> tmp;
    drainFrames(&tmp);
    const double dur = nowMs() - phaseStart_;
    QJsonObject o{{"type", "phase"}, {"name", phase_}, {"dur", r2(dur)}, {"t", r2(nowMs())}};
    putFrames(o, frameStats(phaseFrames_, refreshMs_));
    o["fps"] = r2(phaseFrames_.size() * 1000.0 / std::max(1.0, dur));
    o["busy_max"] = r2(phaseBusyMax_);
    o["actions"] = int(latCall_.size());
    if (!latCall_.isEmpty()) {
        o["call_p50"] = r2(pct(latCall_, 50)); o["call_p95"] = r2(pct(latCall_, 95));
        o["call_max"] = r2(*std::max_element(latCall_.begin(), latCall_.end()));
    }
    if (!latFrame_.isEmpty()) {
        o["toframe_p50"] = r2(pct(latFrame_, 50)); o["toframe_p95"] = r2(pct(latFrame_, 95));
        o["toframe_max"] = r2(*std::max_element(latFrame_.begin(), latFrame_.end()));
    }
    o["no_frame"] = int(pendingActions_.size());
    o["qobjects"] = qint64(g_liveObjects.load());
    write(o);
    phase_.clear();
}

void UiMetrics::measureAction(const QString& kind, const std::function<void()>& fn) {
    const double t0 = nowMs();
    QElapsedTimer et;
    et.start();
    fn();
    const double call = et.nsecsElapsed() / 1e6;
    latCall_.push_back(call);
    latKind_ = kind;
    pendingActions_.push_back({kind, call, t0});
}

void UiMetrics::closePopups() {
    // close() may empty a popup's content (Loader) and delete children: a raw pointer list would dangle → QPointer
    for (QObject* r : engine_->rootObjects()) {
        QList<QPointer<QObject>> all;
        for (QObject* o : r->findChildren<QObject*>()) all.push_back(o);
        for (const QPointer<QObject>& p : all)
            if (p && p->inherits("QQuickPopup") && p->property("opened").toBool()) QMetaObject::invokeMethod(p, "close");
    }
}

void UiMetrics::nextStep() {
    if (stepIdx_ >= steps_.size()) return;
    const QStringList a = steps_[stepIdx_++].trimmed().split(':');
    const QString cmd = a.value(0);
    const int n = std::max(1, a.value(1).toInt());
    QObject* root = engine_->rootObjects().value(0);
    auto after = [this](int ms) { QTimer::singleShot(ms, this, &UiMetrics::nextStep); };

    if (cmd == "idle") {                       // idle:<ms>[:ad]
        beginPhase(a.value(2, QStringLiteral("idle")));
        QTimer::singleShot(n, this, [this] { endPhase(); nextStep(); });
    } else if (cmd == "wait") {                // wait:<ms> (no measurement phase)
        after(n);
    } else if (cmd == "waitsession") {         // wait until connected + chat filled (at most n ms)
        auto* poll = new QTimer(this);
        const double deadline = nowMs() + n;
        connect(poll, &QTimer::timeout, this, [this, poll, deadline] {
            if ((app_->connectionState() == 2 && marked_.contains("chat_filled")) || nowMs() > deadline) {
                poll->deleteLater();
                nextStep();
            }
        });
        poll->start(50);
    } else if (cmd == "snapshot" || cmd == "gc") {  // snapshot:<label> — garbage collect + deferred delete, then count
        engine_->collectGarbage();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTimer::singleShot(300, this, [this, label = a.value(1)] {
            engine_->collectGarbage();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QJsonObject o{{"type", "objects"}, {"label", label}, {"t", r2(nowMs())}, {"qobjects", qint64(g_liveObjects.load())}};
            objectSnapshot(o);
            write(o);
            nextStep();
        });
    } else if (cmd == "settings" || cmd == "dialogs" || cmd == "perf") {
        // settings:<n> open/close the settings window n times; dialogs:<n> all dialog windows in turn
        beginPhase(cmd);
        auto i = std::make_shared<int>(0);
        auto total = std::make_shared<int>(n);
        auto step = std::make_shared<std::function<void()>>();
        const bool all = cmd == "dialogs";
        const bool perfOnly = cmd == "perf";   // perf:<n> open/close the Performance panel (leak round)
        *step = [this, i, total, step, root, all, perfOnly] {
            if (*i >= *total) { endPhase(); nextStep(); return; }
            const int k = (*i)++;
            const int which = perfOnly ? 5 : all ? k % 5 : 0;
            measureAction(QStringLiteral("open"), [&] {
                switch (which) {
                case 0: QMetaObject::invokeMethod(root, "openSettings", Q_ARG(QVariant, QVariant(k % 7))); break;
                case 1: QMetaObject::invokeMethod(root, "openStreamSetup"); break;
                case 2: QMetaObject::invokeMethod(root, "openSwitcher"); break;
                case 3: QMetaObject::invokeMethod(root, "editRoomAt", Q_ARG(QVariant, QVariant(0))); break;
                case 4: QMetaObject::invokeMethod(root, "openSoundPicker", Q_ARG(QVariant, QVariant(QStringLiteral("message")))); break;
                case 5: QMetaObject::invokeMethod(root, "openPerformance"); break;
                }
            });
            QTimer::singleShot(450, this, [this, step] {
                measureAction(QStringLiteral("close"), [this] { closePopups(); });
                QTimer::singleShot(450, this, [step] { (*step)(); });
            });
        };
        (*step)();
    } else if (cmd == "popups") {             // popups:<n> open/close profile card / confirm dialog (shared instances)
        beginPhase(cmd);
        auto i = std::make_shared<int>(0);
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, i, n, step, root] {
            if (*i >= n) { endPhase(); nextStep(); return; }
            const int k = (*i)++;
            measureAction(QStringLiteral("open"), [&] { QMetaObject::invokeMethod(root, "benchPopup", Q_ARG(QVariant, QVariant(k))); });
            QTimer::singleShot(450, this, [this, step] {
                measureAction(QStringLiteral("close"), [this] { closePopups(); });
                QTimer::singleShot(450, this, [step] { (*step)(); });
            });
        };
        (*step)();
    } else if (cmd == "channels") {           // channels:<n> switch room (cycles through the first 10 rooms)
        beginPhase(cmd);
        auto* m = qobject_cast<QAbstractItemModel*>(app_->channels());
        auto i = std::make_shared<int>(0);
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, m, i, n, step] {
            if (*i >= n || !m || m->rowCount() == 0) { endPhase(); nextStep(); return; }
            const int row = (*i)++ % std::min(10, m->rowCount());
            const quint32 id = m->data(m->index(row, 0), Qt::UserRole + 1).toUInt();
            measureAction(QStringLiteral("channel"), [&] { app_->selectChannel(id); });
            QTimer::singleShot(400, this, [step] { (*step)(); });
        };
        (*step)();
    } else if (cmd == "scroll") {
        // scroll:<n> user-like scrolling: a flick every 250 ms, n times (3 s up + 3 s down).
        // a flick enters the 'moving' state like a user gesture (programmatic contentY assignment clashes with "stick to bottom").
        auto* list = root ? root->findChild<QObject*>(QStringLiteral("chatList")) : nullptr;
        if (!list) { write(QJsonObject{{"type", "error"}, {"msg", "chatList yok"}}); nextStep(); return; }
        beginPhase(cmd);
        auto tick = std::make_shared<int>(0);
        auto sign = std::make_shared<double>(1.0);
        auto lastY = std::make_shared<double>(list->property("contentY").toDouble());
        auto* t = new QTimer(this);
        t->setInterval(250);
        connect(t, &QTimer::timeout, this, [this, t, list, tick, sign, lastY, n] {
            const int k = (*tick)++;
            if (k >= n * 24) { t->deleteLater(); endPhase(); nextStep(); return; }
            const bool up = (k / 12) % 2 == 0;
            const double y = list->property("contentY").toDouble();
            // learn the direction after the first upward flick (the sign depends on the Qt version)
            if (k == 1 && y > *lastY) *sign = -*sign;
            *lastY = y;
            QMetaObject::invokeMethod(list, "flick", Q_ARG(qreal, 0), Q_ARG(qreal, (up ? 1.0 : -1.0) * *sign * 3500.0));
        });
        t->start();
    } else if (cmd == "compcost") {
        // compcost:<Type1,Type2,...> create each QML type (Telsiz module) temporarily in the window content and write the time (startup analysis)
        auto* win = qobject_cast<QQuickWindow*>(root);
        for (const QString& t : a.value(1).split(',', Qt::SkipEmptyParts)) {
            QElapsedTimer et; et.start();
            QQmlComponent c(engine_, QStringLiteral("Telsiz"), t);
            const double loadMs = et.nsecsElapsed() / 1e6;
            QObject* o = c.create(engine_->rootContext());
            const double createMs = et.nsecsElapsed() / 1e6 - loadMs;
            if (auto* it = qobject_cast<QQuickItem*>(o); it && win) { it->setParentItem(win->contentItem()); it->setSize(QSizeF(900, 700)); it->setVisible(false); }
            write(QJsonObject{{"type", "compcost"}, {"name", t}, {"load_ms", r2(loadMs)}, {"create_ms", r2(createMs)},
                              {"ok", o != nullptr}, {"err", c.errorString().left(300)}});
            delete o;
        }
        after(50);
    } else if (cmd == "chat" || cmd == "chatup" || cmd == "chatgeom") {
        // chat:<function> a function without arguments on the chat view (e.g. scrollToEnd = the "Go to newest messages" button)
        // chatup:<px> user-like upward scroll; chatgeom:<label> geometry/scroll report
        auto* cv = root ? root->findChild<QObject*>(QStringLiteral("chatView")) : nullptr;
        if (!cv) { write(QJsonObject{{"type", "error"}, {"msg", "chatView yok"}}); nextStep(); return; }
        if (cmd == "chat") {
            QMetaObject::invokeMethod(cv, a.value(1).toUtf8().constData());
        } else if (cmd == "chatup") {
            QMetaObject::invokeMethod(cv, "benchScrollUp", Q_ARG(QVariant, QVariant(double(n))));
        } else {
            QVariant rep;
            QMetaObject::invokeMethod(cv, "geometryReport", Q_RETURN_ARG(QVariant, rep));
            if (rep.metaType() == QMetaType::fromType<QJSValue>()) rep = rep.value<QJSValue>().toVariant();
            QJsonObject o = QJsonObject::fromVariantMap(rep.toMap());
            o["type"] = "chatgeom";
            o["label"] = a.value(1);
            o["t"] = r2(nowMs());
            write(o);
        }
        after(cmd == "chatgeom" ? 0 : 50);
    } else if (cmd == "app") {                // app:<method> a method without arguments on AppController (e.g. disconnectFromServer)
        QMetaObject::invokeMethod(app_, a.value(1).toUtf8().constData());
        after(50);
    } else if (cmd == "ime") {                // ime synthetic input method: Enter must not send a message while composing
        auto* in = root ? root->findChild<QQuickItem*>(QStringLiteral("chatInput")) : nullptr;
        if (!in) { write(QJsonObject{{"type", "error"}, {"msg", "chatInput yok"}}); nextStep(); return; }
        in->forceActiveFocus();
        const auto enter = [in] {
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
            QCoreApplication::sendEvent(in, &press);
        };
        const QString composed = QStringLiteral("日本語 한글 हिन्दी e\u0301 👨‍👩‍👧");
        QInputMethodEvent preedit(QStringLiteral("にほん"), {});
        QCoreApplication::sendEvent(in, &preedit);
        enter();   // candidate confirmation: nothing sent, preedit does not count as a message
        const bool held = in->property("inputMethodComposing").toBool() && !in->property("text").toString().contains(QStringLiteral("にほん"));
        QInputMethodEvent commit;
        commit.setCommitString(composed);
        QCoreApplication::sendEvent(in, &commit);
        const bool committed = in->property("text").toString().endsWith(composed);
        enter();   // composition finished: sent and the box empties
        const bool sent = in->property("text").toString().isEmpty();
        write(QJsonObject{{"type", "ime"}, {"held", held}, {"committed", committed}, {"sent", sent}});
        after(50);
    } else if (cmd == "lang") {               // lang:<code> changes the interface language while running
        app_->settingsObject()->setValue(QStringLiteral("ui/language"), a.value(1));
        after(150);
    } else if (cmd == "geom") {               // geom:<objectName>:<etiket> nesnenin geometryReport() sonucunu yazar (15.2.2)
        auto* ob = root ? root->findChild<QObject*>(a.value(1)) : nullptr;
        QVariant rep;
        if (ob) QMetaObject::invokeMethod(ob, "geometryReport", Q_RETURN_ARG(QVariant, rep));
        if (rep.metaType() == QMetaType::fromType<QJSValue>()) rep = rep.value<QJSValue>().toVariant();
        QJsonObject o = QJsonObject::fromVariantMap(rep.toMap());
        o["type"] = "geom"; o["obj"] = a.value(1); o["label"] = a.value(2); o["found"] = ob != nullptr;
        write(o);
        after(0);
    } else if (cmd == "wheel") {
        // wheel:<count>:<interval ms>:<notch|pixel>:<label> sends synthetic upward wheel events over the chat list
        // and writes the contentY change after each (acceleration/touchpad regression)
        auto* cv = root ? root->findChild<QQuickItem*>(QStringLiteral("chatView")) : nullptr;
        auto* win = cv ? cv->window() : nullptr;
        if (!cv || !win) { write(QJsonObject{{"type", "error"}, {"msg", "chatView yok"}}); nextStep(); return; }
        const int count = qMax(1, n), gap = qMax(1, a.value(2).toInt());
        const bool pixel = a.value(3) == QLatin1String("pixel");
        const QString label = a.value(4);
        auto i = std::make_shared<int>(0);
        auto dys = std::make_shared<QJsonArray>();
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, cv, win, count, gap, pixel, label, i, dys, step] {
            if (*i >= count) {
                if (pixel) {
                    const QPointF pe = cv->mapToScene(QPointF(cv->width() / 2, cv->height() / 2));
                    QWheelEvent e(pe, win->mapToGlobal(pe.toPoint()), QPoint(), QPoint(), Qt::NoButton, Qt::NoModifier,
                                  Qt::ScrollEnd, false, Qt::MouseEventSynthesizedBySystem);
                    QCoreApplication::sendEvent(win, &e);
                }
                write(QJsonObject{{"type", "wheel"}, {"label", label}, {"mode", pixel ? "pixel" : "notch"}, {"dys", *dys}});
                nextStep();
                return;
            }
            ++*i;
            const QPointF pos = cv->mapToScene(QPointF(cv->width() / 2, cv->height() / 2));
            if (pixel && *i == 1) {   // a touchpad sequence starts with ScrollBegin as on a real device
                QWheelEvent b(pos, win->mapToGlobal(pos.toPoint()), QPoint(), QPoint(), Qt::NoButton, Qt::NoModifier,
                              Qt::ScrollBegin, false, Qt::MouseEventSynthesizedBySystem);
                QCoreApplication::sendEvent(win, &b);
            }
            const double y0 = cv->property("benchContentY").toDouble();
            QWheelEvent ev(pos, win->mapToGlobal(pos.toPoint()), pixel ? QPoint(0, 24) : QPoint(), pixel ? QPoint(0, 24) : QPoint(0, 120),
                           Qt::NoButton, Qt::NoModifier, pixel ? Qt::ScrollUpdate : Qt::NoScrollPhase, false,
                           pixel ? Qt::MouseEventSynthesizedBySystem : Qt::MouseEventNotSynthesized);
            QCoreApplication::sendEvent(win, &ev);
            dys->append(r2(y0 - cv->property("benchContentY").toDouble()));
            QTimer::singleShot(gap, this, *step);
        };
        (*step)();
    } else if (cmd == "select") {             // select:<row> select a room (no measurement phase)
        if (auto* m = qobject_cast<QAbstractItemModel*>(app_->channels()); m && a.value(1).toInt() < m->rowCount())
            app_->selectChannel(m->data(m->index(a.value(1).toInt(), 0), Qt::UserRole + 1).toUInt());
        after(500);
    } else if (cmd == "watch") {              // watch:<n>:<userId> open/close a stream tile
        beginPhase(cmd);
        const quint32 uid = a.value(2).toUInt();
        auto i = std::make_shared<int>(0);
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, uid, i, n, step] {
            if (*i >= n) { endPhase(); nextStep(); return; }
            ++*i;
            measureAction(QStringLiteral("watch"), [&] { app_->watchStream(uid); });
            QTimer::singleShot(600, this, [this, uid, step] {
                measureAction(QStringLiteral("unwatch"), [&] { app_->unwatchStream(uid); });
                QTimer::singleShot(400, this, [step] { (*step)(); });
            });
        };
        (*step)();
    } else if (cmd == "stagecheck") {         // stagecheck:<userId> stage switching and full screen exit (regression)
        const quint32 uid = a.value(1).toUInt();
        QObject* loader = win_ ? win_->findChild<QObject*>(QStringLiteral("mainLoader")) : nullptr;
        QObject* view = loader ? loader->property("item").value<QObject*>() : nullptr;
        if (!view) { qWarning("Error: stagecheck: main view not found"); nextStep(); return; }
        const auto expect = [](bool ok, const char* what) { if (!ok) qWarning("Error: stagecheck: %s", what); };
        app_->watchStream(uid);
        expect(view->property("stageVisible").toBool(), "watching did not open the stage");
        view->setProperty("preferStage", false);   // people cards
        app_->watchStream(uid);                    // watch button on a card, already watched
        expect(view->property("stageVisible").toBool(), "watch button did not return to the stage");
        QMetaObject::invokeMethod(win_, "toggleStageFullscreen");
        expect(win_->property("stageFullscreen").toBool(), "full screen not entered");
        app_->unwatchStream(uid);                  // last stream gone while in full screen
        expect(!win_->property("stageFullscreen").toBool(), "full screen kept after the last stream ended");
        write(QJsonObject{{"type", "stagecheck"}});
        after(500);
    } else if (cmd == "reconnect") {          // reconnect:<n> close/reconnect to the same server
        beginPhase(cmd);
        const QStringList p = qEnvironmentVariable("TELSIZ_AUTOCONNECT").split('|');
        auto i = std::make_shared<int>(0);
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, p, i, n, step] {
            if (*i >= n || p.size() < 2) { endPhase(); nextStep(); return; }
            ++*i;
            measureAction(QStringLiteral("disconnect"), [&] { app_->disconnectFromServer(); });
            QTimer::singleShot(500, this, [this, p, step] {
                measureAction(QStringLiteral("connect"), [&] { app_->connectToServer(p[0], 0, p[1], p.value(2), false, false, {}, p.value(3) == "legacy"); });
                QTimer::singleShot(1500, this, [step] { (*step)(); });
            });
        };
        (*step)();
    } else if (cmd == "hide" || cmd == "show" || cmd == "minimize") {
        // hide the window (same as minimizing to tray: QWindow::hide) / show / minimize
        if (win_) {
            if (cmd == "hide") win_->hide();
            else if (cmd == "show") win_->show();
            else win_->showMinimized();
        }
        after(300);
    } else if (cmd == "quit") {
        endPhase();
        sample();
        QCoreApplication::quit();
    } else {
        write(QJsonObject{{"type", "error"}, {"msg", "bilinmeyen adım: " + cmd}});
        nextStep();
    }
}
