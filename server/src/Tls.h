#pragma once
// Server TLS identity: context setup, certificate/key generation and fingerprint (OpenSSL 3).
#include <asio/ssl.hpp>

#include <memory>
#include <string>
#include <vector>

namespace tls {

constexpr char kAlpn[] = "sona/5";

// TLS 1.3 only, ALPN "sona/5", 0-RTT and session tickets off. Returns nullptr and fills err
// if the certificate or key cannot be read or do not match. There is NO unencrypted mode.
std::unique_ptr<asio::ssl::context> serverContext(const std::string& certPath, const std::string& keyPath,
                                                  std::string& err);

// Was "sona/5" selected on the connection (the callback never runs for a client that sends no ALPN)
bool alpnOk(SSL* ssl);

// New ECDSA P-256 key + self-signed certificate. Nothing is written if either file EXISTS.
// The key is created 0600 with O_EXCL. san: "ip:1.2.3.4" / "dns:name" / a bare address or name.
bool generate(const std::string& certPath, const std::string& keyPath, const std::vector<std::string>& san,
              std::string& err);

// Renews the certificate with the same key: the fingerprint (SPKI) does not change. The key is not written.
bool renew(const std::string& certPath, const std::string& keyPath, const std::vector<std::string>& san,
           std::string& err);

// SHA-256 of the certificate's public key (SubjectPublicKeyInfo DER), 64 hex characters.
bool fingerprint(const std::string& certPath, std::string& hexOut, std::string& notAfter, bool& expired,
                 std::string& err);

}  // namespace tls
