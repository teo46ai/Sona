// =============================================================================
//  Thin interface for AES-256-GCM, secure random numbers and memory wiping.
//  Back end: CNG on Windows (AeadCng.cpp), OpenSSL elsewhere (AeadOpenSsl.cpp).
//  There is NO home-made cryptography.
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace sona::crypto {

constexpr size_t kKeySize   = 32;
constexpr size_t kIvSize    = 12;
constexpr size_t kTagSize   = 16;

// CSPRNG of the operating system / library. false: no randomness (the caller must NOT continue).
bool randomBytes(void* out, size_t len);

// A wipe the compiler cannot remove. Does not cover copies (stack, Qt buffers).
void secureWipe(void* p, size_t len);

// Single-key AES-256-GCM. seal/open may be called from several threads:
// there is a small context pool inside, no operating system lock is used.
// Nonce uniqueness is the CALLER's responsibility (see MediaCrypto.h).
class Aead {
public:
    static std::unique_ptr<Aead> create(const uint8_t key[kKeySize]);
    ~Aead();
    Aead(const Aead&) = delete;
    Aead& operator=(const Aead&) = delete;

    // out: plainLen + kTagSize bayt
    bool seal(const uint8_t nonce[kIvSize], const uint8_t* aad, size_t aadLen,
              const uint8_t* plain, size_t plainLen, uint8_t* out);
    // in: ciphertext + tag (inLen >= kTagSize); out: inLen - kTagSize bytes.
    // Returns false if the tag does not verify; out must not be used then.
    bool open(const uint8_t nonce[kIvSize], const uint8_t* aad, size_t aadLen,
              const uint8_t* in, size_t inLen, uint8_t* out);

private:
    struct Impl;
    explicit Aead(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> d_;
};

}  // namespace sona::crypto
