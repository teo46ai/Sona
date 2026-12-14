#pragma once
// =============================================================================
//  Video frame packetizer: splits an H.264 access unit into ≤1200 B UDP chunks and optionally
//  adds one XOR parity (FEC) packet for every K data chunks. The receiver repairs a single loss in a group
//  without waiting for retransmission. (Shared by sender and tests.)
// =============================================================================

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "Protocol.h"

template <typename Out>
inline void packetizeFrame(const uint8_t* data, size_t size, bool key, uint32_t frameId, uint32_t ptsMs,
                           uint32_t userId, int fecK, Out&& out) {
    const size_t maxFrag = proto::kVideoMaxFragment;
    const size_t fragCount = (size + maxFrag - 1) / maxFrag;
    if (size == 0 || fragCount > 0xFFFF) return;
    if (fragCount < 2) fecK = 0;   // a single packet frame is recovered by NACK
    uint8_t p[proto::kMaxUdpPacket];
    auto header = [&](uint16_t idx, uint8_t flags, uint8_t rsv) {
        proto::writeUdpHeader(p, proto::Udp::Video, userId);
        uint8_t* h = p + proto::kUdpHeaderSize;
        proto::putU32(h, frameId);
        proto::putU16(h + 4, idx);
        proto::putU16(h + 6, uint16_t(fragCount));
        h[8] = flags;
        h[9] = rsv;
        proto::putU32(h + 10, ptsMs);
    };
    const uint8_t kf = key ? proto::VideoKeyframe : 0;
    uint8_t parity[proto::kVideoMaxFragment];
    uint16_t lenXor = 0, groupMax = 0;
    for (size_t i = 0; i < fragCount; ++i) {
        const size_t off = i * maxFrag;
        const size_t len = std::min(maxFrag, size - off);
        header(uint16_t(i), kf, 0);
        std::memcpy(p + proto::kVideoHeaderSize, data + off, len);
        out(p, proto::kVideoHeaderSize + len);
        if (fecK <= 0) continue;
        if (i % size_t(fecK) == 0) {
            std::memset(parity, 0, sizeof(parity));
            lenXor = 0;
            groupMax = 0;
        }
        for (size_t b = 0; b < len; ++b) parity[b] ^= data[off + b];
        lenXor ^= uint16_t(len);
        groupMax = std::max<uint16_t>(groupMax, uint16_t(len));
        if ((i + 1) % size_t(fecK) == 0 || i + 1 == fragCount) {
            header(uint16_t(i / size_t(fecK)), uint8_t(kf | proto::VideoFec), uint8_t(fecK));
            proto::putU16(p + proto::kVideoHeaderSize, lenXor);
            std::memcpy(p + proto::kVideoHeaderSize + 2, parity, groupMax);
            out(p, proto::kVideoHeaderSize + 2 + groupMax);
        }
    }
}
