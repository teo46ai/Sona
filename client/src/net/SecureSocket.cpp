#include "app/TrNoop.h"
#include "SecureSocket.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>

#include <memory>

namespace sona::net {
namespace {

constexpr char kAlpn[] = "sona/5";

QString tr_(const char* s) { return QCoreApplication::translate("SecureSocket", s); }

// Errors that may be ignored when the fingerprint matches: trust chain and name. Validity period, revocation, signature
// and key usage errors are NOT in the list.
bool toleratedWithPin(QSslError::SslError e)
{
    switch (e) {
    case QSslError::SelfSignedCertificate:
    case QSslError::SelfSignedCertificateInChain:
    case QSslError::CertificateUntrusted:
    case QSslError::HostNameMismatch:
    case QSslError::UnableToGetIssuerCertificate:
    case QSslError::UnableToGetLocalIssuerCertificate:
    case QSslError::UnableToVerifyFirstCertificate:
        return true;
    default:
        return false;
    }
}

}  // namespace

QByteArray normalizeFingerprint(const QString& text)
{
    QByteArray out;
    for (const QChar c : text) {
        if (c.isSpace() || c == u':') continue;
        const char l = c.toLower().toLatin1();
        if (!((l >= '0' && l <= '9') || (l >= 'a' && l <= 'f'))) return {};
        out.append(l);
    }
    return out.size() == 64 ? out : QByteArray();
}

QByteArray peerFingerprint(const QSslSocket* s)
{
    const QSslCertificate cert = s->peerCertificate();
    if (cert.isNull()) return {};
    const QByteArray spki = cert.publicKey().toDer();
    if (spki.isEmpty()) return {};
    return QCryptographicHash::hash(spki, QCryptographicHash::Sha256).toHex();
}

QSslSocket* makeSocket(QObject* parent)
{
#ifdef Q_OS_WIN
    // Only Windows' own TLS (security patches through Windows Update); no OpenSSL DLL
    // that might be found on PATH is loaded
    static const bool backend = QSslSocket::setActiveBackend(QStringLiteral("schannel"));
    Q_UNUSED(backend)
#endif
    return new QSslSocket(parent);
}

void connectSocket(QSslSocket* s, const QString& address, quint16 port, const ServerTrust& trust,
                   std::function<void()> ready, std::function<void(const QString&)> rejected)
{
    if (trust.legacy) {
        QObject::connect(s, &QSslSocket::connected, s, [ready] { ready(); });
        s->connectToHost(address, port);
        return;
    }

    QSslConfiguration conf = QSslConfiguration::defaultConfiguration();
    conf.setProtocol(QSsl::TlsV1_3OrLater);
    conf.setPeerVerifyMode(QSslSocket::VerifyPeer);
    conf.setAllowedNextProtocols({QByteArray(kAlpn)});
    s->setSslConfiguration(conf);

    // A single rejection notice for the same socket
    auto done = std::make_shared<bool>(false);
    auto sawErrors = std::make_shared<bool>(false);   // did sslErrors arrive: if not, the chain was verified with the system store
    auto refuse = [s, rejected, done](const QString& why, const char* problem = nullptr) {
        if (*done) return;
        *done = true;
        s->setProperty("sona.trustProblem", problem ? QString::fromLatin1(problem) : QString());
        rejected(why);   // reason first: abort() must not emit "connection lost" and hide the real reason
        s->abort();
    };
    const QString changed =
        tr_(QT_TRANSLATE_NOOP("SecureSocket", "Sunucu kimliği değişti: kayıtlı parmak izi tutmuyor. Araya giren biri olabilir ya da yönetici "
            "anahtarı değiştirmiş olabilir. Yeni parmak izini yöneticiden güvenilir bir yoldan alın."));

    // Schannel may emit this signal several times per connection; the handler is stateless
    QObject::connect(s, &QSslSocket::sslErrors, s, [s, trust, refuse, changed, sawErrors](const QList<QSslError>& errors) {
        *sawErrors = true;
        for (const QSslError& e : errors) {
            if (e.error() == QSslError::CertificateExpired) {
                refuse(tr_(QT_TRANSLATE_NOOP("SecureSocket", "Sunucu sertifikasının süresi dolmuş. Yöneticinin yenilemesi gerekiyor.")));
                return;
            }
        }
        if (trust.pin.isEmpty()) {
            QStringList why;   // real TLS error texts: the true reason when troubleshooting
            for (const QSslError& e : errors) why << e.errorString();
            refuse(tr_(QT_TRANSLATE_NOOP("SecureSocket", "Sunucu kimliği doğrulanamadı: güvenilir bir sertifika yok. Sunucu yöneticisinden alan adı "
                       "sertifikası kurmasını isteyin ya da Gelişmiş bölümüne sunucunun parmak izini girin.")) +
                       QStringLiteral(" (") + tr_(QT_TRANSLATE_NOOP("SecureSocket", "Ayrıntı")) + QStringLiteral(": ") + why.join(QStringLiteral("; ")) + ')',
                   "pin-missing");
            return;
        }
        if (peerFingerprint(s) != trust.pin) {
            refuse(changed);
            return;
        }
        for (const QSslError& e : errors) {
            if (!toleratedWithPin(e.error())) {
                refuse(tr_(QT_TRANSLATE_NOOP("SecureSocket", "Sunucu sertifikası kabul edilmedi: %1")).arg(e.errorString()));
                return;
            }
        }
        s->ignoreSslErrors(errors);
    });
    QObject::connect(s, &QSslSocket::encrypted, s, [s, trust, ready, refuse, changed, sawErrors] {
        // With a trusted CA certificate sslErrors does not come: the fingerprint is checked here too
        if (!trust.pin.isEmpty() && peerFingerprint(s) != trust.pin) {
            if (*sawErrors) {
                refuse(changed);
            } else {
                // Certificate valid by CA but the saved fingerprint does not match: not passed silently, the user decides explicitly
                refuse(tr_(QT_TRANSLATE_NOOP("SecureSocket", "Bu sunucu için kayıtlı parmak izi, sunucunun şimdiki sertifikasıyla uyuşmuyor. Sertifika güvenilir "
                           "bir otorite tarafından doğrulanıyor: yönetici sertifikayı değiştirmiş olabilir. Beklemiyorsanız "
                           "bağlanmayın; bekliyorsanız kayıtlı parmak izini silip yeniden bağlanın.")),
                       "pin-stale");
            }
            return;
        }
        if (s->sessionProtocol() != QSsl::TlsV1_3
            || s->sslConfiguration().nextNegotiatedProtocol() != QByteArray(kAlpn)) {
            refuse(tr_(QT_TRANSLATE_NOOP("SecureSocket", "Sunucu güvenli bağlantı koşullarını sağlamıyor.")));
            return;
        }
        s->setProperty("sona.trustMode", *sawErrors ? QStringLiteral("pin") : QStringLiteral("ca"));
        ready();
    });
    s->connectToHostEncrypted(address, port, trust.name.isEmpty() ? address : trust.name);
}

}  // namespace sona::net
