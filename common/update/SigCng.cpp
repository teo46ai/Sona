#include "Sig.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <cstring>

namespace sona::update {

bool verifyP256(const PublicKey& key, const uint8_t digest[32], const Signature& sig) {
    struct Blob {
        BCRYPT_ECCKEY_BLOB header;
        uint8_t xy[64];
    } blob{};
    blob.header.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    blob.header.cbKey = 32;
    std::memcpy(blob.xy, key.data(), 64);

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE handle = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &handle, reinterpret_cast<PUCHAR>(&blob),
                            sizeof(blob), 0) == 0) {
        ok = BCryptVerifySignature(handle, nullptr, const_cast<PUCHAR>(digest), 32,
                                   const_cast<PUCHAR>(sig.data()), 64, 0) == 0;
    }
    if (handle) BCryptDestroyKey(handle);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

}  // namespace sona::update
