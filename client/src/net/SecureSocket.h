#pragma once
// =============================================================================
//  Common TLS rules of server connections (control, file, activity file).
//
//  - Only TLS 1.3 and ALPN "sona/5". NO fallback to plaintext on failure.
//  - If a fingerprint (SPKI SHA-256 of the certificate) is given it must match.
//    Self-signed/name mismatch is accepted only when the fingerprint matches;
//    an expired certificate is refused in every case.
//  - Without a fingerprint the system trust store and name/IP verification are required.
//  - legacy: only the unencrypted old mode the user explicitly chose for that server.
// =============================================================================
#include <QByteArray>
#include <QString>

#include <functional>

class QObject;
class QSslSocket;

namespace sona::net {

struct ServerTrust {
    QByteArray pin;        // 64 lowercase hex characters or empty
    QString name;          // name/IP to verify in the certificate (what the user typed)
    bool legacy = false;   // unencrypted old server
    QByteArray fileToken;  // v5 session: proof for the file connection (memory only)
};

// accepts "AB:CD ..." forms; returns empty if invalid
QByteArray normalizeFingerprint(const QString& text);
QByteArray peerFingerprint(const QSslSocket* s);

QSslSocket* makeSocket(QObject* parent);

// ready: secure channel verified (legacy: TCP connected). Data is sent only after this.
//   The socket property "sona.trustMode": "ca" (system trust store + name/IP verified) or "pin" (fingerprint).
// rejected: server identity or TLS conditions not met; the socket is cut. During rejected the socket property
//   "sona.trustProblem" may give the reason: "pin-missing" (not verifiable, no fingerprint) or
//   "pin-stale" (a saved fingerprint exists but the certificate is valid by CA and the fingerprint does not match).
void connectSocket(QSslSocket* s, const QString& address, quint16 port, const ServerTrust& trust,
                   std::function<void()> ready, std::function<void(const QString&)> rejected);

}  // namespace sona::net
