#pragma once
// Activity package validation (Qt Core only). Every field from the server is untrusted input.
// The limits are the same as server/src/Activities.h.

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

namespace actpkg {

inline constexpr int kMaxFiles = 256;
inline constexpr qint64 kMaxFileSize = 8ll << 20;
inline constexpr qint64 kMaxTotalSize = 32ll << 20;

// Capabilities (activity.conf "capabilities"). Without the field all are granted (so API <= 3 packages keep working).
enum Capability : unsigned {
    CapState = 1,      // set / remove / removePrefix
    CapEvents = 2,     // send
    CapFiles = 4,      // pickAndUpload / downloadFile / deleteFile
    CapStorage = 8,    // saveLocal / loadLocal
    CapNotify = 16,    // toast
    CapAll = 31,
};

struct Info {
    int api = 1;                 // lowest host API version needed ("api" or "sdk")
    QString version;             // package version (information only)
    QString author;
    QString minHost;             // lowest Sona version, e.g. "2.13.0"
    unsigned capabilities = CapAll;
    bool declaredCapabilities = false;
    QStringList warnings;
};

struct File {
    QString path;
    qint64 size = 0;
};

bool validId(const QString& id);          // ^[a-z0-9_-]{1,32}$
bool validVersionTag(const QString& v);   // safe as a cache folder name
bool safeRel(const QString& rel);         // path relative to the package

// "key = value" lines; '#' comment.
QMap<QString, QString> readConf(const QString& path);

// Validates the manifest fields. Returns the text to show the user on error, else empty.
QString parseInfo(const QMap<QString, QString>& conf, int hostApi, const QString& hostVersion, Info& out);

// File list limits. Error text or empty.
QString checkFiles(const QVector<File>& files, const QString& entry);

// "a.b.c" comparison: -1, 0, 1. A missing part counts as 0.
int compareVersions(const QString& a, const QString& b);

}  // namespace actpkg
