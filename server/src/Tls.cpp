#include "Tls.h"

#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace tls {
namespace {

constexpr long kValidDays = 825;

template <class T, void (*F)(T*)>
struct Free {
    void operator()(T* p) const { F(p); }
};
using Pkey = std::unique_ptr<EVP_PKEY, Free<EVP_PKEY, EVP_PKEY_free>>;
using Cert = std::unique_ptr<X509, Free<X509, X509_free>>;
struct BioFree {
    void operator()(BIO* b) const { BIO_free(b); }
};
using Bio = std::unique_ptr<BIO, BioFree>;

// OpenSSL ALPN list: length-prefixed names
int selectAlpn(SSL*, const unsigned char** out, unsigned char* outLen, const unsigned char* in, unsigned int inLen,
               void*)
{
    constexpr size_t n = sizeof(kAlpn) - 1;
    for (unsigned int i = 0; i < inLen; i += 1u + in[i]) {
        if (in[i] == n && i + 1u + n <= inLen && std::memcmp(in + i + 1, kAlpn, n) == 0) {
            *out = in + i + 1;
            *outLen = static_cast<unsigned char>(n);
            return SSL_TLSEXT_ERR_OK;
        }
    }
    return SSL_TLSEXT_ERR_ALERT_FATAL;
}

std::string sanString(const std::vector<std::string>& san)
{
    std::string out;
    for (std::string v : san) {
        std::string kind;
        if (v.rfind("ip:", 0) == 0) { kind = "IP"; v = v.substr(3); }
        else if (v.rfind("dns:", 0) == 0) { kind = "DNS"; v = v.substr(4); }
        else {
            unsigned char buf[16];
            kind = (inet_pton(AF_INET, v.c_str(), buf) == 1 || inet_pton(AF_INET6, v.c_str(), buf) == 1) ? "IP" : "DNS";
        }
        // a comma would allow adding extra entries in the extension syntax
        if (v.empty() || v.find_first_of(", \t\r\n") != std::string::npos) continue;
        out += (out.empty() ? "" : ",") + kind + ":" + v;
    }
    return out.empty() ? "DNS:localhost,IP:127.0.0.1" : out;
}

bool addExt(X509* c, int nid, const char* value)
{
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, c, c, nullptr, nullptr, 0);
    X509_EXTENSION* e = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value);
    if (!e) return false;
    const bool ok = X509_add_ext(c, e, -1) == 1;
    X509_EXTENSION_free(e);
    return ok;
}

Cert selfSigned(EVP_PKEY* key, const std::vector<std::string>& san)
{
    Cert c(X509_new());
    if (!c || X509_set_version(c.get(), 2) != 1) return nullptr;
    BIGNUM* serial = BN_new();
    const bool serialOk = serial && BN_rand(serial, 127, BN_RAND_TOP_ANY, BN_RAND_BOTTOM_ANY) == 1
                          && BN_to_ASN1_INTEGER(serial, X509_get_serialNumber(c.get()));
    BN_free(serial);
    if (!serialOk) return nullptr;
    // start 1 hour back: no "not yet valid" for a client whose clock is slightly behind
    if (!X509_gmtime_adj(X509_getm_notBefore(c.get()), -3600)) return nullptr;
    if (!X509_time_adj_ex(X509_getm_notAfter(c.get()), kValidDays, 0, nullptr)) return nullptr;
    X509_NAME* name = X509_get_subject_name(c.get());
    if (X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                   reinterpret_cast<const unsigned char*>("sona-server"), -1, -1, 0) != 1)
        return nullptr;
    if (X509_set_issuer_name(c.get(), name) != 1 || X509_set_pubkey(c.get(), key) != 1) return nullptr;
    if (!addExt(c.get(), NID_basic_constraints, "critical,CA:FALSE")
        || !addExt(c.get(), NID_key_usage, "critical,digitalSignature")
        || !addExt(c.get(), NID_ext_key_usage, "serverAuth")
        || !addExt(c.get(), NID_subject_alt_name, sanString(san).c_str()))
        return nullptr;
    if (X509_sign(c.get(), key, EVP_sha256()) <= 0) return nullptr;
    return c;
}

// Creates a new file (fails if it exists), writes everything and syncs it to disk
bool writeNew(const std::string& path, const char* data, size_t len, mode_t mode, std::string& err)
{
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0) { err = path + ": " + std::strerror(errno); return false; }
    bool ok = ::fchmod(fd, mode) == 0;   // independent of umask
    for (size_t off = 0; ok && off < len;) {
        const ssize_t n = ::write(fd, data + off, len - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) ok = false;
        else off += size_t(n);
    }
    ok = ok && ::fsync(fd) == 0;
    ok = ::close(fd) == 0 && ok;
    if (!ok) { err = path + ": write failed: " + std::strerror(errno); ::unlink(path.c_str()); }
    return ok;
}

bool writePem(const std::string& path, Bio& bio, mode_t mode, std::string& err)
{
    char* data = nullptr;
    const long len = BIO_get_mem_data(bio.get(), &data);
    return len > 0 && writeNew(path, data, size_t(len), mode, err);
}

Cert readCert(const std::string& path)
{
    Bio b(BIO_new_file(path.c_str(), "r"));
    return b ? Cert(PEM_read_bio_X509(b.get(), nullptr, nullptr, nullptr)) : nullptr;
}

