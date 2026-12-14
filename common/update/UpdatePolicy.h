#pragma once
// Pure decision: is a manifest with a verified signature an installable update? (downgrade/replay/freeze protection)

#include "Manifest.h"
#include "SemVer.h"

#include <string>

namespace sona::update {

struct Context {
    std::string platform, arch;
    std::string currentVersion;
    uint64_t currentSequence = 0;   // running/installed version
    uint64_t highestSeen = 0;       // highest signed sequence accepted so far
    uint64_t failedSequence = 0;    // version whose installation failed and was rolled back
    bool betaChannel = false;
    bool manual = false;            // the user is checking by hand: a failed version may be offered again
    int64_t now = 0;                // Unix saniyesi (sistem saati)
};

enum class Verdict {
    Available,
    UpToDate,
    WrongProduct,
    WrongPlatform,
    ChannelNotAllowed,
    Expired,          // metadata expired (freeze protection)
    Replayed,         // signed manifest older than one seen before
    Downgrade,        // sequence is higher but the version is older
    FailedBefore,
    UpdaterTooOld,
};

inline const char* verdictName(Verdict v) {
    switch (v) {
    case Verdict::Available: return "available";
    case Verdict::UpToDate: return "up-to-date";
    case Verdict::WrongProduct: return "wrong-product";
    case Verdict::WrongPlatform: return "wrong-platform";
    case Verdict::ChannelNotAllowed: return "channel";
    case Verdict::Expired: return "expired";
    case Verdict::Replayed: return "replayed";
    case Verdict::Downgrade: return "downgrade";
    case Verdict::FailedBefore: return "failed-before";
    case Verdict::UpdaterTooOld: return "updater-too-old";
    }
    return "unknown";
}

inline Verdict evaluate(const Manifest& m, const Context& c) {
    if (m.product != kProduct) return Verdict::WrongProduct;
    if (m.platform != c.platform || m.arch != c.arch) return Verdict::WrongPlatform;
    const auto offered = SemVer::parse(m.version);
    const auto current = SemVer::parse(c.currentVersion);
    if (!offered || !current) return Verdict::Downgrade;
    if (!c.betaChannel && (m.channel != "stable" || !offered->pre.empty())) return Verdict::ChannelNotAllowed;
    if (m.expiresAt <= c.now) return Verdict::Expired;
    if (m.sequence < c.highestSeen) return Verdict::Replayed;
    if (m.sequence <= c.currentSequence) return Verdict::UpToDate;
    const int cmp = SemVer::compare(*offered, *current);
    if (cmp == 0) return Verdict::UpToDate;
    if (cmp < 0) return Verdict::Downgrade;
    if (!c.manual && m.sequence == c.failedSequence) return Verdict::FailedBefore;
    if (m.minUpdater > uint64_t(kUpdaterVersion)) return Verdict::UpdaterTooOld;
    return Verdict::Available;
}

}  // namespace sona::update
