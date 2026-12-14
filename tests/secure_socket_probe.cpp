// Tries the client's SecureSocket rules against a real TLS server (driven by secure_socket_test.py).
//   secure_socket_probe <port> <fingerprint|-> <name> <secure|legacy> [trusted_CA.pem]
// Output: "READY <ca|pin>" (exit 0) or "REJECTED [problem] <reason>" / "ERROR <reason>" (exit 1)
#include <QCoreApplication>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTimer>

#include <cstdio>

#include "net/SecureSocket.h"

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QStringList a = app.arguments();
    if (a.size() < 5) return 2;

    sona::net::ServerTrust trust;
    if (a[2] != "-") trust.pin = a[2].toLatin1();
    trust.name = a[3];
    trust.legacy = a[4] == "legacy";

    if (a.size() > 5 && a[5] != "-") {   // tests only: trust the temporary CA in this process
        QSslConfiguration d = QSslConfiguration::defaultConfiguration();
        d.addCaCertificates(QSslCertificate::fromPath(a[5]));
        QSslConfiguration::setDefaultConfiguration(d);
    }

    auto finish = [&app](const char* tag, const QString& why, int code) {
        std::printf("%s %s\n", tag, why.toUtf8().constData());
        std::fflush(stdout);
        app.exit(code);
    };

    QSslSocket* s = sona::net::makeSocket(&app);
    QObject::connect(s, &QSslSocket::errorOccurred, &app,
                     [&](QAbstractSocket::SocketError) { finish("ERROR", s->errorString(), 1); });
    QTimer::singleShot(0, &app, [&] {
        sona::net::connectSocket(
            s, "127.0.0.1", quint16(a[1].toUShort()), trust,
            [&] {
                // data goes only once the secure channel is set up; the server counts what it received
                s->write("PROBE");
                s->flush();
                QTimer::singleShot(200, &app, [&] { finish("READY", s->property("sona.trustMode").toString(), 0); });
            },
            [&](const QString& why) { finish("REJECTED", "[" + s->property("sona.trustProblem").toString() + "] " + why, 1); });
    });
    QTimer::singleShot(8000, &app, [&] { finish("ERROR", "timeout", 1); });
    return app.exec();
}
