#pragma once
// ECDSA P-256 / SHA-256 signature VERIFICATION (Windows: CNG, others: OpenSSL 3). The client has no signing code.

#include <array>
#include <cstddef>
#include <cstdint>

namespace sona::update {

using PublicKey = std::array<uint8_t, 64>;   // X || Y (big-endian)
using Signature = std::array<uint8_t, 64>;   // r || s (big-endian)

// digest: SHA-256 of the signed data (32 bytes). Invalid key/signature/error: false.
bool verifyP256(const PublicKey& key, const uint8_t digest[32], const Signature& sig);

}  // namespace sona::update
