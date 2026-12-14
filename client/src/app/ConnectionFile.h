#pragma once
// Strict reader of .sona connection descriptors (docs/en/connection-files.md). A descriptor only says where a
// server is and how to check its TLS identity. It can never carry credentials, run anything or turn
// certificate checking off.
#include <QByteArray>
#include <QString>

namespace connfile {

constexpr qsizetype kMaxBytes = 4096;

struct Info {
    QString name, host;
    int port = 0;
    QByteArray fingerprint;   // 64 lower-case hex digits; empty: the certificate must be publicly trusted
};

enum class Error { None, Unreadable, Invalid, Version };

Error parse(const QByteArray& data, Info& out);
Error load(const QString& path, Info& out);
bool validHost(const QString& host);
// "host", "host:port" or "[v6]:port", as the connect screen accepts it
QString addressText(const Info& info);

}  // namespace connfile
