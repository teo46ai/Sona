// Key of the rate/ban limiter. Asio address types only; no networking.
//
// A single IPv6 client usually owns a whole /64: with a new address on every attempt it could evade the
// per-IP failed sign-in ban and pending connection limit. IPv6 addresses are cut to /64; IPv4 is unchanged.
// Logs and audit records keep using the full address.
#pragma once

#include <asio.hpp>

#include <string>

inline std::string limiterKey(const std::string& ip) {
    if (ip.find(':') == std::string::npos) return ip;
    asio::error_code ec;
    const auto a = asio::ip::make_address_v6(ip, ec);
    if (ec) return ip;
    auto b = a.to_bytes();
    for (size_t i = 8; i < 16; ++i) b[i] = 0;
    return asio::ip::make_address_v6(b).to_string() + "/64";
}
