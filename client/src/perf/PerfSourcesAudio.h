#pragma once
// PerfCollector input from the audio engine: PerfMonitor and benchmarks use the SAME code (no Qt).
// Lock contract: perfCounters() only adds up under remoteMutex_; histograms are atomic.
#include "audio/AudioEngine.h"
#include "perf/PerfCollector.h"

namespace perf {
inline void collectAudio(InAudio& a, AudioEngine& e, bool inVoice, int speakers) {
    a.haveEngine = true;
    a.inVoice = inVoice;
    const auto h = e.perfHistograms();
    a.cap = HistDelta::Raw::take(*h.capture);
    a.play = HistDelta::Raw::take(*h.playback);
    a.capInt = HistDelta::Raw::take(*h.captureInterval);
    a.playInt = HistDelta::Raw::take(*h.playbackInterval);
    a.dsp = HistDelta::Raw::take(*h.dspFrame);
    a.jbDelay = HistDelta::Raw::take(*h.jbDelay);
    const auto c = e.perfCounters();   // remoteMutex_ only for the duration of the addition
    a.playOver = c.playOver;
    a.capOverflow = c.captureOverflow;
    a.refUnderrun = c.refUnderrun;
    a.jbLost = c.jbLost;
    a.jbLate = c.jbLate;
    a.jbPlc = c.jbPlc;
    a.jbUnderrunPlc = c.jbUnderrunPlc;
    a.jbFec = c.jbFec;
    a.bytesSent = c.bytesSent;
    a.packetsSent = c.packetsSent;
    a.deviceLost = c.deviceLost;
    a.deviceRecovered = c.deviceRecovered;
    a.remotes = c.remotes;
    a.jbBufferedFrames = c.jbBufferedFrames;
    a.outputFallback = c.outputFallback;
    a.inputMissing = e.selectedInputMissing();
    a.speakers = speakers;
    a.micMuted = e.micMuted();
    a.deafened = e.deafened();
    a.aec = e.echoCancelActive();
    const auto cfg = e.config();
    a.ns = cfg.noiseSuppression && AudioEngine::noiseSuppressionAvailable();   // configuration + availability
    a.fec = cfg.fec;
    a.cfgBitrateKbps = cfg.bitrateKbps;
    a.profile = cfg.lowLatency ? 2 : (cfg.musicMode ? 1 : 0);
}
}  // namespace perf
