#pragma once
// Link preview: policy for resolved IP addresses (second layer of the SSRF defence). PURE — the Qt Network address type suffices.
// Connect only to global unicast addresses; ALL DNS addresses are verified (one private → ALL refused).
#include <QHostAddress>
#include <QString>

namespace linkpreview {

namespace detail {
inline bool v4Blocked(quint32 a) {
    auto in = [a](quint32 net, int bits) { const quint32 m = bits == 0 ? 0 : ~quint32(0) << (32 - bits); return (a & m) == (net & m); };
    return in(0x00000000, 8)        // 0.0.0.0/8 "this network"
        || in(0x0A000000, 8)        // 10/8
        || in(0x64400000, 10)       // 100.64/10 CGNAT
        || in(0x7F000000, 8)        // 127/8
        || in(0xA9FE0000, 16)       // 169.254/16 link local + cloud metadata (169.254.169.254)
        || in(0xAC100000, 12)       // 172.16/12
        || in(0xC0000000, 24)       // 192.0.0/24
        || in(0xC0000200, 24)       // 192.0.2/24 TEST-NET-1
        || in(0xC0580000 + 0x6300, 24)   // 192.88.99/24 6to4 relay
        || in(0xC0A80000, 16)       // 192.168/16
        || in(0xC6120000, 15)       // 198.18/15 benchmark
        || in(0xC6336400, 24)       // 198.51.100/24 TEST-NET-2
        || in(0xCB007100, 24)       // 203.0.113/24 TEST-NET-3
        || in(0xE0000000, 4)        // 224/4 multicast
        || in(0xF0000000, 4);       // 240/4 reserved + 255.255.255.255
}
}  // namespace detail

// true = may connect (global unicast)
inline bool isPublicAddress(const QHostAddress& addr) {
    if (addr.isNull()) return false;
    if (addr.protocol() == QAbstractSocket::IPv4Protocol) return !detail::v4Blocked(addr.toIPv4Address());
    if (addr.protocol() != QAbstractSocket::IPv6Protocol) return false;
    const Q_IPV6ADDR a = addr.toIPv6Address();
    const quint8* b = a.c;
    auto allZero = [&](int from, int to) { for (int i = from; i < to; ++i) if (b[i]) return false; return true; };
    // IPv4-mapped ::ffff:a.b.c.d and IPv4-compatible ::a.b.c.d → v4 rule
    if (allZero(0, 10) && b[10] == 0xFF && b[11] == 0xFF) return !detail::v4Blocked(quint32(b[12]) << 24 | b[13] << 16 | b[14] << 8 | b[15]);
    if (allZero(0, 12)) return false;                                                  // ::, ::1, ::a.b.c.d
    // NAT64 64:ff9b::/96 → verify the embedded v4
    if (b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xFF && b[3] == 0x9B && allZero(4, 12))
        return !detail::v4Blocked(quint32(b[12]) << 24 | b[13] << 16 | b[14] << 8 | b[15]);
    // 6to4 2002::/16 → embedded v4
    if (b[0] == 0x20 && b[1] == 0x02) return !detail::v4Blocked(quint32(b[2]) << 24 | b[3] << 16 | b[4] << 8 | b[5]);
    // Only 2000::/3 (global unicast); fc00::/7, fe80::/10, ff00::/8, 100::/64 ... stay out
    if ((b[0] & 0xE0) != 0x20) return false;
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0D && b[3] == 0xB8) return false;   // 2001:db8::/32 belge
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && b[3] == 0x00) return false;    // 2001::/32 Teredo
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && (b[3] & 0xF0) == 0x10) return false;   // 2001:10::/28 ORCHID
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && b[3] == 0x02 && b[4] == 0 && b[5] == 0) return false;   // 2001:2::/48 benchmark
    return true;
}

// ALL addresses of a host name must be global (rebinding/multi-record mixes are refused)
inline bool allPublic(const QList<QHostAddress>& addrs) {
    if (addrs.isEmpty()) return false;
    for (const auto& a : addrs)
        if (!isPublicAddress(a)) return false;
    return true;
}

}  // namespace linkpreview
