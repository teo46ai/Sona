// ReceiverSet (iteration 12 / E2): no Qt, fake receiver. Ownership, destruction outside the lock, single writer rules, network<->owner concurrency.
//
// WARNING (scope): this test checks the LOCK/OWNERSHIP contract of ReceiverSet. The fake receiver does NOT include a real decoder thread, QObject
// lifetime or queued signals; this test (and its TSan/ASan success) is NOT PROOF of the real thread safety of
// StreamReceiver. For the real receiver: test_receiver_lifetime(_asan), test_resource_video, test_healing_video.
#define RECEIVERSET_NO_ASSERT 1   // violation tests must not abort in Debug either; the counter is verified
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <thread>

#include "video/ReceiverSet.h"

static int g_fail = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

using namespace std::chrono_literals;

struct Fake;
using Set = ReceiverSet<Fake>;

static std::atomic<int> g_alive{0};
static std::atomic<int> g_destroyedUnderLock{0};
static std::atomic<int> g_destroyed{0};

// Verifies the lock is not held during destruction: calls size() from another thread (blocks if the lock is held -> timeout)
struct Fake {
    uint32_t id;
    Set* probe = nullptr;
    std::atomic<uint64_t> packets{0};
    std::atomic<uint64_t> rtt{0};
    volatile uint32_t magic = 0xA11CE;
    explicit Fake(uint32_t i, Set* p = nullptr) : id(i), probe(p) { ++g_alive; }
    ~Fake() {
        if (probe) {
            auto pr = std::make_shared<std::promise<void>>();
            auto fut = pr->get_future();
            Set* s = probe;
            std::thread([s, pr] { (void)s->size(); pr->set_value(); }).detach();   // size() blocks if the lock is held
            if (fut.wait_for(300ms) != std::future_status::ready) ++g_destroyedUnderLock;
        }
        magic = 0xDEAD;
        ++g_destroyed;
        --g_alive;
    }
    void onPacket() { if (magic != 0xA11CE) std::abort(); ++packets; }   // access to a destroyed object -> ASan/abort
};

static std::unique_ptr<Fake> mk(uint32_t id, Set* probe = nullptr) { return std::make_unique<Fake>(id, probe); }

static void testBasics() {
    Set set;
    CHECK(set.empty() && set.size() == 0);
    auto a = mk(1), b = mk(2);
    Fake* ap = a.get();
    CHECK(set.insert(1, a) && !a);                 // success: ownership passed
    CHECK(set.insert(2, b));
    CHECK(set.size() == 2 && set.contains(1) && set.contains(2) && !set.contains(3));
    CHECK(set.getOwner(1) == ap);
    CHECK(set.getOwner(9) == nullptr);
    // duplicate key: refused, the object stays with the caller (not moved)
    auto dup = mk(1);
    Fake* dp = dup.get();
    CHECK(!set.insert(1, dup));
    CHECK(dup.get() == dp);
    CHECK(set.getOwner(1) == ap);
    CHECK(set.violations() == 0);                  // a duplicate key is not a rule violation
    int seen = 0;
    set.forEachOwner([&](uint32_t, Fake&) { ++seen; });
    CHECK(seen == 2);
    seen = 0;
    set.forEachLocked([&](uint32_t, Fake&) { ++seen; });
    CHECK(seen == 2);
    CHECK(set.withLocked(1, [](Fake& f) { f.onPacket(); }));
    CHECK(!set.withLocked(7, [](Fake&) {}));
    auto t = set.take(1);
    CHECK(t.get() == ap && !set.contains(1) && set.size() == 1);
    CHECK(set.take(1) == nullptr);
    auto all = set.takeAll();
    CHECK(all.size() == 1 && set.empty());
    CHECK(set.violations() == 0);
}