Pkey readKey(const std::string& path)
{
    Bio b(BIO_new_file(path.c_str(), "r"));
    // never prompt for a key passphrase (the service is non-interactive): try an empty one
    return b ? Pkey(PEM_read_bio_PrivateKey(b.get(), nullptr, nullptr, const_cast<char*>(""))) : nullptr;
}

}  // namespace

std::unique_ptr<asio::ssl::context> serverContext(const std::string& certPath, const std::string& keyPath,
                                                  std::string& err)
{
    auto ctx = std::make_unique<asio::ssl::context>(asio::ssl::context::tls_server);
    SSL_CTX* c = ctx->native_handle();
    if (SSL_CTX_set_min_proto_version(c, TLS1_3_VERSION) != 1 || SSL_CTX_set_max_proto_version(c, TLS1_3_VERSION) != 1) {
        err = "could not set TLS 1.3";
        return nullptr;
    }
    // 0-RTT and session resumption off: every connection does a full handshake
    SSL_CTX_set_num_tickets(c, 0);
    SSL_CTX_set_max_early_data(c, 0);
    SSL_CTX_set_session_cache_mode(c, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_options(c, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_TICKET);
    SSL_CTX_set_mode(c, SSL_MODE_RELEASE_BUFFERS);   // memory per idle session
    SSL_CTX_set_alpn_select_cb(c, selectAlpn, nullptr);

    asio::error_code ec;
    ctx->use_certificate_chain_file(certPath, ec);
    if (ec) { err = "cannot read the TLS certificate (" + certPath + "): " + ec.message(); return nullptr; }
    ctx->use_private_key_file(keyPath, asio::ssl::context::pem, ec);
    if (ec) { err = "cannot read the TLS key (" + keyPath + "): " + ec.message(); return nullptr; }
    if (SSL_CTX_check_private_key(c) != 1) { err = "the TLS key does not match the certificate"; return nullptr; }
    return ctx;
}

bool alpnOk(SSL* ssl)
{
    const unsigned char* p = nullptr;
    unsigned int n = 0;
    SSL_get0_alpn_selected(ssl, &p, &n);
    return n == sizeof(kAlpn) - 1 && std::memcmp(p, kAlpn, n) == 0;
}

bool generate(const std::string& certPath, const std::string& keyPath, const std::vector<std::string>& san,
              std::string& err)
{
    struct stat st;
    if (::lstat(certPath.c_str(), &st) == 0) { err = certPath + " already exists; not overwritten"; return false; }
    if (::lstat(keyPath.c_str(), &st) == 0) { err = keyPath + " already exists; not overwritten"; return false; }
    Pkey key(EVP_EC_gen("P-256"));
    if (!key) { err = "could not generate a key"; return false; }
    Cert cert = selfSigned(key.get(), san);
    if (!cert) { err = "could not generate a certificate"; return false; }
    Bio kb(BIO_new(BIO_s_secmem())), cb(BIO_new(BIO_s_mem()));
    if (!kb || !cb || PEM_write_bio_PrivateKey(kb.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1
        || PEM_write_bio_X509(cb.get(), cert.get()) != 1) {
        err = "could not write PEM";
        return false;
    }
    if (!writePem(keyPath, kb, 0600, err)) return false;
    if (!writePem(certPath, cb, 0644, err)) { ::unlink(keyPath.c_str()); return false; }
    return true;
}

bool renew(const std::string& certPath, const std::string& keyPath, const std::vector<std::string>& san,
           std::string& err)
{
    Pkey key = readKey(keyPath);
    if (!key) { err = "cannot read the key: " + keyPath; return false; }
    Cert cert = selfSigned(key.get(), san);
    Bio cb(BIO_new(BIO_s_mem()));
    if (!cert || !cb || PEM_write_bio_X509(cb.get(), cert.get()) != 1) { err = "could not generate a certificate"; return false; }
    const std::string tmp = certPath + ".yeni";
    ::unlink(tmp.c_str());
    if (!writePem(tmp, cb, 0644, err)) return false;
    if (std::rename(tmp.c_str(), certPath.c_str()) != 0) {
        err = certPath + ": " + std::strerror(errno);
        ::unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool fingerprint(const std::string& certPath, std::string& hexOut, std::string& notAfter, bool& expired,
                 std::string& err)
{
    Cert cert = readCert(certPath);
    if (!cert) { err = "cannot read the certificate: " + certPath; return false; }
    unsigned char* der = nullptr;
    const int len = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(cert.get()), &der);
    if (len <= 0) { err = "cannot read the public key"; return false; }
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int mdLen = 0;
    const bool ok = EVP_Digest(der, size_t(len), md, &mdLen, EVP_sha256(), nullptr) == 1;
    OPENSSL_free(der);
    if (!ok) { err = "could not compute the digest"; return false; }
    static const char* hx = "0123456789abcdef";
    hexOut.clear();
    for (unsigned int i = 0; i < mdLen; ++i) { hexOut += hx[md[i] >> 4]; hexOut += hx[md[i] & 15]; }
    Bio b(BIO_new(BIO_s_mem()));
    notAfter.clear();
    if (b && ASN1_TIME_print(b.get(), X509_get0_notAfter(cert.get())) == 1) {
        char* data = nullptr;
        const long n = BIO_get_mem_data(b.get(), &data);
        notAfter.assign(data, size_t(n > 0 ? n : 0));
    }
    expired = X509_cmp_current_time(X509_get0_notAfter(cert.get())) < 0;
    return true;
}

}  // namespace tls
