// Aead: OpenSSL 3 back end (server and non-Windows clients).
#include "Aead.h"
#include "SlotPool.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <climits>

namespace sona::crypto {

bool randomBytes(void* out, size_t len)
{
    return len <= INT_MAX && RAND_bytes(static_cast<unsigned char*>(out), static_cast<int>(len)) == 1;
}

void secureWipe(void* p, size_t len) { OPENSSL_cleanse(p, len); }

struct Aead::Impl {
    std::atomic_flag busy[kSlots] = {};
    EVP_CIPHER_CTX* enc[kSlots] = {};
    EVP_CIPHER_CTX* dec[kSlots] = {};
    ~Impl()
    {
        // EVP_CIPHER_CTX_free also wipes the key schedule
        for (size_t i = 0; i < kSlots; ++i) {
            EVP_CIPHER_CTX_free(enc[i]);
            EVP_CIPHER_CTX_free(dec[i]);
        }
    }
};

Aead::Aead(std::unique_ptr<Impl> impl) : d_(std::move(impl)) {}
Aead::~Aead() = default;

std::unique_ptr<Aead> Aead::create(const uint8_t key[kKeySize])
{
    auto d = std::make_unique<Impl>();
    for (size_t i = 0; i < kSlots; ++i) {
        d->enc[i] = EVP_CIPHER_CTX_new();
        d->dec[i] = EVP_CIPHER_CTX_new();
        if (!d->enc[i] || !d->dec[i]) return nullptr;
        // The default GCM IV length is 12 bytes; the key schedule is set up once
        if (EVP_EncryptInit_ex(d->enc[i], EVP_aes_256_gcm(), nullptr, key, nullptr) != 1) return nullptr;
        if (EVP_DecryptInit_ex(d->dec[i], EVP_aes_256_gcm(), nullptr, key, nullptr) != 1) return nullptr;
    }
    return std::unique_ptr<Aead>(new Aead(std::move(d)));
}

bool Aead::seal(const uint8_t nonce[kIvSize], const uint8_t* aad, size_t aadLen,
                const uint8_t* plain, size_t plainLen, uint8_t* out)
{
    if (aadLen > INT_MAX || plainLen > INT_MAX) return false;
    SlotLease slot(d_->busy);
    EVP_CIPHER_CTX* c = d_->enc[slot.index];
    int n = 0, total = 0;
    if (EVP_EncryptInit_ex(c, nullptr, nullptr, nullptr, nonce) != 1) return false;
    if (aadLen && EVP_EncryptUpdate(c, nullptr, &n, aad, static_cast<int>(aadLen)) != 1) return false;
    if (plainLen) {
        if (EVP_EncryptUpdate(c, out, &n, plain, static_cast<int>(plainLen)) != 1) return false;
        total = n;
    }
    if (EVP_EncryptFinal_ex(c, out + total, &n) != 1) return false;
    return EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, kTagSize, out + plainLen) == 1;
}

bool Aead::open(const uint8_t nonce[kIvSize], const uint8_t* aad, size_t aadLen,
                const uint8_t* in, size_t inLen, uint8_t* out)
{
    if (inLen < kTagSize || inLen > INT_MAX || aadLen > INT_MAX) return false;
    const size_t len = inLen - kTagSize;
    SlotLease slot(d_->busy);
    EVP_CIPHER_CTX* c = d_->dec[slot.index];
    int n = 0, total = 0;
    if (EVP_DecryptInit_ex(c, nullptr, nullptr, nullptr, nonce) != 1) return false;
    if (aadLen && EVP_DecryptUpdate(c, nullptr, &n, aad, static_cast<int>(aadLen)) != 1) return false;
    if (len) {
        if (EVP_DecryptUpdate(c, out, &n, in, static_cast<int>(len)) != 1) return false;
        total = n;
    }
    if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, kTagSize, const_cast<uint8_t*>(in + len)) != 1) return false;
    uint8_t dummy[16];
    return EVP_DecryptFinal_ex(c, len ? out + total : dummy, &n) == 1;
}

}  // namespace sona::crypto
