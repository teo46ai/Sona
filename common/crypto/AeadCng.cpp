// Aead: Windows CNG (BCrypt) back end. Security patches arrive with Windows Update.
#include "Aead.h"
#include "SlotPool.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <climits>

namespace sona::crypto {

bool randomBytes(void* out, size_t len)
{
    return len <= ULONG_MAX
        && BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(len),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

void secureWipe(void* p, size_t len) { SecureZeroMemory(p, len); }

struct Aead::Impl {
    std::atomic_flag busy[kSlots] = {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key[kSlots] = {};
    ~Impl()
    {
        for (BCRYPT_KEY_HANDLE k : key)
            if (k) BCryptDestroyKey(k);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
};

Aead::Aead(std::unique_ptr<Impl> impl) : d_(std::move(impl)) {}
Aead::~Aead() = default;

std::unique_ptr<Aead> Aead::create(const uint8_t key[kKeySize])
{
    auto d = std::make_unique<Impl>();
    if (BCryptOpenAlgorithmProvider(&d->alg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return nullptr;
    if (BCryptSetProperty(d->alg, BCRYPT_CHAINING_MODE,
                          reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                          sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0)
        return nullptr;
    for (size_t i = 0; i < kSlots; ++i) {
        if (BCryptGenerateSymmetricKey(d->alg, &d->key[i], nullptr, 0, const_cast<PUCHAR>(key),
                                       static_cast<ULONG>(kKeySize), 0) != 0)
            return nullptr;
    }
    return std::unique_ptr<Aead>(new Aead(std::move(d)));
}

namespace {
BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO modeInfo(const uint8_t* nonce, const uint8_t* aad, size_t aadLen,
                                               const uint8_t* tag)
{
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = const_cast<PUCHAR>(nonce);
    info.cbNonce = static_cast<ULONG>(kIvSize);
    info.pbAuthData = aadLen ? const_cast<PUCHAR>(aad) : nullptr;
    info.cbAuthData = static_cast<ULONG>(aadLen);
    info.pbTag = const_cast<PUCHAR>(tag);
    info.cbTag = static_cast<ULONG>(kTagSize);
    return info;
}
}  // namespace

bool Aead::seal(const uint8_t nonce[kIvSize], const uint8_t* aad, size_t aadLen,
                const uint8_t* plain, size_t plainLen, uint8_t* out)
{
    if (aadLen > ULONG_MAX || plainLen > ULONG_MAX) return false;
    auto info = modeInfo(nonce, aad, aadLen, out + plainLen);
    SlotLease slot(d_->busy);
    ULONG written = 0;
    return BCryptEncrypt(d_->key[slot.index], const_cast<PUCHAR>(plain), static_cast<ULONG>(plainLen),
                         &info, nullptr, 0, out, static_cast<ULONG>(plainLen), &written, 0) == 0
        && written == plainLen;
}

bool Aead::open(const uint8_t nonce[kIvSize], const uint8_t* aad, size_t aadLen,
                const uint8_t* in, size_t inLen, uint8_t* out)
{
    if (inLen < kTagSize || inLen > ULONG_MAX || aadLen > ULONG_MAX) return false;
    const size_t len = inLen - kTagSize;
    auto info = modeInfo(nonce, aad, aadLen, in + len);
    SlotLease slot(d_->busy);
    ULONG written = 0;
    uint8_t dummy[1];
    return BCryptDecrypt(d_->key[slot.index], const_cast<PUCHAR>(in), static_cast<ULONG>(len), &info,
                         nullptr, 0, len ? out : dummy, static_cast<ULONG>(len), &written, 0) == 0
        && written == len;
}

}  // namespace sona::crypto
