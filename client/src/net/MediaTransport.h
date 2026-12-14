#pragma once
// =============================================================================
//  MediaTransport - low latency UDP transport for audio/video.
//  Not tied to the Qt event loop: it has its own receive thread,
//  send() can be called safely from any thread.
//  With a key (v5) every packet is protected with AES-256-GCM; unprotected incoming
//  packets are ignored. Keyless mode is only the explicit "old server" connection.
// =============================================================================

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "MediaCrypto.h"
#include "Protocol.h"

class MediaTransport {
public:
    using PacketHandler = std::function<void(const proto::UdpHeader&, const uint8_t* body, size_t len)>;

    MediaTransport();
    ~MediaTransport();
    MediaTransport(const MediaTransport&) = delete;
    MediaTransport& operator=(const MediaTransport&) = delete;

    // The packet handler must be set before open(). Called on the receive thread.
    void setHandler(PacketHandler h) { handler_ = std::move(h); }
    // Called on every turn of the receive loop (at least every ~20 ms); set before open()
    void setTickHandler(std::function<void()> h) { tick_ = std::move(h); }

    // keys: v5 session keys (nullptr = old, unprotected mode). The same key must NOT be given twice:
    // the counter starts at zero and nonces repeat.
    bool open(const std::string& host, uint16_t port, uint32_t userId, uint64_t token, std::string* err = nullptr,
              const proto::MediaKeys* keys = nullptr);
    // Key renewal (on an open protected connection, from any single thread)
    bool rekey(const proto::MediaKeys& keys);
    void close();
    bool isOpen() const { return running_.load(); }

    // Send: buf must start with proto::writeUdpHeader; at most proto::kMaxUdpPacket. Thread safe.
    bool send(const uint8_t* data, size_t len);

    bool confirmed() const { return confirmed_.load(); } // the server sent HelloAck
    int  rttMs() const { return rttMs_.load(); }          // smoothed (EWMA) round trip
    int  lossPercent() const;                              // UDP ping loss over the last ~15 s (%), -1 if unknown
    uint32_t userId() const { return userId_; }

    // Statistics
    uint64_t bytesSent() const { return bytesSent_.load(); }
    uint64_t bytesReceived() const { return bytesRecv_.load(); }
    // Performance Monitor (read only; counters are not reset by close()/open(), monotonic)
    uint64_t packetsSent() const { return packetsSent_.load(std::memory_order_relaxed); }
    uint64_t packetsReceived() const { return packetsRecv_.load(std::memory_order_relaxed); }
    // Tests only (Self-Healing fault injection): when on, incoming UDP packets are neither counted nor processed (UDP receive dead)
    void dropRxForTesting(bool on) { dropRx_.store(on, std::memory_order_relaxed); }
    uint64_t sendFailures() const { return sendFail_.load(std::memory_order_relaxed); }
    // Number of received packets dropped because AEAD failed / replay window (diagnostics)
    uint64_t rxRejected() const { return rxRejected_.load(std::memory_order_relaxed); }
    // RTT variation (RFC 6298 rttvar), in 0.1 ms units; -1 unknown. NOT voice jitter.
    double rttVarMs() const {
        const int v = rttVarTenthMs_.load(std::memory_order_relaxed);
        return v < 0 ? -1.0 : double(v) / 10.0;
    }

private:
    void recvLoop();
    bool installKeys(const proto::MediaKeys& keys);
    int openPacket(const uint8_t* wire, size_t len, uint8_t* out);   // receive thread only
    void sendHello();
    void sendPing();

    PacketHandler handler_;
    std::function<void()> tick_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> confirmed_{false};
    std::atomic<int> rttMs_{-1};
    double srtt_ = -1, rttvar_ = 0;                       // written by the receive thread only
    std::atomic<int> rttVarTenthMs_{-1};
    std::atomic<uint64_t> packetsSent_{0}, packetsRecv_{0}, sendFail_{0}, rxRejected_{0};
    std::atomic<bool> dropRx_{false};
    struct PingSlot { uint64_t sentUs = 0; bool acked = false; };
    static constexpr int kPingSlots = 48;
    PingSlot pings_[kPingSlots];
    int pingNext_ = 0;
    mutable std::mutex pingMutex_;
    void* qosHandle_ = nullptr;
    unsigned long qosFlow_ = 0;
    std::atomic<uint64_t> bytesSent_{0}, bytesRecv_{0};
    // close() waits for in-flight sendto calls before closing the socket
    std::atomic<int> sending_{0};

    // Send: send() reads lock free. Slots form a ring: the slot being changed is the key from two renewals ago.
    bool secure_ = false;                                   // set during open()
    std::unique_ptr<sona::media::Sealer> sealerSlots_[3];
    int sealerSlot_ = 0;
    std::atomic<sona::media::Sealer*> sealer_{nullptr};
    // Alma
    std::unique_ptr<sona::media::Opener> opener_, prevOpener_, pendingOpener_;
    uint64_t prevUntilUs_ = 0;
    bool newEpochSeen_ = true;
    std::atomic<bool> hasPending_{false};
    std::mutex keyMutex_;                                   // pendingOpener_ only

    intptr_t sock_ = -1;
    alignas(8) unsigned char addr_[128]{};  // sockaddr_storage
    int addrLen_ = 0;
    uint32_t userId_ = 0;
    uint64_t token_ = 0;
};
