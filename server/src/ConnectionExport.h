#pragma once
// Writes a .sona connection descriptor: server name, address, port and how to trust the TLS certificate.
// The file never carries passwords, account names or keys. Format: docs/en/connection-files.md.
#include <arpa/inet.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <cstdio>
#include <memory>
#include <string>

#include "Tls.h"

namespace connfile {

// IPv4, IPv6 (without brackets) or a DNS host name
inline bool validHost(const std::string& h) {
    unsigned char buf[16];
    if (h.empty() || h.size() > 253) return false;
    if (::inet_pton(AF_INET, h.c_str(), buf) == 1 || ::inet_pton(AF_INET6, h.c_str(), buf) == 1) return true;
    size_t label = 0;
    bool anyLetter = false;
    for (size_t i = 0; i < h.size(); ++i) {
        const char c = h[i];
        if (c == '.') {
            if (label == 0 || h[i - 1] == '-') return false;
            label = 0;
            continue;
        }
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        if (!letter && !digit && !(c == '-' && label > 0)) return false;
        anyLetter |= letter;
        if (++label > 63) return false;
    }
    return anyLetter && label > 0 && h.back() != '-';
}

inline std::string jsonString(const std::string& in) {
    std::string o = "\"";
    for (unsigned char c : in) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20 || c == 0x7f) o += ' ';
        else o += char(c);
    }
    return o + "\"";
}

// True only if the certificate chains to a system trust anchor and matches the host: then clients need no pin.
inline bool publiclyTrusted(const std::string& certPath, const std::string& host) {
    std::unique_ptr<FILE, int (*)(FILE*)> f(std::fopen(certPath.c_str(), "r"), &std::fclose);
    if (!f) return false;
    std::unique_ptr<X509, void (*)(X509*)> leaf(PEM_read_X509(f.get(), nullptr, nullptr, nullptr), &X509_free);
    if (!leaf) return false;
    STACK_OF(X509)* chain = sk_X509_new_null();
    while (X509* c = PEM_read_X509(f.get(), nullptr, nullptr, nullptr)) sk_X509_push(chain, c);
    X509_STORE* store = X509_STORE_new();
    X509_STORE_CTX* ctx = X509_STORE_CTX_new();
    bool ok = store && ctx && X509_STORE_set_default_paths(store) == 1 && X509_STORE_CTX_init(ctx, store, leaf.get(), chain) == 1 &&
              X509_verify_cert(ctx) == 1;
    if (ok) ok = X509_check_ip_asc(leaf.get(), host.c_str(), 0) == 1 || X509_check_host(leaf.get(), host.c_str(), 0, 0, nullptr) == 1;
    X509_STORE_CTX_free(ctx);
    X509_STORE_free(store);
    sk_X509_pop_free(chain, X509_free);
    return ok;
}

inline bool build(const std::string& name, const std::string& host, int port, const std::string& certPath, std::string& json,
                  std::string& err) {
    if (!validHost(host)) { err = "invalid server address: " + host; return false; }
    if (port < 1 || port > 65535) { err = "invalid port"; return false; }
    std::string fp, notAfter;
    bool expired = false;
    if (!tls::fingerprint(certPath, fp, notAfter, expired, err)) return false;
    if (expired) { err = "the TLS certificate has expired"; return false; }
    const bool ca = publiclyTrusted(certPath, host);
    json = "{\n  \"format\": \"sona-connection\",\n  \"version\": 1,\n  \"name\": " + jsonString(name.substr(0, 64)) +
           ",\n  \"host\": " + jsonString(host) + ",\n  \"port\": " + std::to_string(port) + ",\n  \"trust\": \"" + (ca ? "ca" : "pin") + "\"" +
           (ca ? std::string() : ",\n  \"fingerprint\": \"" + fp + "\"") + "\n}\n";
    return true;
}

}  // namespace connfile
