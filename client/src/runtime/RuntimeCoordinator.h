#pragma once
// =============================================================================
//  RuntimeCoordinator - orchestration of the Adaptive + Self-Healing + Resource engines
//
//  No Qt, NO thread/timer: called at 1 Hz only on the GUI thread from AppController::onSlowTick.
//  Keeps the three pure policies (AdaptivePolicy, RecoveryPolicy, ResourcePolicy) and their applied state
//  (mode, forced/log flags, recoveryHold, GPU subscription, applied decision) in one place.
//
//  Dependency direction: RuntimeCoordinator -> runtime::Host (abstract). The coordinator knows neither AppController, Qt nor the engine
//  objects (AudioEngine/StreamSender/StreamReceiver/PerfMonitor); input collection and action application are
//  in the Host (a private adapter inside AppController). The media hot path does NOT go through this interface.
//
//  Preserved contract (iterations 9-11):
//   - order: (PerfMonitor::tick, in AppController) -> runHealing -> runAdaptive -> runResource
//   - StreamSender::adaptTick is the only applier of bitrate/FPS; adaptive gives only a temporary ceiling
//   - In Shadow/Off NO action call is made to the host (verified by test_runtime_coordinator)
//   - The Self-Healing recoveryHold is passed to Adaptive; the ceiling is applied only if the generation is unchanged
// =============================================================================

#include <cstdint>

#include "adaptive/AdaptivePolicy.h"
#include "healing/RecoveryPolicy.h"
#include "perf/PerfCollector.h"
#include "resource/ResourcePolicy.h"

namespace runtime {

// The coordinator's only contact with the outside world. All calls are on the GUI thread.
class Host {
public:
    virtual ~Host() = default;

    // ---- durum / girdi
    virtual uint64_t nowNs() const = 0;
    virtual const perf::PerfSnapshot* perfLatest() const = 0;   // nullptr: no PerfMonitor
    virtual uint32_t generation() const = 0;                    // stream/connection session generation (adaptGen_)
    virtual uint32_t audioEpoch() const = 0;                    // increases when the user changes an audio device/setting
    virtual bool streaming() const = 0;                         // is one's own stream on
    virtual int connectionState() const = 0;                    // for logging only
    virtual int watchedStreams() const = 0;                     // number of watched streams
    // Fields the host knows: the coordinator fills the rest itself (nowNs/gen/mode/perf derivatives).
    virtual void collectHealing(healing::Input& in) = 0;        // audio health, user disconnect, sender/receiver counters
    virtual void collectAdaptive(adaptive::Input& in) = 0;      // only while streaming: user target + sender ceiling

    // ---- actions (called only in Active mode, or for a subscription needed for observation)
    virtual void gpuSubscribe(bool on) = 0;                     // PerfMonitor GPU counter subscription
    virtual void setPolicyCeiling(int kbps, int fps) = 0;       // StreamSender::setPolicyCeiling (0/0: no ceiling)
    virtual void requestAudioRecovery() = 0;                    // mevcut A-08 yolu
    virtual bool dropControlForRecovery() = 0;                  // false: condition not met (could not apply)
    virtual void grantEncoderToken() = 0;                       // single use encoder reopen token
    virtual void revokeEncoderToken() = 0;                      // HC-1: token cancel when leaving Active
    virtual bool rewatch(uint32_t userId) = 0;                  // false: no viewer / not connected
    virtual void applyReceiverHidden(bool hidden, bool throttleTransfer) = 0;   // E1/E2
    virtual void setUiQuiet(bool quiet) = 0;                    // E3

    // ---- optional
    virtual void log(const char* /*line*/) {}                   // formatted TELSIZ_*_LOG line
    virtual void injectFaults(uint64_t /*nowNs*/) {}            // overridden by AppController in test builds only
};

struct Config {
    int adaptiveMode = 1, healingMode = 1, resourceMode = 1;     // 0 off, 1 shadow, 2 active
    bool adaptiveForced = false, healingForced = false, resourceForced = false;   // pinned by the environment variable
    bool adaptiveLog = false, healingLog = false, resourceLog = false;
};

class Coordinator {
public:
    void configure(const Config& c);

    // ---- 1 Hz: healing -> adaptive -> resource (the caller runs PerfMonitor::tick first)
    void tick(Host& h);
    void shutdown(Host& h);   // Releases the GPU subscription (before the PerfMonitor sources are cleared)

    // ---- mode handling: true = changed (the caller persists, then calls the matching run*); forced/same: false
    bool setAdaptiveMode(int mode);
    bool setHealingMode(int mode, Host& h);   // HC-1: cancels the token when leaving Active
    bool setResourceMode(int mode);
    void runAdaptive(Host& h);
    void runHealing(Host& h);
    void runResource(Host& h);

    // ---- window/stage state (resource management); runResource at once when it changes
    void setStageVisible(bool visible, Host& h);
    void setWindowState(int state, Host& h);

    // ---- read only view (status maps are formatted in AppController)
    adaptive::Mode adaptiveMode() const { return adaptMode_; }
    healing::Mode healingMode() const { return healMode_; }
    resource::Mode resourceMode() const { return resMode_; }
    bool adaptiveForced() const { return adaptForced_; }
    bool healingForced() const { return healForced_; }
    bool resourceForced() const { return resForced_; }
    const adaptive::State& adaptive() const { return adaptive_; }
    const healing::State& healing() const { return healing_; }
    const resource::State& resource() const { return resource_; }
    const resource::Decision& resourceApplied() const { return resApplied_; }
    resource::WindowState windowState() const { return winState_; }
    bool stageVisible() const { return stageVisible_; }
    bool healingHold() const { return healHold_; }

private:
    void applyResource(const resource::StepResult& r, Host& h);

    adaptive::State adaptive_;
    healing::State healing_;
    resource::State resource_;
    adaptive::Mode adaptMode_ = adaptive::Mode::Shadow;
    healing::Mode healMode_ = healing::Mode::Shadow;
    resource::Mode resMode_ = resource::Mode::Shadow;
    resource::WindowState winState_ = resource::WindowState::Visible;
    resource::Decision resApplied_;   // actually applied (Active only)
    bool adaptForced_ = false, healForced_ = false, resForced_ = false;
    bool adaptLog_ = false, healLog_ = false, resLog_ = false;
    bool healHold_ = false;           // Self-Healing encoder recovery in progress (Adaptive waits)
    bool adaptGpu_ = false;           // GPU subscription was taken by this coordinator
    bool stageVisible_ = true;
    uint64_t adaptLastLogNs_ = 0, healLastLogNs_ = 0, healLastStatusNs_ = 0;
};

}  // namespace runtime