static void testDestroyedOutsideLock() {
    g_destroyedUnderLock = 0;
    {
        Set set;
        for (uint32_t i = 1; i <= 4; ++i) { auto r = mk(i, &set); set.insert(i, r); }
        auto one = set.take(2);
        one.reset();                                  // take: destruction in the caller's scope, outside the lock
        auto all = set.takeAll();
        all.clear();                                  // takeAll: same
        CHECK(g_destroyedUnderLock == 0);
    }
    {   // the set's own destructor holds no lock either (the map does not hold its mutex during destruction)
        auto set = std::make_unique<Set>();
        for (uint32_t i = 1; i <= 3; ++i) { auto r = mk(i, nullptr); set->insert(i, r); }
        set.reset();
    }
    CHECK(g_alive == 0);
}

static void testOwnerViolationsRejected() {
    Set set;                                          // owner: this thread
    auto r = mk(1);
    set.insert(1, r);
    std::atomic<int> okInsert{1}, gotTake{1}, gotOwner{1}, gotAll{1};
    std::thread other([&] {
        auto x = mk(2);
        okInsert = set.insert(2, x) ? 1 : 0;
        auto t = set.take(1);
        gotTake = t ? 1 : 0;
        gotOwner = set.getOwner(1) ? 1 : 0;
        gotAll = int(set.takeAll().size());
        set.forEachOwner([](uint32_t, Fake&) {});
    });
    other.join();
    CHECK(okInsert == 0 && gotTake == 0 && gotOwner == 0 && gotAll == 0);
    CHECK(set.violations() == 5);                     // insert, take, getOwner, takeAll, forEachOwner
    CHECK(set.size() == 1 && set.contains(1));        // none applied
}

static void testMutationInsideIterationRejected() {
    Set set;
    auto a = mk(1);
    set.insert(1, a);
    bool insertRes = true;
    std::unique_ptr<Fake> took;
    set.forEachOwner([&](uint32_t, Fake&) {
        auto n = mk(5);
        insertRes = set.insert(5, n);                 // the structure must not change during lock free iteration
        took = set.take(1);
    });
    CHECK(!insertRes && !took);
    CHECK(set.violations() == 2);
    CHECK(set.size() == 1 && set.contains(1));
    // yineleme bitince yeniden serbest
    auto n = mk(6);
    CHECK(set.insert(6, n));
}

// Network thread onPacket/tick (locked) <-> owner insert/take/forEachOwner/getOwner; there must be no access to a destroyed object
static void testNetworkVsOwnerStress() {
    Set set;
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> netHits{0}, netTicks{0};
    std::thread net([&] {
        uint32_t i = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            const uint32_t id = 1 + (i++ % 8);
            if (set.withLocked(id, [](Fake& f) { f.onPacket(); })) ++netHits;
            if ((i & 63) == 0) {
                set.forEachLocked([](uint32_t, Fake& f) { f.onPacket(); });
                ++netTicks;
            }
        }
    });
    const auto t0 = std::chrono::steady_clock::now();
    uint32_t n = 0;
    while (std::chrono::steady_clock::now() - t0 < 1500ms) {
        const uint32_t id = 1 + (n++ % 8);
        if (!set.contains(id)) {
            auto r = mk(id);
            set.insert(id, r);
        } else if (n % 3 == 0) {
            auto r = set.take(id);                    // destruction outside the lock; the network thread can no longer find it
            r.reset();
        }
        set.forEachOwner([](uint32_t, Fake& f) { f.rtt.store(40, std::memory_order_relaxed); });   // setRttMs benzeri
        if (Fake* f = set.getOwner(1 + (n % 8))) f->rtt.store(41, std::memory_order_relaxed);
    }
    stop = true;
    net.join();
    auto rest = set.takeAll();
    rest.clear();
    CHECK(netHits > 0 && netTicks > 0);
    CHECK(set.violations() == 0);
    CHECK(g_alive == 0);
}

int main() {
    testBasics();
    testDestroyedOutsideLock();
    testOwnerViolationsRejected();
    testMutationInsideIterationRejected();
    testNetworkVsOwnerStress();
    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL RECEIVER SET TESTS PASSED (fake receiver: NOT evidence of real decoder safety)\n");
    return 0;
}
