#pragma once
// =============================================================================
//  ReceiverSet - sole owner of the watched stream receivers, and the access rules
//
//  Before: AppController `std::unordered_map<quint32, StreamReceiver*>` + `rxMutex_`; receivers were owned both by a QObject parent
//  (AppController) and by manual `delete` (double ownership), the lock was taken by hand in 17 places, destruction in the dtor was done
//  UNDER the lock (decoder thread join included).
//
//  Ownership: the map holds `unique_ptr<R>`. The receiver has no QObject parent (parent = nullptr); this is the sole owner.
//
//  Thread model (single writer):
//   - The OWNER thread (GUI thread AppController lives on) is the ONLY writer of the map:
//     insert / take / takeAll. Writes happen under the lock.
//   - The NETWORK thread (MediaTransport receive loop) uses only the *Locked* readers (under the lock).
//   - The OWNER thread takes NO LOCK for its own reads (getOwner / forEachOwner): being the only writer,
//     there can be no concurrent write; the network thread only reads. These reads call the receiver OUTSIDE the lock, so
//     no external call (QVideoSink, QObject signal/post) happens under the lock. The control methods of the receiver (setRttMs,
//     setHiddenPaused, setPresentationPaused, setVideoSink, stats, feedbackSample) are atomic/mutexed inside so they can run
//     concurrently with onPacket/tick on the network thread (StreamReceiver.cpp).
//
//  RULES (a violation increases `violations()` and the operation is REFUSED; assert only when debugging):
//   1. insert/take/takeAll only from the owner thread; owner reads also only from the owner thread.
//   2. insert/take/takeAll inside a forEachOwner callback is FORBIDDEN (the lock-free iteration would be invalidated).
//   3. Destruction of a receiver (decoder thread join, QObject delete) NEVER under the lock: take()/takeAll() move ownership
//      out of the lock, the caller frees it.
//   4. *Locked* callbacks are kept short: only receiver members (onPacket/tick) and a short engine call.
//      Lock order: ReceiverSet mutex -> AudioEngine::remoteMutex_ (never the reverse).
//
//  No Qt, header only template: NO extra allocation, virtual call or std::function on the network hot path (template + inline).
// =============================================================================

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

template <class R, class Id = uint32_t>
class ReceiverSet {
public:
    // The constructing thread becomes the OWNER (constructed on the AppController main thread).
    ReceiverSet() : owner_(std::this_thread::get_id()) {}
    ReceiverSet(const ReceiverSet&) = delete;
    ReceiverSet& operator=(const ReceiverSet&) = delete;

    // ---- any thread (under the lock) ------------------------------------------------------------
    // if the id exists f(R&) is called under the lock, returns true. Network thread: onPacket / StreamAudio.
    template <class F>
    bool withLocked(Id id, F&& f) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = map_.find(id);
        if (it == map_.end()) return false;
        f(*it->second);
        return true;
    }
    // f(id, R&) for every receiver under the lock. Network thread: tick; PerfMonitor counter read.
    template <class F>
    void forEachLocked(F&& f) {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& kv : map_) f(kv.first, *kv.second);
    }
    size_t size() const {
        std::lock_guard<std::mutex> lk(mu_);
        return map_.size();
    }
    bool contains(Id id) const {
        std::lock_guard<std::mutex> lk(mu_);
        return map_.find(id) != map_.end();
    }
    bool empty() const { return size() == 0; }

    // ---- OWNER thread only: write (map operation under the lock; receiver destruction OUTSIDE) -------------
    // false: not the owner / inside iteration / id already exists (r stays untouched and is freed by the caller).
    bool insert(Id id, std::unique_ptr<R>& r) {
        if (!ownerOk() || iterating_ != 0) return reject();
        std::lock_guard<std::mutex> lk(mu_);
        return map_.try_emplace(id, std::move(r)).second;   // r is not moved if the key exists
    }
    // Gives ownership to the caller (destruction in the caller after the lock is released). Null if none.
    std::unique_ptr<R> take(Id id) {
        std::unique_ptr<R> out;
        if (!ownerOk() || iterating_ != 0) { reject(); return out; }
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = map_.find(id);
            if (it == map_.end()) return out;
            out = std::move(it->second);
            map_.erase(it);
        }
        return out;   // destruction in the caller's scope, outside the lock
    }
    std::vector<std::unique_ptr<R>> takeAll() {
        std::vector<std::unique_ptr<R>> out;
        if (!ownerOk() || iterating_ != 0) { reject(); return out; }
        {
            std::lock_guard<std::mutex> lk(mu_);
            out.reserve(map_.size());
            for (auto& kv : map_) out.push_back(std::move(kv.second));
            map_.clear();
        }
        return out;
    }

    // ---- OWNER thread only: read (lock free; single writer = this thread) ---------------------------
    // The returned pointer is valid until the owner thread calls take()/takeAll() (use on the same thread).
    R* getOwner(Id id) const {
        if (!ownerOk()) { reject(); return nullptr; }
        auto it = map_.find(id);
        return it == map_.end() ? nullptr : it->second.get();
    }
    template <class F>
    void forEachOwner(F&& f) const {
        if (!ownerOk()) { reject(); return; }
        ++iterating_;
        for (const auto& kv : map_) f(kv.first, *kv.second);
        --iterating_;
    }

    // Test/diagnostics: number of rule violations (must be 0 in production)
    uint64_t violations() const { return violations_.load(std::memory_order_relaxed); }

private:
    bool ownerOk() const { return std::this_thread::get_id() == owner_; }
    bool reject() const {
        violations_.fetch_add(1, std::memory_order_relaxed);
#ifndef RECEIVERSET_NO_ASSERT
        assert(false && "ReceiverSet kural ihlali");
#endif
        return false;
    }

    const std::thread::id owner_;
    mutable std::mutex mu_;
    std::unordered_map<Id, std::unique_ptr<R>> map_;
    mutable int iterating_ = 0;   // read/written by the owner thread only
    mutable std::atomic<uint64_t> violations_{0};
};
