#include "Sig.h"

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/params.h>

#include <cstring>

namespace sona::update {

bool verifyP256(const PublicKey& key, const uint8_t digest[32], const Signature& sig) {
    uint8_t point[65] = {0x04};
    std::memcpy(point + 1, key.data(), 64);
    char group[] = "prime256v1";
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, group, 0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, point, sizeof(point)),
        OSSL_PARAM_construct_end()};

    EVP_PKEY_CTX* kctx = EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr);
    EVP_PKEY* pkey = nullptr;
    EVP_PKEY_CTX* vctx = nullptr;
    ECDSA_SIG* esig = nullptr;
    unsigned char* der = nullptr;
    bool ok = false;
    if (kctx && EVP_PKEY_fromdata_init(kctx) == 1 &&
        EVP_PKEY_fromdata(kctx, &pkey, EVP_PKEY_PUBLIC_KEY, params) == 1) {
        esig = ECDSA_SIG_new();
        BIGNUM* r = BN_bin2bn(sig.data(), 32, nullptr);
        BIGNUM* s = BN_bin2bn(sig.data() + 32, 32, nullptr);
        if (esig && r && s && ECDSA_SIG_set0(esig, r, s) == 1) {
            const int len = i2d_ECDSA_SIG(esig, &der);
            vctx = EVP_PKEY_CTX_new_from_pkey(nullptr, pkey, nullptr);
            ok = len > 0 && vctx && EVP_PKEY_verify_init(vctx) == 1 &&
                 EVP_PKEY_verify(vctx, der, size_t(len), digest, 32) == 1;
        } else {
            BN_free(r);
            BN_free(s);
        }
    }
    OPENSSL_free(der);
    ECDSA_SIG_free(esig);
    EVP_PKEY_CTX_free(vctx);
    EVP_PKEY_free(pkey);
    EVP_PKEY_CTX_free(kctx);
    return ok;
}

}  // namespace sona::update
